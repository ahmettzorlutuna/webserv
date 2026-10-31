// Unit tests for ListenSocket and Poller. They open sockets on 127.0.0.1:48080.
// Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/listen_socket_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/listen_socket_test && ./obj/listen_socket_test
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <stdexcept>
#include <string>

#include "check.hpp"
#include "core/ListenSocket.hpp"
#include "core/Poller.hpp"

const int TEST_PORT = 48080;

// Returns the error message of listener.open(), or "" when it opens fine.
static std::string openError(ListenSocket& listener)
{
    try
    {
        listener.open();
    }
    catch (const std::runtime_error& e)
    {
        return e.what();
    }
    return "";
}

// A blocking client connection to 127.0.0.1:port, like curl would make.
static int connectTo(int port)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd == -1 || connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1)
    {
        if (fd != -1)
            close(fd);
        return -1;
    }
    return fd;
}

static void testPollerWithoutFds()
{
    Poller poller;
    CHECK(poller.size() == 0);
    CHECK(poller.wait(0) == 0);   // poll(NULL, 0, 0): no crash
}

static void testListenAndAccept()
{
    ListenSocket listener(ListenAddress("127.0.0.1", TEST_PORT));
    CHECK(listener.getFd() == -1);
    CHECK(openError(listener).empty());
    CHECK(listener.getFd() != -1);

    // A second socket on the same address fails cleanly (second ./webserv instance).
    ListenSocket second(ListenAddress("127.0.0.1", TEST_PORT));
    CHECK(openError(second) == "bind() to 127.0.0.1:48080 failed (Address already in use)");
    CHECK(second.getFd() == -1);

    // Nobody connected yet: poll times out and accept has nothing to return.
    Poller poller;
    poller.add(listener.getFd(), POLLIN);
    CHECK(poller.size() == 1 && poller.getFd(0) == listener.getFd());
    CHECK(poller.wait(0) == 0 && poller.getRevents(0) == 0);
    std::string remoteAddress;
    CHECK(listener.acceptClient(remoteAddress) == -1);   // would block forever without O_NONBLOCK

    // A client connects: poll wakes up with POLLIN on the listener.
    const int client = connectTo(TEST_PORT);
    CHECK(client != -1);
    CHECK(poller.wait(1000) == 1 && (poller.getRevents(0) & POLLIN));
    const int accepted = listener.acceptClient(remoteAddress);
    CHECK(accepted != -1 && remoteAddress == "127.0.0.1");

    // Small responses must not wait for the ACK of the response before them.
    int       noDelay = 0;
    socklen_t optionLength = sizeof(noDelay);
    CHECK(getsockopt(accepted, IPPROTO_TCP, TCP_NODELAY, &noDelay, &optionLength) == 0 && noDelay != 0);

    // The loop rebuilds the set every iteration.
    poller.clear();
    CHECK(poller.size() == 0);
    poller.add(accepted, POLLIN | POLLOUT);
    CHECK(poller.wait(1000) == 1 && (poller.getRevents(0) & POLLOUT) && !(poller.getRevents(0) & POLLIN));

    if (accepted != -1)
        close(accepted);
    if (client != -1)
        close(client);
}

static void testServers()
{
    ServerConfig first;
    ServerConfig second;
    ListenSocket listener(ListenAddress("0.0.0.0", TEST_PORT));
    listener.addServer(&first);
    listener.addServer(&second);
    CHECK(listener.getServers().size() == 2 && listener.getServers()[0] == &first);
    CHECK(listener.getAddress().host == "0.0.0.0" && listener.getAddress().port == TEST_PORT);
}

int main()
{
    testPollerWithoutFds();
    testListenAndAccept();
    testServers();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
