#ifndef CGIPROCESS_HPP
#define CGIPROCESS_HPP

#include <sys/types.h>

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

#include "cgi/CgiRequest.hpp"

// One running CGI script. Its two pipes are watched by the single poll() of
// ServerManager: every read or write happens only after poll() reported it.
// When the CGI is done (output complete, timed out or its client left), the owner
// calls terminate() and reaps the returned pid with waitpid().
class CgiProcess
{
public:
    // `body` is what the script reads on its stdin. It is taken over, not copied (it may be
    // 100 MB): the caller's string is left empty.
    CgiProcess(const CgiRequest& request, std::string& body);
    ~CgiProcess();                          // closes the pipes that are still open

    // pipe + fork + execve; false -> answer 500. serverFds are the other fds of the server
    // (listening sockets, clients, pipes of other CGIs): the child closes them.
    bool               start(const std::vector<int>& serverFds);
    int                getStdinFd() const;  // -1 once the body is written or the CGI stopped reading
    int                getStdoutFd() const; // -1 once EOF was read
    void               writeOnce();         // one write() of the body; closes stdin when done
    void               readOnce();          // one read() of the output; EOF closes stdout
    bool               isFinished() const;  // the whole output has been read
    bool               hasTimedOut(std::time_t now) const;   // silent for too long
    pid_t              terminate();         // SIGKILL; returns the pid so it can be reaped
    const std::string& getOutput() const;   // empty if the CGI wrote nothing or too much (502)
    void               takeOutput(std::string& output);   // moves it out: no copy, ours is empty then

private:
    CgiProcess(const CgiProcess& other);             // owns file descriptors: not copyable
    CgiProcess& operator=(const CgiProcess& other);

    void runChild(const int toChild[2], const int fromChild[2], const std::vector<int>& serverFds,
                  char* const argv[], char* const envp[]) const;
    void closeStdin();
    void closeStdout();

    CgiRequest  _request;
    std::string _body;         // freed as soon as it is written: only the output is kept then
    pid_t       _pid;          // -1 before start() and after terminate()
    int         _stdinFd;      // our end of the CGI's stdin
    int         _stdoutFd;     // our end of the CGI's stdout
    size_t      _bodyOffset;   // bytes of the body already written
    std::string _output;
    std::time_t _lastActivity; // the start, then the last successful read or write
};

#endif
