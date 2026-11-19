// Unit tests for CgiProcess: real python3 scripts run behind the two pipes, and a small
// poll() loop plays ServerManager. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/cgi_process_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/cgi_process_test && ./obj/cgi_process_test
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

#include "cgi/CgiProcess.hpp"
#include "check.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

static const char* const PYTHON = "/usr/bin/python3";
// The scripts are written to a scratch directory under obj/ (which is not committed).
static const char* const SCRIPT_DIR = "obj/cgi_process_test_tmp";
static const char* const ERROR_LOG = "obj/cgi_process_test_tmp/error.log";
static const char* const DATA_TEXT = "data from the script's directory\n";
static const std::string TEXT_HEADER = "Content-Type: text/plain\r\n\r\n";

struct Script
{
    const char* name;
    const char* code;
};

// No "import cgi": the module is gone since Python 3.13.
static const Script SCRIPTS[] = {
    // Opens data.txt by a relative path: works only if the CGI runs in its own directory.
    {"hello.py",
     "import os, sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\n')\n"
     "sys.stdout.write('query=' + os.environ.get('QUERY_STRING', '') + '\\n')\n"
     "sys.stdout.write(open('data.txt').read())\n"},
    // Sends the body back while still reading it: both pipes fill up on the way.
    {"echo.py",
     "import os\n"
     "os.write(1, b'Content-Type: application/octet-stream\\r\\n\\r\\n')\n"
     "chunk = os.read(0, 65536)\n"
     "while chunk:\n"
     "    os.write(1, chunk)\n"
     "    chunk = os.read(0, 65536)\n"},
    // Reads stdin until EOF.
    {"count.py",
     "import sys\n"
     "data = sys.stdin.buffer.read()\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nread %d bytes' % len(data))\n"},
    {"no_read.py",
     "import sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nbody not read')\n"},
    {"infinite.py",
     "while True:\n"
     "    pass\n"},
    // Slow, but not silent: waits a second before it reads its body, another one before it
    // answers, and then never ends.
    {"slow.py",
     "import sys, time\n"
     "time.sleep(1)\n"
     "sys.stdin.buffer.read()\n"
     "time.sleep(1)\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nstill here')\n"
     "sys.stdout.flush()\n"
     "while True:\n"
     "    time.sleep(1)\n"},
    // Writes as many megabytes as its body says. Over the limit its BrokenPipeError goes to
    // /dev/null, not to the test output.
    {"big_output.py",
     "import os, sys\n"
     "os.dup2(os.open(os.devnull, os.O_WRONLY), 2)\n"
     "megabytes = int(sys.stdin.read())\n"
     "sys.stdout.buffer.write(b'Content-Type: text/plain\\r\\n\\r\\n')\n"
     "for _ in range(megabytes):\n"
     "    sys.stdout.buffer.write(b'x' * (1024 * 1024))\n"},
    // Tells which of the fds in CHECK_FDS it has.
    {"fds.py",
     "import os, sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\n')\n"
     "for fd in os.environ['CHECK_FDS'].split(','):\n"
     "    try:\n"
     "        os.fstat(int(fd))\n"
     "        sys.stdout.write(fd + ' open\\n')\n"
     "    except OSError:\n"
     "        sys.stdout.write(fd + ' closed\\n')\n"},
};
static const size_t SCRIPT_COUNT = sizeof(SCRIPTS) / sizeof(SCRIPTS[0]);

// What happened to one CGI that was run to the end.
struct CgiRun
{
    bool        finished;   // the whole output was read within 5 seconds
    std::string output;
    int         status;     // from waitpid(), -1 if it could not be reaped
};

static std::string inScriptDir(const std::string& name)
{
    return std::string(SCRIPT_DIR) + "/" + name;
}

static void createTestFiles()
{
    mkdir("obj", 0755);
    mkdir(SCRIPT_DIR, 0755);
    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        FileUtils::writeFile(inScriptDir(SCRIPTS[i].name), SCRIPTS[i].code);
    FileUtils::writeFile(inScriptDir("data.txt"), DATA_TEXT);
}

static void removeTestFiles()
{
    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        std::remove(inScriptDir(SCRIPTS[i].name).c_str());
    std::remove(inScriptDir("data.txt").c_str());
    std::remove(ERROR_LOG);
    rmdir(SCRIPT_DIR);
}

// The open fds of this process (the one listing /proc/self/fd included).
static size_t openFdCount()
{
    std::vector<std::string> fds;
    FileUtils::listDirectory("/proc/self/fd", fds);
    return fds.size();
}

static CgiRequest makeRequest(const std::string& script)
{
    CgiRequest request;
    request.interpreter = PYTHON;
    request.scriptName = script;
    request.workingDir = SCRIPT_DIR;
    request.env.push_back("QUERY_STRING=name=42");
    return request;
}

static struct pollfd makePollFd(int fd, short events)
{
    struct pollfd entry;
    entry.fd = fd;
    entry.events = events;
    entry.revents = 0;
    return entry;
}

// Plays the event loop of ServerManager for one CGI: one poll() for both pipes, then at
// most one write() and one read(). False if the output is not complete after 5 seconds.
static bool runToEnd(CgiProcess& cgi)
{
    const std::time_t deadline = std::time(NULL) + 5;
    while (!cgi.isFinished() && std::time(NULL) <= deadline)
    {
        struct pollfd fds[2];
        nfds_t        count = 0;
        if (cgi.getStdinFd() != -1)
            fds[count++] = makePollFd(cgi.getStdinFd(), POLLOUT);
        fds[count++] = makePollFd(cgi.getStdoutFd(), POLLIN);
        if (poll(fds, count, 100) <= 0)
            continue;
        for (nfds_t i = 0; i < count; ++i)
        {
            if (fds[i].revents == 0)
                continue;
            if (fds[i].fd == cgi.getStdinFd())
                cgi.writeOnce();
            else
                cgi.readOnce();
        }
    }
    return cgi.isFinished();
}

// Like ServerManager will do with the pid from terminate(): waitpid(WNOHANG) until the
// process is gone. One still running after 5 seconds is killed here and gives -1, so a
// broken terminate() fails the test instead of hanging it or leaving a process behind.
static int reap(pid_t pid)
{
    int status = -1;
    if (pid <= 0)
        return -1;
    for (int i = 0; i < 500; ++i)
    {
        if (waitpid(pid, &status, WNOHANG) == pid)
            return status;
        poll(NULL, 0, 10);   // 10 ms
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return -1;
}

// The status of a CGI that ends by itself. Its stdout closes a moment before it exits, and
// the SIGKILL of terminate() must not get ahead of the exit, or the status would say
// "killed". So this first waits (two seconds at most) until a child is gone, without
// collecting it; then the CGI is terminated and reaped like the server does it.
static int exitStatusOf(CgiProcess& cgi)
{
    for (int i = 0; i < 200; ++i)
    {
        siginfo_t info;
        std::memset(&info, 0, sizeof(info));
        if (waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid != 0)
            break;
        poll(NULL, 0, 10);   // 10 ms
    }
    return reap(cgi.terminate());
}

static bool exitedWith(int status, int code)
{
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == code;
}

// std::exit(1) of the child. Under valgrind the failed child is still valgrind, and
// --error-exitcode may replace the 1, so any failure code is accepted.
static bool exitedWithError(int status)
{
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) != 0;
}

// Starts the CGI with `body` on its stdin, runs it to the end, then terminates and reaps it
// like the server will.
static CgiRun runCgi(const CgiRequest& request, const std::string& body = "",
                     const std::vector<int>& serverFds = std::vector<int>())
{
    CgiRun      run;
    std::string stdinBody = body;   // the CGI takes it over
    CgiProcess  cgi(request, stdinBody);
    CHECK(cgi.start(serverFds));
    run.finished = runToEnd(cgi);
    run.output = cgi.getOutput();
    run.status = exitStatusOf(cgi);
    return run;
}

// The child logs through std::cerr, which it got from us with fork(): during this run
// std::cerr writes to ERROR_LOG instead of the terminal.
static CgiRun runCgiLoggingTo(const CgiRequest& request, std::string& errorLog)
{
    std::ofstream        file(ERROR_LOG);
    std::streambuf* const terminal = std::cerr.rdbuf(file.rdbuf());
    const CgiRun         run = runCgi(request);
    std::cerr.rdbuf(terminal);
    file.close();
    FileUtils::readFile(ERROR_LOG, errorLog);
    return run;
}

static void testScriptRunsInItsDirectory()
{
    const CgiRun run = runCgi(makeRequest("hello.py"));
    CHECK(run.finished);
    CHECK(run.output == TEXT_HEADER + "query=name=42\n" + DATA_TEXT);
    CHECK(exitedWith(run.status, 0));
}

// The owner takes the output over when the CGI is done: it is moved, and ours is empty then.
static void testTheOutputIsHandedOver()
{
    std::string body;
    CgiProcess  cgi(makeRequest("hello.py"), body);
    CHECK(cgi.start(std::vector<int>()));
    CHECK(runToEnd(cgi));
    const char* const memory = cgi.getOutput().data();
    std::string       output = "what the string held before";
    cgi.takeOutput(output);
    CHECK(output == TEXT_HEADER + "query=name=42\n" + DATA_TEXT);
    CHECK(output.data() == memory);     // the same memory: nothing was copied
    CHECK(cgi.getOutput().empty());
    CHECK(exitedWith(exitStatusOf(cgi), 0));
}

static void testEmptyBodyIsEofAtOnce()
{
    std::string body;
    CgiProcess  cgi(makeRequest("count.py"), body);
    CHECK(cgi.start(std::vector<int>()));
    CHECK(cgi.getStdinFd() == -1);   // closed before any poll(): the CGI reads EOF
    CHECK(runToEnd(cgi));
    CHECK(cgi.getOutput() == TEXT_HEADER + "read 0 bytes");
    CHECK(exitedWith(exitStatusOf(cgi), 0));
}

static void testBodyEndsWithEof()
{
    std::string body = "a=1&b=2";
    CgiProcess  cgi(makeRequest("count.py"), body);
    CHECK(body.empty());             // taken over, not copied
    CHECK(cgi.start(std::vector<int>()));
    struct pollfd entry = makePollFd(cgi.getStdinFd(), POLLOUT);
    CHECK(poll(&entry, 1, 1000) == 1);
    cgi.writeOnce();                 // the whole body fits in one write()
    CHECK(cgi.getStdinFd() == -1);   // closed after the last byte: the CGI reads EOF
    CHECK(runToEnd(cgi));
    CHECK(cgi.getOutput() == TEXT_HEADER + "read 7 bytes");
    CHECK(exitedWith(exitStatusOf(cgi), 0));
}

static void testBigBodyBothWays()
{
    std::string body(3 * 1024 * 1024, '\0');   // far more than a pipe holds (64 KB)
    for (size_t i = 0; i < body.size(); ++i)
        body[i] = static_cast<char>(i % 251);
    const CgiRun run = runCgi(makeRequest("echo.py"), body);
    CHECK(run.finished);
    CHECK(run.output == "Content-Type: application/octet-stream\r\n\r\n" + body);
    CHECK(exitedWith(run.status, 0));
}

static void testBodyNotRead()
{
    const CgiRun run = runCgi(makeRequest("no_read.py"), std::string(1024 * 1024, 'x'));
    CHECK(run.finished);   // write() failed once the CGI was gone; the output was still read
    CHECK(run.output == TEXT_HEADER + "body not read");
    CHECK(exitedWith(run.status, 0));
}

static void testTimeoutAndTerminate()
{
    std::string body = "a body nobody reads";
    CgiProcess  cgi(makeRequest("infinite.py"), body);
    CHECK(cgi.start(std::vector<int>()));
    const std::time_t now = std::time(NULL);
    CHECK(!cgi.hasTimedOut(now + 8));
    CHECK(cgi.hasTimedOut(now + 10));   // CGI_TIMEOUT_SECONDS
    CHECK(!cgi.isFinished());
    const pid_t pid = cgi.terminate();
    CHECK(pid > 0);
    CHECK(cgi.terminate() == -1);   // handed over once: a reaped pid is never killed
    const int status = reap(pid);
    CHECK(status != -1 && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

// The limit is on silence, not on the whole run: every byte the CGI takes from its body or
// adds to its output starts the ten seconds again.
static void testTimeoutCountsFromTheLastActivity()
{
    std::string body(1024 * 1024, 'x');   // more than a pipe holds
    CgiProcess  cgi(makeRequest("slow.py"), body);
    CHECK(cgi.start(std::vector<int>()));
    const std::time_t started = std::time(NULL);
    CHECK(cgi.hasTimedOut(started + 10));

    // The CGI reads its body a second after the start: the writes that follow count.
    while (cgi.getStdinFd() != -1)
    {
        struct pollfd entry = makePollFd(cgi.getStdinFd(), POLLOUT);
        if (poll(&entry, 1, 5000) != 1)
            break;
        cgi.writeOnce();
    }
    CHECK(cgi.getStdinFd() == -1);
    const std::time_t bodyWritten = std::time(NULL);
    CHECK(bodyWritten > started);
    CHECK(!cgi.hasTimedOut(started + 10));
    CHECK(cgi.hasTimedOut(bodyWritten + 10));

    // Its output comes another second later: the read counts too.
    struct pollfd entry = makePollFd(cgi.getStdoutFd(), POLLIN);
    CHECK(poll(&entry, 1, 5000) == 1);
    cgi.readOnce();
    CHECK(cgi.getOutput() == TEXT_HEADER + "still here");
    CHECK(!cgi.hasTimedOut(bodyWritten + 10));
    CHECK(cgi.hasTimedOut(std::time(NULL) + 10));   // silent from now on: stopped after the limit
    CHECK(!cgi.isFinished());
    const int status = reap(cgi.terminate());
    CHECK(status != -1 && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

static void testTooMuchOutput()
{
    // 100 MB is what the CGI program of the 42 tester answers with: it has to fit.
    const size_t megabyte = 1024 * 1024;
    const CgiRun fits = runCgi(makeRequest("big_output.py"), "100");
    CHECK(fits.finished);
    CHECK(fits.output.size() == TEXT_HEADER.size() + 100 * megabyte);
    CHECK(fits.output.compare(0, TEXT_HEADER.size(), TEXT_HEADER) == 0);
    CHECK(fits.output.find_first_not_of('x', TEXT_HEADER.size()) == std::string::npos);

    const CgiRun run = runCgi(makeRequest("big_output.py"), "129");
    CHECK(run.finished);         // stdout was closed when the output went over 128 MB
    CHECK(run.output.empty());   // answered with 502
    CHECK(run.status != -1);
}

static void testExecveFails()
{
    CgiRequest request = makeRequest("hello.py");
    request.interpreter = "/nonexistent/python3";
    std::string errorLog;
    const CgiRun run = runCgiLoggingTo(request, errorLog);
    CHECK(run.finished);
    CHECK(run.output.empty());   // answered with 502
    CHECK(exitedWithError(run.status));
    CHECK(errorLog.find("[error] execve() \"/nonexistent/python3\" failed (No such file or directory)\n")
          != std::string::npos);
}

static void testChdirFails()
{
    CgiRequest request = makeRequest("hello.py");
    request.workingDir = inScriptDir("missing");
    std::string errorLog;
    const CgiRun run = runCgiLoggingTo(request, errorLog);
    CHECK(run.finished);
    CHECK(run.output.empty());
    CHECK(exitedWithError(run.status));
    CHECK(errorLog.find("[error] chdir() \"obj/cgi_process_test_tmp/missing\" failed "
                        "(No such file or directory)\n") != std::string::npos);
}

static void testServerFdsClosedInChild()
{
    int sockets[2];   // like a client connection
    int pipeFds[2];   // like the pipe of another CGI
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    CHECK(pipe(pipeFds) == 0);
    std::vector<int> serverFds;
    serverFds.push_back(sockets[0]);
    serverFds.push_back(pipeFds[0]);
    serverFds.push_back(pipeFds[1]);
    // sockets[1] is left out on purpose: a fd that is not closed does reach the CGI.
    const std::string socket0 = StringUtils::toString(sockets[0]);
    const std::string socket1 = StringUtils::toString(sockets[1]);
    const std::string pipe0 = StringUtils::toString(pipeFds[0]);
    const std::string pipe1 = StringUtils::toString(pipeFds[1]);
    CgiRequest request = makeRequest("fds.py");
    request.env.push_back("CHECK_FDS=" + socket0 + "," + pipe0 + "," + pipe1 + "," + socket1);

    const CgiRun run = runCgi(request, "", serverFds);
    CHECK(run.output == TEXT_HEADER + socket0 + " closed\n" + pipe0 + " closed\n" + pipe1 + " closed\n"
                        + socket1 + " open\n");
    close(sockets[0]);
    close(sockets[1]);
    close(pipeFds[0]);
    close(pipeFds[1]);
}

// Two CGIs at once, like two clients: if the second one kept a copy of the first one's
// stdin pipe, the first would never read EOF.
static void testTwoCgisAtOnce()
{
    std::string firstBody = "first body";
    std::string secondBody;
    CgiProcess  first(makeRequest("count.py"), firstBody);
    CHECK(first.start(std::vector<int>()));
    std::vector<int> serverFds;
    serverFds.push_back(first.getStdinFd());
    serverFds.push_back(first.getStdoutFd());
    CgiProcess second(makeRequest("infinite.py"), secondBody);
    CHECK(second.start(serverFds));

    CHECK(runToEnd(first));   // while the second one still runs
    CHECK(first.getOutput() == TEXT_HEADER + "read 10 bytes");
    CHECK(exitedWith(exitStatusOf(first), 0));
    CHECK(reap(second.terminate()) != -1);
}

// /bin/cat as the "interpreter" prints its own /proc status. The server ignores SIGPIPE;
// the CGI must get the default back. SigIgn is the mask of the ignored signals.
static void testSigpipeIsDefaultInChild()
{
    CgiRequest request;
    request.interpreter = "/bin/cat";
    request.scriptName = "status";
    request.workingDir = "/proc/self";   // after chdir(): the directory of the child itself
    const CgiRun run = runCgi(request);
    const size_t at = run.output.find("SigIgn:\t");
    CHECK(at != std::string::npos);
    if (at != std::string::npos)
    {
        const unsigned long ignored = std::strtoul(run.output.c_str() + at + 8, NULL, 16);
        CHECK((ignored & (1UL << (SIGPIPE - 1))) == 0);
    }
    CHECK(exitedWith(run.status, 0));
}

static void testIncompleteRequest()
{
    std::string body;
    CgiProcess  cgi(makeRequest(""), body);   // no script name
    CHECK(!cgi.start(std::vector<int>()));
    CHECK(cgi.getStdinFd() == -1);
    CHECK(cgi.getStdoutFd() == -1);
    CHECK(cgi.terminate() == -1);   // nothing to reap
}

static void testDestructorClosesPipes()
{
    const size_t before = openFdCount();
    {
        std::string body = "unread";
        CgiProcess  cgi(makeRequest("infinite.py"), body);
        CHECK(cgi.start(std::vector<int>()));
        CHECK(openFdCount() == before + 2);   // our ends of stdin and stdout
        reap(cgi.terminate());
    }
    CHECK(openFdCount() == before);
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);   // like the server: a closed pipe makes write() return -1
    createTestFiles();
    const size_t fdsAtStart = openFdCount();

    testScriptRunsInItsDirectory();
    testTheOutputIsHandedOver();
    testEmptyBodyIsEofAtOnce();
    testBodyEndsWithEof();
    testBigBodyBothWays();
    testBodyNotRead();
    testTimeoutAndTerminate();
    testTimeoutCountsFromTheLastActivity();
    testTooMuchOutput();
    testExecveFails();
    testChdirFails();
    testServerFdsClosedInChild();
    testTwoCgisAtOnce();
    testSigpipeIsDefaultInChild();
    testIncompleteRequest();
    testDestructorClosesPipes();

    CHECK(openFdCount() == fdsAtStart);          // every pipe was closed
    CHECK(waitpid(-1, NULL, WNOHANG) == -1);   // every child was reaped (none is left)
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
