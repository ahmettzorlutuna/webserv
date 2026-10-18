#include "core/Poller.hpp"

Poller::Poller()
    : _fds()
{
}

Poller::Poller(const Poller& other)
    : _fds(other._fds)
{
}

Poller& Poller::operator=(const Poller& other)
{
    if (this != &other)
        _fds = other._fds;
    return *this;
}

Poller::~Poller()
{
}

void Poller::clear()
{
    _fds.clear();
}

void Poller::add(int fd, short events)
{
    pollfd entry;
    entry.fd = fd;
    entry.events = events;
    entry.revents = 0;
    _fds.push_back(entry);
}

int Poller::wait(int timeoutMs)
{
    // &_fds[0] is undefined behaviour for an empty vector.
    pollfd*   fds = _fds.empty() ? NULL : &_fds[0];
    const int ready = poll(fds, static_cast<nfds_t>(_fds.size()), timeoutMs);
    // -1 (for example a signal arrived) is handled like a timeout; errno is not read.
    if (ready < 0)
        return 0;
    return ready;
}

size_t Poller::size() const
{
    return _fds.size();
}

int Poller::getFd(size_t index) const
{
    return _fds.at(index).fd;
}

short Poller::getRevents(size_t index) const
{
    return _fds.at(index).revents;
}
