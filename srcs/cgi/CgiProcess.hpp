#ifndef CGIPROCESS_HPP
#define CGIPROCESS_HPP

#include <sys/types.h>

#include <ctime>
#include <string>

#include "cgi/CgiRequest.hpp"

// One running CGI script. Its two pipes are watched by the single poll() of
// ServerManager: every read or write happens only after poll() reported it.
class CgiProcess
{
public:
    explicit CgiProcess(const CgiRequest& request);
    ~CgiProcess();                          // closes the pipes that are still open

    bool               start();             // pipe + fork + execve; false -> answer 500
    int                getStdinFd() const;  // -1 once closed
    int                getStdoutFd() const; // -1 once EOF was read
    void               writeOnce();         // one write() of the body; closes stdin when done
    void               readOnce();          // one read() of the output; 0 means EOF
    bool               isFinished() const;  // the whole output has been read
    bool               hasTimedOut(std::time_t now) const;
    pid_t              terminate();         // SIGKILL; returns the pid so it can be reaped
    const std::string& getOutput() const;

private:
    CgiProcess(const CgiProcess& other);             // owns file descriptors: not copyable
    CgiProcess& operator=(const CgiProcess& other);

    CgiRequest  _request;
    pid_t       _pid;
    int         _stdinFd;
    int         _stdoutFd;
    std::string _output;
    std::time_t _startTime;
};

#endif
