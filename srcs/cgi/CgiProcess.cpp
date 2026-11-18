#include "cgi/CgiProcess.hpp"

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>

#include "utils/Logger.hpp"

// A CGI that reads nothing of its body and writes no output for this long is killed and
// answered with 504. Like nginx's fastcgi_read_timeout it is the time between two reads or
// writes, not the time of the whole run: a script that is busy with a big body is not stopped.
const std::time_t CGI_TIMEOUT_SECONDS = 10;
// The output is kept in memory: a CGI writing more than this is answered with 502. The CGI
// program of the 42 tester sends a body of 100 MB back, so the limit has to be above that.
const size_t CGI_OUTPUT_LIMIT = 128 * 1024 * 1024;
// One read() of the output reads at most this many bytes.
const size_t CGI_READ_BUFFER_SIZE = 65536;

namespace
{
    void closePipe(const int fds[2])
    {
        close(fds[0]);
        close(fds[1]);
    }

    // The NULL-terminated array execve() takes. It does not change the strings; it only
    // takes them as char*.
    std::vector<char*> toCharPointers(const std::vector<std::string>& strings)
    {
        std::vector<char*> pointers;
        for (size_t i = 0; i < strings.size(); ++i)
            pointers.push_back(const_cast<char*>(strings[i].c_str()));
        pointers.push_back(NULL);
        return pointers;
    }

    // Logs a failed system call like nginx: fork() failed (Resource temporarily unavailable).
    // errno only explains the failure; none of these calls is a read or a write.
    void logFailure(const std::string& call)
    {
        const std::string reason = std::strerror(errno);
        Logger::error(call + " failed (" + reason + ")");
    }

    // Our ends are non-blocking. The ends of the child stay blocking: a CGI expects a
    // normal stdin and stdout (Python would get BlockingIOError otherwise).
    bool openPipes(int toChild[2], int fromChild[2])
    {
        if (pipe(toChild) == -1)
        {
            logFailure("pipe()");
            return false;
        }
        if (pipe(fromChild) == -1)
        {
            logFailure("pipe()");
            closePipe(toChild);
            return false;
        }
        if (fcntl(toChild[1], F_SETFL, O_NONBLOCK) == -1 || fcntl(fromChild[0], F_SETFL, O_NONBLOCK) == -1)
        {
            logFailure("fcntl()");
            closePipe(toChild);
            closePipe(fromChild);
            return false;
        }
        return true;
    }

    // The child after a failed chdir() or execve(): logs why and ends with status 1.
    // It must never get back to the event loop, not even through an exception.
    void exitChild(const char* call, const std::string& path)
    {
        try
        {
            logFailure(std::string(call) + " \"" + path + "\"");
        }
        catch (...)
        {
        }
        std::exit(1);
    }
}

CgiProcess::CgiProcess(const CgiRequest& request, std::string& body)
    : _request(request),
      _body(),
      _pid(-1),
      _stdinFd(-1),
      _stdoutFd(-1),
      _bodyOffset(0),
      _output(),
      _lastActivity(std::time(NULL))
{
    _body.swap(body);
}

CgiProcess::~CgiProcess()
{
    closeStdin();
    closeStdout();
}

bool CgiProcess::start(const std::vector<int>& serverFds)
{
    if (_request.interpreter.empty() || _request.scriptName.empty())
        return false;

    // Built before fork(), so the child only calls dup2, close, chdir and execve.
    std::vector<std::string> arguments;
    arguments.push_back(_request.interpreter);
    arguments.push_back(_request.scriptName);
    std::vector<char*> argv = toCharPointers(arguments);
    std::vector<char*> envp = toCharPointers(_request.env);

    int toChild[2];     // the body: we write [1], the CGI reads [0] as its stdin
    int fromChild[2];   // the output: the CGI writes [1] as its stdout, we read [0]
    if (!openPipes(toChild, fromChild))
        return false;
    // A buffered log line would be printed twice: by us and by std::exit() in the child.
    std::cout.flush();
    std::cerr.flush();
    const pid_t pid = fork();
    if (pid == -1)
    {
        logFailure("fork()");
        closePipe(toChild);
        closePipe(fromChild);
        return false;
    }
    if (pid == 0)
        runChild(toChild, fromChild, serverFds, &argv[0], &envp[0]);   // never returns
    close(toChild[0]);
    close(fromChild[1]);
    _pid = pid;
    _stdinFd = toChild[1];
    _stdoutFd = fromChild[0];
    _lastActivity = std::time(NULL);
    if (_body.empty())
        closeStdin();   // nothing to send: the CGI reads EOF at once
    return true;
}

// In the child: stdin and stdout become the pipes, then the script runs in its own
// directory. Ends with execve() or std::exit(1), never returns.
void CgiProcess::runChild(const int toChild[2], const int fromChild[2], const std::vector<int>& serverFds,
                          char* const argv[], char* const envp[]) const
{
    if (dup2(toChild[0], STDIN_FILENO) == -1 || dup2(fromChild[1], STDOUT_FILENO) == -1)
        std::exit(1);
    closePipe(toChild);
    closePipe(fromChild);
    // An inherited copy would keep a client connection open, or keep another CGI from
    // ever reading EOF on its stdin.
    for (size_t i = 0; i < serverFds.size(); ++i)
        close(serverFds[i]);
    std::signal(SIGPIPE, SIG_DFL);   // an ignored signal would stay ignored after execve()
    if (chdir(_request.workingDir.c_str()) == -1)
        exitChild("chdir()", _request.workingDir);
    execve(_request.interpreter.c_str(), argv, envp);
    exitChild("execve()", _request.interpreter);
}

int CgiProcess::getStdinFd() const
{
    return _stdinFd;
}

int CgiProcess::getStdoutFd() const
{
    return _stdoutFd;
}

// Called for any event on the stdin pipe: POLLOUT, or POLLERR once the CGI stopped reading.
void CgiProcess::writeOnce()
{
    if (_stdinFd == -1)
        return;
    const ssize_t written = write(_stdinFd, _body.data() + _bodyOffset, _body.size() - _bodyOffset);
    if (written <= 0)   // -1: the CGI exited or closed its stdin (errno is not read)
    {
        closeStdin();   // the output is still read
        return;
    }
    _bodyOffset += static_cast<size_t>(written);
    _lastActivity = std::time(NULL);
    if (_bodyOffset == _body.size())
        closeStdin();   // EOF tells the CGI that the body is complete
}

// Called for any event on the stdout pipe: POLLIN, or only POLLHUP once the CGI exited.
void CgiProcess::readOnce()
{
    if (_stdoutFd == -1)
        return;
    char          buffer[CGI_READ_BUFFER_SIZE];
    const ssize_t received = read(_stdoutFd, buffer, sizeof(buffer));
    if (received <= 0)   // 0: EOF, the output is complete; -1: error (errno is not read)
    {
        closeStdout();
        return;
    }
    if (_output.size() + static_cast<size_t>(received) > CGI_OUTPUT_LIMIT)
    {
        _output.clear();   // an empty output is answered with 502
        closeStdout();     // the CGI gets EPIPE or SIGPIPE if it writes more
        return;
    }
    _output.append(buffer, static_cast<size_t>(received));
    _lastActivity = std::time(NULL);
}

bool CgiProcess::isFinished() const
{
    return _stdoutFd == -1;
}

bool CgiProcess::hasTimedOut(std::time_t now) const
{
    return now - _lastActivity >= CGI_TIMEOUT_SECONDS;
}

// SIGKILL changes nothing for a CGI that already exited. Its pid stays reserved until the
// caller reaps it, so the signal never hits another process. The pid is handed over only
// once: -1 afterwards (and before start()).
pid_t CgiProcess::terminate()
{
    const pid_t pid = _pid;
    if (pid > 0)
        kill(pid, SIGKILL);
    _pid = -1;
    return pid;
}

const std::string& CgiProcess::getOutput() const
{
    return _output;
}

void CgiProcess::takeOutput(std::string& output)
{
    std::string().swap(output);   // whatever `output` held is freed, not kept by us
    _output.swap(output);
}

// Nothing more is written after this, so the body is freed now: while the output of the CGI
// comes in, a big body does not have to stay in memory next to it.
void CgiProcess::closeStdin()
{
    if (_stdinFd != -1)
    {
        close(_stdinFd);
        _stdinFd = -1;
    }
    std::string().swap(_body);
    _bodyOffset = 0;
}

void CgiProcess::closeStdout()
{
    if (_stdoutFd != -1)
    {
        close(_stdoutFd);
        _stdoutFd = -1;
    }
}
