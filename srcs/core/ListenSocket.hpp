#ifndef LISTENSOCKET_HPP
#define LISTENSOCKET_HPP

#include <string>
#include <vector>

#include "config/ServerConfig.hpp"

// One listening TCP socket for one host:port (nginx's ngx_listening_t).
// Every server block listening on this address is a candidate for its
// requests; the first one is the default server.
class ListenSocket
{
public:
    explicit ListenSocket(const ListenAddress& address);
    ~ListenSocket();

    // socket -> setsockopt(SO_REUSEADDR) -> bind -> listen -> O_NONBLOCK.
    // Throws std::runtime_error with an nginx-like message on failure.
    void open();

    // Accepts one waiting connection: returns its non-blocking fd and fills
    // `remoteAddress` ("127.0.0.1"), or returns -1 to skip it this time.
    // Call it only after poll() reported POLLIN on getFd().
    int acceptClient(std::string& remoteAddress) const;

    void addServer(const ServerConfig* server);

    int                                     getFd() const;     // -1 until open()
    const ListenAddress&                    getAddress() const;
    const std::vector<const ServerConfig*>& getServers() const;

private:
    ListenSocket(const ListenSocket& other);             // owns a file descriptor: not copyable
    ListenSocket& operator=(const ListenSocket& other);

    void closeAndThrow(const std::string& call);

    ListenAddress                    _address;
    int                              _fd;
    std::vector<const ServerConfig*> _servers;
};

#endif
