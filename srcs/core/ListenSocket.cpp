#include "core/ListenSocket.hpp"

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "utils/StringUtils.hpp"

static std::string addressToText(const ListenAddress& address)
{
    return address.host + ":" + StringUtils::toString(address.port);
}

// "127.0.0.1" from an IPv4 address in host byte order (inet_ntoa is not allowed).
static std::string ipToString(uint32_t ip)
{
    return StringUtils::toString((ip >> 24) & 0xFF) + "." + StringUtils::toString((ip >> 16) & 0xFF)
         + "." + StringUtils::toString((ip >> 8) & 0xFF) + "." + StringUtils::toString(ip & 0xFF);
}

// Turns "0.0.0.0", "127.0.0.1" or "localhost" into the IPv4 address to bind.
static sockaddr_in resolve(const ListenAddress& address)
{
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    addrinfo*         result = NULL;
    const std::string port = StringUtils::toString(address.port);
    const int         status = getaddrinfo(address.host.c_str(), port.c_str(), &hints, &result);
    if (status != 0)
    {
        throw std::runtime_error("host not found in \"" + addressToText(address)
                                 + "\" of the \"listen\" directive (" + gai_strerror(status) + ")");
    }
    sockaddr_in socketAddress;
    std::memcpy(&socketAddress, result->ai_addr, sizeof(socketAddress));
    freeaddrinfo(result);
    return socketAddress;
}

ListenSocket::ListenSocket(const ListenAddress& address)
    : _address(address), _fd(-1), _servers()
{
}

ListenSocket::~ListenSocket()
{
    if (_fd != -1)
        close(_fd);
}

void ListenSocket::open()
{
    const sockaddr_in socketAddress = resolve(_address);

    _fd = socket(AF_INET, SOCK_STREAM, 0);
    if (_fd == -1)
        closeAndThrow("socket()");
    // Lets a restarted server bind again while old connections are in TIME_WAIT.
    const int on = 1;
    if (setsockopt(_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1)
        closeAndThrow("setsockopt(SO_REUSEADDR)");
    if (bind(_fd, reinterpret_cast<const sockaddr*>(&socketAddress), sizeof(socketAddress)) == -1)
        closeAndThrow("bind()");
    if (listen(_fd, SOMAXCONN) == -1)
        closeAndThrow("listen()");
    if (fcntl(_fd, F_SETFL, O_NONBLOCK) == -1)
        closeAndThrow("fcntl(O_NONBLOCK)");
}

int ListenSocket::acceptClient(std::string& remoteAddress) const
{
    sockaddr_in clientAddress;
    socklen_t   length = sizeof(clientAddress);
    const int   fd = accept(_fd, reinterpret_cast<sockaddr*>(&clientAddress), &length);
    if (fd == -1)
        return -1;
    // An accepted socket does not inherit O_NONBLOCK from the listening socket.
    if (fcntl(fd, F_SETFL, O_NONBLOCK) == -1)
    {
        close(fd);
        return -1;
    }
    // Nagle would hold a small response back until the client acknowledges the one before
    // it: pipelined answers on a keep-alive connection would wait 40 ms each time. Only
    // speed depends on it, so a failure is not a reason to drop the client.
    const int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    remoteAddress = ipToString(ntohl(clientAddress.sin_addr.s_addr));
    return fd;
}

void ListenSocket::addServer(const ServerConfig* server)
{
    _servers.push_back(server);
}

int ListenSocket::getFd() const
{
    return _fd;
}

const ListenAddress& ListenSocket::getAddress() const
{
    return _address;
}

const std::vector<const ServerConfig*>& ListenSocket::getServers() const
{
    return _servers;
}

// Startup error: errno is read only to explain the failure, before close() changes it.
void ListenSocket::closeAndThrow(const std::string& call)
{
    const std::string reason = std::strerror(errno);
    if (_fd != -1)
    {
        close(_fd);
        _fd = -1;
    }
    throw std::runtime_error(call + " to " + addressToText(_address) + " failed (" + reason + ")");
}
