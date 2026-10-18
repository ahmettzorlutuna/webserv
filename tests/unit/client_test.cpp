// Unit tests for Client (stage 1: fixed answer). The other end of a socketpair()
// plays the browser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/client_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/client_test && ./obj/client_test
#include <sys/socket.h>
#include <unistd.h>

#include <csignal>
#include <ctime>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/Client.hpp"

const std::string FIXED_RESPONSE = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                                   "Content-Length: 6\r\nConnection: close\r\n\r\nhello\n";

// fds[0] goes to the Client (which closes it), fds[1] stays with the test.
static bool connectPair(int fds[2])
{
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

static Client* makeClient(int fd)
{
    return new Client(fd, ConnectionInfo(), std::vector<const ServerConfig*>());
}

static void sendText(int fd, const std::string& text)
{
    CHECK(write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
}

static std::string receiveText(int fd)
{
    char          buffer[4096];
    const ssize_t received = read(fd, buffer, sizeof(buffer));
    return received > 0 ? std::string(buffer, static_cast<size_t>(received)) : "";
}

// The end of the headers arrives in two pieces ("\r\n\r" + "\n").
static void testRequestInPieces()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0]);
    CHECK(client->getFd() == fds[0] && client->getState() == Client::READING);

    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r");
    client->readOnce();
    CHECK(client->getState() == Client::READING);
    sendText(fds[1], "\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);

    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);   // "Connection: close"
    CHECK(receiveText(fds[1]) == FIXED_RESPONSE);
    delete client;
    close(fds[1]);
}

// recv() returns 0: the browser closed the connection.
static void testClientHangsUp()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0]);
    close(fds[1]);
    client->readOnce();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
}

// send() returns -1 (SIGPIPE is ignored like in main.cpp): the server lives on.
static void testClientGoneWhileWriting()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0]);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    close(fds[1]);
    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
}

// Endless headers without "\r\n\r\n" are cut off instead of filling the memory.
static void testOversizedRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0]);
    sendText(fds[1], std::string(70000, 'a'));
    for (int i = 0; i < 3 && client->getState() == Client::READING; ++i)
        client->readOnce();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
    close(fds[1]);
}

static void testTimeout()
{
    int fds[2];
    CHECK(connectPair(fds));
    const std::time_t start = std::time(NULL);
    Client*           client = makeClient(fds[0]);
    CHECK(!client->isTimedOut(start));
    CHECK(!client->isTimedOut(start + 58));
    CHECK(client->isTimedOut(start + 120));
    client->markClosing();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
    close(fds[1]);
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    testRequestInPieces();
    testClientHangsUp();
    testClientGoneWhileWriting();
    testOversizedRequest();
    testTimeout();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
