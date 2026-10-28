// Unit tests for Client (stage 1: fixed answer). The other end of a socketpair()
// plays the browser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/client_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/client_test && ./obj/client_test
#include <sys/socket.h>
#include <unistd.h>

#include <csignal>
#include <ctime>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/Client.hpp"

// The access log of the Client goes here instead of the terminal, so the tests can read it.
static std::ostringstream g_accessLog;

// fds[0] goes to the Client (which closes it), fds[1] stays with the test.
static bool connectPair(int fds[2])
{
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

static Client* makeClient(int fd)
{
    ConnectionInfo info;
    info.remoteAddress = "127.0.0.1";
    return new Client(fd, info, std::vector<const ServerConfig*>());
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

static bool startsWith(const std::string& text, const std::string& prefix)
{
    return text.compare(0, prefix.size(), prefix) == 0;
}

static bool endsWith(const std::string& text, const std::string& suffix)
{
    return text.size() >= suffix.size()
        && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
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
    g_accessLog.str("");
    sendText(fds[1], "\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(contains(g_accessLog.str(), "127.0.0.1 - - ["));
    CHECK(endsWith(g_accessLog.str(), "] \"GET / HTTP/1.1\" 200 6\n"));

    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);   // "Connection: close"
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(response, "\r\nContent-Type: text/plain\r\n"));
    CHECK(contains(response, "\r\nContent-Length: 6\r\n"));
    CHECK(contains(response, "\r\nConnection: close\r\n"));
    CHECK(endsWith(response, "\r\n\r\nhello\n"));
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

static void testTimeoutClock()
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

// Half a request and then silence: 408, sent before the connection closes.
static void testTimeoutWithPartialRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0]);
    sendText(fds[1], "GET /slow HTTP/1.1\r\nHost: loc");
    client->readOnce();
    CHECK(client->getState() == Client::READING);

    g_accessLog.str("");
    client->handleTimeout();
    CHECK(client->getState() == Client::WRITING);
    CHECK(!client->isTimedOut(std::time(NULL) + 30));   // the 408 gets its own timeout
    CHECK(contains(g_accessLog.str(), "\"GET /slow HTTP/1.1\" 408 "));

    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 408 Request Timeout\r\n"));
    CHECK(contains(response, "\r\nConnection: close\r\n"));
    CHECK(contains(response, "<title>408 Request Timeout</title>"));
    delete client;
    close(fds[1]);
}

// Nothing arrived (an idle connection) or the client does not read: closed without a word.
static void testTimeoutWithoutRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* idle = makeClient(fds[0]);
    g_accessLog.str("");
    idle->handleTimeout();
    CHECK(idle->getState() == Client::CLOSING);
    CHECK(g_accessLog.str().empty());
    delete idle;
    close(fds[1]);

    CHECK(connectPair(fds));
    Client* notReading = makeClient(fds[0]);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    notReading->readOnce();
    CHECK(notReading->getState() == Client::WRITING);
    notReading->handleTimeout();
    CHECK(notReading->getState() == Client::CLOSING);
    delete notReading;
    close(fds[1]);
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    std::streambuf* const terminal = std::cout.rdbuf(g_accessLog.rdbuf());
    testRequestInPieces();
    testClientHangsUp();
    testClientGoneWhileWriting();
    testOversizedRequest();
    testTimeoutClock();
    testTimeoutWithPartialRequest();
    testTimeoutWithoutRequest();
    std::cout.rdbuf(terminal);
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
