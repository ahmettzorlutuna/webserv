#ifndef ICGICONTEXT_HPP
#define ICGICONTEXT_HPP

#include <sys/types.h>

#include <vector>

// What a Client needs from the server around it to run a CGI script. ServerManager
// implements it; the unit tests use a small stand-in.
class ICgiContext
{
public:
    virtual ~ICgiContext() {}

    // Every fd the server has open: listening sockets, clients, pipes of the other CGIs.
    // The child of a new CGI closes them all (see CgiProcess::start()).
    virtual std::vector<int> getServerFds() const = 0;

    // The pid of a stopped CGI (see CgiProcess::terminate()); -1 is ignored. It is reaped
    // with waitpid() later, without blocking the server. Never throws: a Client calls it
    // from its destructor too.
    virtual void reapLater(pid_t pid) = 0;
};

#endif
