#ifndef POLLER_HPP
#define POLLER_HPP

#include <poll.h>

#include <cstddef>
#include <vector>

// The only place in the project that calls poll(). ServerManager refills it
// every loop iteration from the state of its sockets and pipes, then reads
// the result by index.
class Poller
{
public:
    Poller();
    Poller(const Poller& other);
    Poller& operator=(const Poller& other);
    ~Poller();

    void clear();
    void add(int fd, short events);   // events: POLLIN, POLLOUT or both

    // Waits until a descriptor is ready or `timeoutMs` passed (-1 = no limit).
    // Returns how many descriptors are ready; 0 on timeout or failure.
    int wait(int timeoutMs);

    size_t size() const;
    int    getFd(size_t index) const;
    short  getRevents(size_t index) const;   // POLLIN, POLLOUT, POLLHUP, POLLERR...

private:
    std::vector<pollfd> _fds;
};

#endif
