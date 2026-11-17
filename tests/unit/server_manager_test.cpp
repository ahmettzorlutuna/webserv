// Unit tests for ServerManager: a real server runs in a child process and the test talks to it
// over TCP on 127.0.0.1:48081; its CGIs are python3 scripts, found through /proc. Run them from
// the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/server_manager_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/server_manager_test && ./obj/server_manager_test
// Not for valgrind: it brings its own operator new and refuses setrlimit(). Run valgrind on
// the server itself.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/ServerManager.hpp"
#include "core/Signals.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

const int TEST_PORT = 48081;
// The site is built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/server_manager_test_tmp";
static const char* const PAGE_PATH = "obj/server_manager_test_tmp/index.html";
static const char* const CGI_DIR = "obj/server_manager_test_tmp/cgi-bin";
static const char* const PAGE = "<h1>page</h1>\n";
static const char* const OK_LINE = "HTTP/1.1 200 OK";
static const char* const CLOSED = "closed";
const rlim_t NO_FD_LIMIT = 0;
// 0, 1, 2 and the listening socket leave room for 12 clients.
const rlim_t SMALL_FD_LIMIT = 16;
const size_t MORE_CLIENTS_THAN_FDS = 40;

struct Script
{
    const char* name;
    const char* code;
};

static const Script SCRIPTS[] = {
    {"hello.py",
     "import sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nhello from the CGI')\n"},
    {"count.py",   // reads the body until EOF and tells its size
     "import sys\n"
     "data = sys.stdin.buffer.read()\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nread %d bytes' % len(data))\n"},
    {"late.py",   // answers after a second
     "import sys, time\n"
     "time.sleep(1)\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nlate answer')\n"},
    {"sleep.py",   // never answers in time
     "import time\n"
     "time.sleep(60)\n"},
};
static const size_t SCRIPT_COUNT = sizeof(SCRIPTS) / sizeof(SCRIPTS[0]);

// SIGUSR1 and SIGUSR2 switch this in the server: while it is set, memory is "out".
static volatile std::sig_atomic_t g_outOfMemory = 0;

// Every new of this program goes through here, std::string and the containers included.
void* operator new(std::size_t size) throw(std::bad_alloc)
{
    void* const memory = g_outOfMemory ? NULL : std::malloc(size);
    if (memory == NULL)
        throw std::bad_alloc();
    return memory;
}

void operator delete(void* memory) throw()
{
    std::free(memory);
}

static void setOutOfMemory(int signalNumber)
{
    g_outOfMemory = (signalNumber == SIGUSR1) ? 1 : 0;
}

static std::vector<ServerConfig> makeServers()
{
    LocationConfig location;
    location.setRoot(ROOT_DIR);
    LocationConfig cgiLocation;
    cgiLocation.setPath("/cgi-bin");
    cgiLocation.setRoot(ROOT_DIR);
    cgiLocation.setCgiInterpreter(".py", "/usr/bin/python3");
    std::vector<std::string> methods;
    methods.push_back("GET");
    methods.push_back("POST");
    cgiLocation.setAllowedMethods(methods);
    ServerConfig server;
    server.addListen(ListenAddress("127.0.0.1", TEST_PORT));
    server.addLocation(location);
    server.addLocation(cgiLocation);
    return std::vector<ServerConfig>(1, server);
}

static std::string inCgiDir(const std::string& name)
{
    return std::string(CGI_DIR) + "/" + name;
}

// The body of the child process: never returns. Its log lines go to /dev/null.
static void runServer(rlim_t fdLimit)
{
    std::signal(SIGUSR1, setOutOfMemory);
    std::signal(SIGUSR2, setOutOfMemory);
    setupSignals();
    if (std::freopen("/dev/null", "w", stdout) == NULL || std::freopen("/dev/null", "w", stderr) == NULL)
        std::exit(3);
    if (fdLimit != NO_FD_LIMIT)
    {
        struct rlimit limit;
        limit.rlim_cur = fdLimit;
        limit.rlim_max = fdLimit;
        if (setrlimit(RLIMIT_NOFILE, &limit) == -1)
            std::exit(3);
    }
    try
    {
        ServerManager manager(makeServers());
        manager.run();
    }
    catch (const std::exception&)
    {
        std::exit(2);   // what the server does when an exception gets out of the loop
    }
    std::exit(0);
}

static pid_t startServer(rlim_t fdLimit)
{
    const pid_t pid = fork();
    if (pid == 0)
        runServer(fdLimit);
    return pid;
}

// -1 while nobody listens: the child needs a moment to open its socket.
static int connectToServer()
{
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 300; ++i)
    {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0)
            return fd;
        close(fd);
        poll(NULL, 0, 10);
    }
    return -1;
}

// Sends one request and returns the first line of the answer: CLOSED if the server closes the
// connection instead, "" if nothing comes for 3 seconds.
static std::string askForPage(int fd)
{
    const std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
    struct pollfd     entry;
    char              buffer[4096];

    entry.fd = fd;
    entry.events = POLLIN;
    entry.revents = 0;
    if (send(fd, request.data(), request.size(), 0) == -1)
        return CLOSED;
    if (poll(&entry, 1, 3000) <= 0)
        return "";
    const ssize_t received = recv(fd, buffer, sizeof(buffer), 0);
    if (received <= 0)
        return CLOSED;
    const std::string answer(buffer, static_cast<size_t>(received));
    return answer.substr(0, answer.find("\r\n"));
}

// On a new connection, which is closed right after.
static std::string askForPageOnce()
{
    const int         fd = connectToServer();
    const std::string line = askForPage(fd);
    close(fd);
    return line;
}

static void sendRequest(int fd, const std::string& path, const std::string& body = "")
{
    const std::string method = body.empty() ? "GET " : "POST ";
    const std::string length = body.empty() ? "" : "Content-Length: " + StringUtils::toString(body.size()) + "\r\n";
    const std::string request = method + path + " HTTP/1.1\r\nHost: localhost\r\n" + length + "\r\n" + body;
    for (size_t sent = 0; sent < request.size();)   // a big body may take several send()
    {
        const ssize_t written = send(fd, request.data() + sent, request.size() - sent, 0);
        CHECK(written > 0);
        if (written <= 0)
            return;
        sent += static_cast<size_t>(written);
    }
}

// Everything that arrives until nothing more comes for `quietMs` (or the connection closes).
static std::string receiveAll(int fd, int quietMs)
{
    std::string   answer;
    char          buffer[4096];
    struct pollfd entry;

    entry.fd = fd;
    entry.events = POLLIN;
    entry.revents = 0;
    while (poll(&entry, 1, quietMs) > 0)
    {
        const ssize_t received = recv(fd, buffer, sizeof(buffer), 0);
        if (received <= 0)
            break;
        answer.append(buffer, static_cast<size_t>(received));
    }
    return answer;
}

static bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

// The fields of /proc/<pid>/stat after the name (field 2, which may hold spaces): field 3 is
// the first one. Empty if the process is gone.
static std::vector<std::string> statFields(const std::string& pid)
{
    std::ifstream            file(("/proc/" + pid + "/stat").c_str());
    std::string              line;
    std::vector<std::string> fields;
    std::string              field;

    if (!std::getline(file, line) || line.rfind(')') == std::string::npos)
        return fields;
    std::istringstream stream(line.substr(line.rfind(')') + 1));
    while (stream >> field)
        fields.push_back(field);
    return fields;
}

// The processes whose parent is `parent`: the CGIs of the server, zombies included.
static std::vector<std::string> childrenOf(pid_t parent)
{
    std::vector<std::string> entries;
    std::vector<std::string> children;

    FileUtils::listDirectory("/proc", entries);
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (entries[i].find_first_not_of("0123456789") != std::string::npos)
            continue;
        const std::vector<std::string> fields = statFields(entries[i]);
        if (fields.size() > 1 && fields[1] == StringUtils::toString(parent))   // field 4: ppid
            children.push_back(entries[i]);
    }
    return children;
}

// Waits up to 2 seconds until the server has `count` children that run python3.
static std::vector<std::string> waitForCgis(pid_t server, size_t count)
{
    std::vector<std::string> cgis;
    for (int i = 0; i < 200; ++i)
    {
        const std::vector<std::string> children = childrenOf(server);
        cgis.clear();
        for (size_t j = 0; j < children.size(); ++j)
        {
            std::ifstream file(("/proc/" + children[j] + "/cmdline").c_str());
            std::string   command;
            std::getline(file, command, '\0');
            if (command == "/usr/bin/python3")
                cgis.push_back(children[j]);
        }
        if (cgis.size() == count)
            break;
        poll(NULL, 0, 10);
    }
    return cgis;
}

// Waits up to half a second until the server has `count` children, zombies included: a killed
// CGI counts until it is reaped. The server reaps within a few poll() rounds of 10 ms; a whole
// round of 1 second would be too late.
static bool waitForChildCount(pid_t server, size_t count)
{
    for (int i = 0; i < 50; ++i)
    {
        if (childrenOf(server).size() == count)
            return true;
        poll(NULL, 0, 10);
    }
    return false;
}

// True once the process has only 0, 1 and 2 open. Waits up to 2 seconds: python3 itself has
// a few files open while it starts. An fd inherited from the server would never go away.
static bool hasOnlyStandardFds(const std::string& pid)
{
    for (int i = 0; i < 200; ++i)
    {
        std::vector<std::string> fds;
        FileUtils::listDirectory("/proc/" + pid + "/fd", fds);
        bool standard = (fds.size() == 3);
        for (size_t j = 0; j < fds.size(); ++j)
            standard = standard && (fds[j] == "0" || fds[j] == "1" || fds[j] == "2");
        if (standard)
            return true;
        poll(NULL, 0, 10);
    }
    return false;
}

// After the server is gone: true if it reaped this CGI itself. Otherwise the CGI was handed
// to the test (main() makes it the subreaper): it is killed and reaped here, so nothing is
// left over.
static bool wasReapedByServer(const std::string& pid)
{
    const pid_t child = static_cast<pid_t>(std::atoi(pid.c_str()));
    if (waitpid(child, NULL, WNOHANG) == -1)
        return true;   // not a child of the test
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return false;
}

// Closes with a reset instead of a FIN, like a client that went away in the middle.
static void resetConnection(int fd)
{
    struct linger linger;
    linger.l_onoff = 1;
    linger.l_linger = 0;
    setsockopt(fd, SOL_SOCKET, SO_LINGER, &linger, sizeof(linger));
    close(fd);
}

// The server must still be there and stop cleanly. One that does not stop in 5 seconds is
// killed, so a hanging server fails the test instead of blocking it.
static bool stopServer(pid_t pid)
{
    int status = -1;
    kill(pid, SIGTERM);
    for (int i = 0; i < 500; ++i)
    {
        if (waitpid(pid, &status, WNOHANG) == pid)
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        poll(NULL, 0, 10);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return false;
}

// With no memory left, connections fail but the server does not: not even the log line about
// the failure may take it down. It works again as soon as there is memory.
static void testOutOfMemory()
{
    const pid_t pid = startServer(NO_FD_LIMIT);
    const int   connected = connectToServer();
    CHECK(askForPage(connected) == OK_LINE);

    kill(pid, SIGUSR1);
    poll(NULL, 0, 50);                       // the signal reaches the server
    CHECK(askForPage(connected) == CLOSED);  // no memory to store its request
    close(connected);
    CHECK(askForPageOnce() == CLOSED);       // no memory for a new Client

    kill(pid, SIGUSR2);
    poll(NULL, 0, 50);
    CHECK(askForPageOnce() == OK_LINE);
    CHECK(stopServer(pid));
}

// The CPU time the process used so far, in clock ticks (100 per second). In /proc/<pid>/stat
// they are the 14th and 15th fields, and the name in field 2 may hold spaces.
static long cpuTicks(pid_t pid)
{
    std::ifstream file(("/proc/" + StringUtils::toString(pid) + "/stat").c_str());
    std::string   line;
    std::string   skipped;
    long          userTicks = 0;
    long          systemTicks = 0;

    std::getline(file, line);
    std::istringstream fields(line.substr(line.rfind(')') + 1));
    for (int field = 3; field <= 13; ++field)
        fields >> skipped;
    fields >> userTicks >> systemTicks;
    return userTicks + systemTicks;
}

// At the fd limit accept() fails, and the waiting connections keep the listening socket
// readable. That must not become a busy loop, and they get in as soon as fds are free.
static void testFdLimit()
{
    const pid_t      pid = startServer(SMALL_FD_LIMIT);
    std::vector<int> clients;

    for (size_t i = 0; i < MORE_CLIENTS_THAN_FDS && (i == 0 || clients.back() != -1); ++i)
        clients.push_back(connectToServer());
    CHECK(clients.back() != -1);
    poll(NULL, 0, 200);                      // the server reaches its limit
    const long ticksBefore = cpuTicks(pid);
    poll(NULL, 0, 1000);
    CHECK(cpuTicks(pid) - ticksBefore < 20);   // a busy loop would use about 100

    for (size_t i = 0; i < clients.size(); ++i)
        close(clients[i]);
    CHECK(askForPageOnce() == OK_LINE);
    CHECK(stopServer(pid));
}

// A finished CGI is answered and reaped: the server is left without a child. A body bigger
// than a pipe goes to the script in several writes.
static void testCgi()
{
    const pid_t pid = startServer(NO_FD_LIMIT);
    const int   fd = connectToServer();
    sendRequest(fd, "/cgi-bin/hello.py");
    const std::string answer = receiveAll(fd, 300);
    CHECK(answer.compare(0, std::strlen(OK_LINE), OK_LINE) == 0);
    CHECK(contains(answer, "\r\n\r\nhello from the CGI"));
    CHECK(waitForChildCount(pid, 0));   // no CGI, no zombie

    sendRequest(fd, "/cgi-bin/count.py", std::string(300000, 'x'));
    CHECK(contains(receiveAll(fd, 300), "\r\n\r\nread 300000 bytes"));
    close(fd);
    CHECK(stopServer(pid));
}

// A CGI child keeps only its stdin, stdout and stderr: not the listening socket, not a client,
// not the pipes of the other CGI. One whose client is reset stops at once; the other one is
// stopped and reaped when the server stops.
static void testCgiChildren()
{
    const pid_t pid = startServer(NO_FD_LIMIT);
    const int   first = connectToServer();
    const int   second = connectToServer();
    sendRequest(first, "/cgi-bin/sleep.py");
    sendRequest(second, "/cgi-bin/sleep.py");
    const std::vector<std::string> cgis = waitForCgis(pid, 2);
    CHECK(cgis.size() == 2);
    for (size_t i = 0; i < cgis.size(); ++i)
        CHECK(hasOnlyStandardFds(cgis[i]));

    resetConnection(first);
    CHECK(waitForChildCount(pid, 1));   // killed and reaped
    CHECK(waitForCgis(pid, 1).size() == 1);

    CHECK(stopServer(pid));
    for (size_t i = 0; i < cgis.size(); ++i)
        CHECK(wasReapedByServer(cgis[i]));
    close(second);
}

// While a CGI runs, its client's next request waits in the socket: no busy loop meanwhile, and
// both answers come in order.
static void testPipelinedDuringCgi()
{
    const pid_t pid = startServer(NO_FD_LIMIT);
    const int   fd = connectToServer();
    sendRequest(fd, "/cgi-bin/late.py");
    poll(NULL, 0, 100);
    sendRequest(fd, "/");
    const long ticksBefore = cpuTicks(pid);
    poll(NULL, 0, 700);
    CHECK(cpuTicks(pid) - ticksBefore < 20);   // a busy loop would use about 70

    const std::string answers = receiveAll(fd, 1500);
    const std::string::size_type late = answers.find("late answer");
    CHECK(late != std::string::npos);
    CHECK(answers.find(PAGE, late) != std::string::npos);
    close(fd);
    CHECK(stopServer(pid));
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    // A CGI the server leaves behind becomes a child of the test, not of init: see
    // wasReapedByServer().
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(CGI_DIR, 0755);
    FileUtils::writeFile(PAGE_PATH, PAGE);
    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        FileUtils::writeFile(inCgiDir(SCRIPTS[i].name), SCRIPTS[i].code);

    testOutOfMemory();
    testFdLimit();
    testCgi();
    testCgiChildren();
    testPipelinedDuringCgi();

    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        std::remove(inCgiDir(SCRIPTS[i].name).c_str());
    rmdir(CGI_DIR);
    std::remove(PAGE_PATH);
    rmdir(ROOT_DIR);
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
