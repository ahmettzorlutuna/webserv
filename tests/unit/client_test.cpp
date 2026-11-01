// Unit tests for Client: the bytes of a request go through RequestParser, Router and
// RequestDispatcher. The other end of a socketpair() plays the browser. Run them from the
// repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/client_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/client_test && ./obj/client_test
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/Client.hpp"
#include "utils/FileUtils.hpp"

// The two sites below are built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/client_test_tmp";
static const char* const MAIN_PAGE = "<h1>main</h1>\n";   // 14 bytes
static const char* const SECOND_PAGE = "<h1>second</h1>\n";
static const char* const CUSTOM_400_PAGE = "<h1>custom 400</h1>\n";
// Small on purpose: a test goes over it with a few bytes.
const size_t BODY_LIMIT = 10;

// The access log of the Client goes here instead of the terminal, so the tests can read it.
static std::ostringstream g_accessLog;
// The servers of one listen address, like port 8080 in default.conf: the first is the default.
static std::vector<const ServerConfig*> g_servers;

static std::string inRoot(const std::string& name)
{
    return std::string(ROOT_DIR) + "/" + name;
}

static void createTestFiles()
{
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(inRoot("main").c_str(), 0755);
    mkdir(inRoot("second").c_str(), 0755);
    FileUtils::writeFile(inRoot("main/index.html"), MAIN_PAGE);
    FileUtils::writeFile(inRoot("main/400.html"), CUSTOM_400_PAGE);
    FileUtils::writeFile(inRoot("second/index.html"), SECOND_PAGE);
}

static void removeTestFiles()
{
    std::remove(inRoot("main/index.html").c_str());
    std::remove(inRoot("main/400.html").c_str());
    std::remove(inRoot("second/index.html").c_str());
    rmdir(inRoot("main").c_str());
    rmdir(inRoot("second").c_str());
    rmdir(ROOT_DIR);
}

// A server with only the "location /" ConfigParser adds (GET, index.html), and a small body limit.
static ServerConfig makeServer(const std::string& name, const std::string& root)
{
    LocationConfig location;
    location.setRoot(root);
    location.setClientMaxBodySize(BODY_LIMIT);
    location.setErrorPage(400, "/400.html");
    ServerConfig server;
    server.addServerName(name);
    server.addLocation(location);
    return server;
}

// fds[0] goes to the Client (which closes it), fds[1] stays with the test.
static bool connectPair(int fds[2])
{
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

static Client* makeClient(int fd, const std::vector<const ServerConfig*>& servers)
{
    ConnectionInfo info;
    info.remoteAddress = "127.0.0.1";
    return new Client(fd, info, servers);
}

static void sendText(int fd, const std::string& text)
{
    CHECK(write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
}

// Called after writeOnce(), when the answer is already in the socket. MSG_DONTWAIT makes a
// missing answer fail the test instead of blocking it forever.
static std::string receiveText(int fd)
{
    char          buffer[4096];
    const ssize_t received = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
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

// One request and its answer on an open connection. g_accessLog keeps the line of this request.
static std::string exchange(Client& client, int peer, const std::string& request)
{
    sendText(peer, request);
    g_accessLog.str("");
    client.readOnce();
    CHECK(client.getState() == Client::WRITING);
    client.writeOnce();
    return receiveText(peer);
}

// Sends a whole request in one piece, on a new connection, and returns the answer.
static std::string answerTo(const std::string& request)
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    const std::string response = exchange(*client, fds[1], request);
    delete client;
    close(fds[1]);
    return response;
}

// The end of the headers arrives in two pieces ("\r\n\r" + "\n"); the page comes from its file.
static void testRequestInPieces()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    CHECK(client->getFd() == fds[0] && client->getState() == Client::READING);

    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r");
    client->readOnce();
    CHECK(client->getState() == Client::READING);
    g_accessLog.str("");
    sendText(fds[1], "\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(contains(g_accessLog.str(), "127.0.0.1 - - ["));
    CHECK(endsWith(g_accessLog.str(), "] \"GET / HTTP/1.1\" 200 14\n"));

    client->writeOnce();
    CHECK(client->getState() == Client::READING);
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(response, "\r\nContent-Type: text/html\r\n"));
    CHECK(contains(response, "\r\nContent-Length: 14\r\n"));
    CHECK(contains(response, "\r\nConnection: keep-alive\r\n"));
    CHECK(endsWith(response, std::string("\r\n\r\n") + MAIN_PAGE));
    delete client;
    close(fds[1]);
}

// The Host header picks the server; an unknown name gets the default (first) one.
static void testHostChoosesTheServer()
{
    CHECK(endsWith(answerTo("GET / HTTP/1.1\r\nHost: example.com:8080\r\n\r\n"), SECOND_PAGE));
    CHECK(endsWith(answerTo("GET / HTTP/1.1\r\nHost: unknown.org\r\n\r\n"), MAIN_PAGE));
}

// HEAD gets the headers of GET, Content-Length included, but no body: the log says 0 bytes.
static void testHeadHasNoBody()
{
    const std::string response = answerTo("HEAD / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(startsWith(response, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(response, "\r\nContent-Length: 14\r\n"));
    CHECK(endsWith(response, "\r\n\r\n"));
    CHECK(endsWith(g_accessLog.str(), "\"HEAD / HTTP/1.1\" 200 0\n"));
}

// A request the parser refuses gets the error page of its status. Without a valid request
// line, the access log shows "-".
static void testInvalidRequests()
{
    const std::string response = answerTo("HELLO\r\n\r\n");
    CHECK(startsWith(response, "HTTP/1.1 400 Bad Request\r\n"));
    CHECK(contains(response, "\r\nConnection: close\r\n"));
    CHECK(contains(response, "<title>400 Bad Request</title>"));
    CHECK(contains(g_accessLog.str(), "] \"-\" 400 "));

    CHECK(startsWith(answerTo("GET / HTTP/1.1\r\n\r\n"), "HTTP/1.1 400 "));   // no Host
    CHECK(contains(g_accessLog.str(), "\"GET / HTTP/1.1\" 400 "));
    CHECK(startsWith(answerTo("PATCH / HTTP/1.1\r\nHost: localhost\r\n\r\n"), "HTTP/1.1 501 "));
    CHECK(startsWith(answerTo("GET / HTTP/2.0\r\nHost: localhost\r\n\r\n"), "HTTP/1.1 505 "));
}

// An endless request line is cut off with 414 instead of filling the memory.
static void testOversizedRequestLine()
{
    CHECK(startsWith(answerTo(std::string(10000, 'a')), "HTTP/1.1 414 URI Too Long\r\n"));
}

// The body limit of the location is set as soon as the headers are in: a body announced
// bigger than the limit gets 413 at once, before a single byte of it was sent.
static void testBodyOverTheLimit()
{
    const std::string response =
        answerTo("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 11\r\n\r\n");
    CHECK(startsWith(response, "HTTP/1.1 413 Content Too Large\r\n"));
    CHECK(contains(g_accessLog.str(), "\"POST / HTTP/1.1\" 413 "));
}

// A body within the limit may come in several pieces: the answer waits for all of it.
static void testBodyInPieces()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 10\r\n\r\nhello");
    client->readOnce();
    CHECK(client->getState() == Client::READING);
    sendText(fds[1], "world");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    // The whole request is there, so the dispatcher answers: "location /" allows only GET.
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 405 Method Not Allowed\r\n"));
    delete client;
    close(fds[1]);
}

// A Client always gets the servers of its address. Without any, it answers 500 instead of
// crashing on a missing location.
static void testWithoutServers()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], std::vector<const ServerConfig*>());
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 500 Internal Server Error\r\n"));
    delete client;
    close(fds[1]);
}

// HTTP/1.1 keeps the connection open. Each request on it is parsed and routed from scratch:
// the second one goes to another server, and a 404 does not end the connection.
static void testKeepAlive()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);

    const std::string first = exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(client->getState() == Client::READING);
    CHECK(contains(first, "\r\nConnection: keep-alive\r\n"));
    CHECK(endsWith(first, MAIN_PAGE));

    const std::string second = exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: example.com\r\n\r\n");
    CHECK(client->getState() == Client::READING);
    CHECK(endsWith(second, SECOND_PAGE));
    CHECK(endsWith(g_accessLog.str(), "\"GET / HTTP/1.1\" 200 16\n"));

    const std::string third = exchange(*client, fds[1], "GET /missing HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(client->getState() == Client::READING);
    CHECK(startsWith(third, "HTTP/1.1 404 "));
    CHECK(contains(third, "\r\nConnection: keep-alive\r\n"));

    const std::string last = exchange(*client, fds[1],
                                      "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    CHECK(client->getState() == Client::CLOSING);
    CHECK(contains(last, "\r\nConnection: close\r\n"));
    CHECK(endsWith(last, MAIN_PAGE));
    delete client;
    close(fds[1]);
}

// HTTP/1.0 closes the connection unless the client asks to keep it.
static void testKeepAliveInHttp10()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* closing = makeClient(fds[0], g_servers);
    CHECK(contains(exchange(*closing, fds[1], "GET / HTTP/1.0\r\n\r\n"), "\r\nConnection: close\r\n"));
    CHECK(closing->getState() == Client::CLOSING);
    delete closing;
    close(fds[1]);

    CHECK(connectPair(fds));
    Client* keeping = makeClient(fds[0], g_servers);
    const std::string response = exchange(*keeping, fds[1], "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
    CHECK(contains(response, "\r\nConnection: keep-alive\r\n"));
    CHECK(keeping->getState() == Client::READING);
    delete keeping;
    close(fds[1]);
}

// One recv() brings three requests. They are answered in order, one at a time, and no other
// recv() is needed: the answer to the next one is queued as soon as the last one is out.
static void testPipelining()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"
                     "GET /missing HTTP/1.1\r\nHost: localhost\r\n\r\n"
                     "GET / HTTP/1.1\r\nHost: example.com\r\n\r\n");
    g_accessLog.str("");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(!contains(g_accessLog.str(), "/missing"));   // one answer at a time

    client->writeOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(endsWith(receiveText(fds[1]), MAIN_PAGE));
    CHECK(contains(g_accessLog.str(), "\"GET /missing HTTP/1.1\" 404 "));

    client->writeOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 404 "));

    client->writeOnce();
    CHECK(client->getState() == Client::READING);
    CHECK(endsWith(receiveText(fds[1]), SECOND_PAGE));
    delete client;
    close(fds[1]);
}

// A body ends where its Content-Length says: the next bytes are the next request.
static void testPipelinedAfterBody()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 5\r\n\r\nhello"
                     "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    client->writeOnce();
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 405 "));
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    CHECK(endsWith(receiveText(fds[1]), MAIN_PAGE));
    CHECK(client->getState() == Client::READING);
    delete client;
    close(fds[1]);
}

// The start of the next request came with the last one. Its rest arrives later, or never:
// then the connection is not idle, and the timeout answers 408.
static void testPipelinedPartialRequest()
{
    const std::string whole = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\nGET /sl";
    int               fds[2];

    CHECK(connectPair(fds));
    Client* patient = makeClient(fds[0], g_servers);
    CHECK(endsWith(exchange(*patient, fds[1], whole), MAIN_PAGE));
    CHECK(patient->getState() == Client::READING);
    const std::string response = exchange(*patient, fds[1], "ow HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(startsWith(response, "HTTP/1.1 404 "));
    CHECK(contains(g_accessLog.str(), "\"GET /slow HTTP/1.1\" 404 "));
    delete patient;
    close(fds[1]);

    CHECK(connectPair(fds));
    Client* stalled = makeClient(fds[0], g_servers);
    CHECK(endsWith(exchange(*stalled, fds[1], whole), MAIN_PAGE));
    stalled->handleTimeout();
    CHECK(stalled->getState() == Client::WRITING);
    stalled->writeOnce();
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 408 "));
    CHECK(stalled->getState() == Client::CLOSING);
    delete stalled;
    close(fds[1]);
}

// A connection that waits for its next request closes without a word when the timeout comes.
static void testIdleKeepAliveConnection()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    g_accessLog.str("");
    client->handleTimeout();
    CHECK(client->getState() == Client::CLOSING);
    CHECK(g_accessLog.str().empty());
    CHECK(receiveText(fds[1]).empty());
    delete client;
    close(fds[1]);
}

// After a refused request nothing that follows can be trusted, so the rest is not answered.
static void testPipelinedInvalidRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\nHELLO\r\n\r\n"
                     "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    client->writeOnce();
    CHECK(client->getState() == Client::WRITING);
    CHECK(endsWith(receiveText(fds[1]), MAIN_PAGE));
    client->writeOnce();
    CHECK(client->getState() == Client::DRAINING);
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 400 "));
    CHECK(contains(response, "\r\nConnection: close\r\n"));
    delete client;
    close(fds[1]);
}

// "Connection: close" is the last request of the connection, whatever came after it.
static void testNothingAnsweredAfterClose()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"
                     "GET /missing HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);
    CHECK(endsWith(receiveText(fds[1]), MAIN_PAGE));
    CHECK(receiveText(fds[1]).empty());
    delete client;
    close(fds[1]);
}

// A route belongs to one request. The location of the last request has a custom 400 page; a
// new request refused before its headers are in has no location yet and gets the default page.
static void testRouteEndsWithTheRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    const std::string response = exchange(*client, fds[1], "HELLO\r\n\r\n");
    CHECK(contains(response, "<title>400 Bad Request</title>"));
    delete client;
    close(fds[1]);

    // After routing, the same refusal uses the page of the location.
    const std::string routed = answerTo("POST / HTTP/1.1\r\nHost: localhost\r\n"
                                        "Transfer-Encoding: chunked\r\n\r\nnot-a-size\r\n");
    CHECK(startsWith(routed, "HTTP/1.1 400 "));
    CHECK(endsWith(routed, CUSTOM_400_PAGE));
}

// A client may still be sending the rest of a refused request. Only our side closes: it sees
// the end of the answer, and what it still sends is dropped instead of causing a reset.
static void testDrainAfterRefusedRequest()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    const std::string response =
        exchange(*client, fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 11\r\n\r\n");
    CHECK(startsWith(response, "HTTP/1.1 413 "));
    CHECK(client->getState() == Client::DRAINING);
    char byte = 0;
    CHECK(recv(fds[1], &byte, 1, MSG_DONTWAIT) == 0);   // the end of the stream

    g_accessLog.str("");
    sendText(fds[1], "hello world");
    client->readOnce();
    CHECK(client->getState() == Client::DRAINING);
    CHECK(g_accessLog.str().empty());                   // dropped, not parsed

    close(fds[1]);
    client->readOnce();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
}

// Draining has its own short limit. A client that keeps sending does not move it, and the end
// of it closes the connection without another answer.
static void testDrainTimeout()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    exchange(*client, fds[1], "HELLO\r\n\r\n");
    CHECK(client->getState() == Client::DRAINING);
    const std::time_t sent = std::time(NULL);
    CHECK(!client->isTimedOut(sent + 3));
    CHECK(client->isTimedOut(sent + 5));

    while (std::time(NULL) == sent)
        poll(NULL, 0, 10);   // the clock must move for the deadline to be able to move
    sendText(fds[1], "more bytes");
    client->readOnce();
    CHECK(client->isTimedOut(sent + 5));

    g_accessLog.str("");
    client->handleTimeout();
    CHECK(client->getState() == Client::CLOSING);
    CHECK(g_accessLog.str().empty());
    delete client;
    close(fds[1]);
}

// The client waits for "100 Continue" before it sends the body (curl does for 1 MB and more).
// It is not the answer yet: it is not logged, and the request goes on after it.
static void testExpectContinue()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    const std::string response = exchange(*client, fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\n"
                                          "Content-Length: 5\r\nExpect: 100-continue\r\n\r\n");
    CHECK(response == "HTTP/1.1 100 Continue\r\n\r\n");
    CHECK(g_accessLog.str().empty());
    CHECK(client->getState() == Client::READING);

    const std::string answer = exchange(*client, fds[1], "hello");
    CHECK(startsWith(answer, "HTTP/1.1 405 "));
    CHECK(client->getState() == Client::READING);
    CHECK(endsWith(exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"), MAIN_PAGE));
    delete client;
    close(fds[1]);

    // The letter case of the value does not matter, and chunked bodies wait the same way.
    CHECK(answerTo("POST / HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n"
                   "Expect: 100-Continue\r\n\r\n") == "HTTP/1.1 100 Continue\r\n\r\n");
}

// Nobody waits in these cases, so the final answer comes at once.
static void testExpectContinueNotNeeded()
{
    const std::string expect = "Expect: 100-continue\r\n\r\n";
    int               fds[2];

    // The body is refused: the client must not send it at all.
    CHECK(connectPair(fds));
    Client* refused = makeClient(fds[0], g_servers);
    CHECK(startsWith(exchange(*refused, fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 11\r\n"
                              + expect), "HTTP/1.1 413 "));
    CHECK(refused->getState() == Client::DRAINING);
    delete refused;
    close(fds[1]);

    // The body is already here, and the next request starts clean after the answer.
    CHECK(connectPair(fds));
    Client* complete = makeClient(fds[0], g_servers);
    CHECK(startsWith(exchange(*complete, fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 5\r\n"
                              + expect + "hello"), "HTTP/1.1 405 "));
    CHECK(endsWith(exchange(*complete, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"), MAIN_PAGE));
    delete complete;
    close(fds[1]);

    // There is no body.
    CHECK(startsWith(answerTo("GET / HTTP/1.1\r\nHost: localhost\r\n" + expect), "HTTP/1.1 200 "));

    // HTTP/1.0 ignores the header: no answer until the body has come.
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "POST / HTTP/1.0\r\nContent-Length: 5\r\n" + expect);
    client->readOnce();
    CHECK(client->getState() == Client::READING);
    delete client;
    close(fds[1]);
}

// A client that got "100 Continue" and then sends nothing is a half-received request.
static void testTimeoutAfterContinue()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    exchange(*client, fds[1], "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 5\r\n"
                              "Expect: 100-continue\r\n\r\n");
    client->handleTimeout();
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 408 "));
    CHECK(client->getState() == Client::CLOSING);
    delete client;
    close(fds[1]);
}

// recv() returns 0: the browser closed the connection.
static void testClientHangsUp()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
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
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    CHECK(client->getState() == Client::WRITING);
    close(fds[1]);
    client->writeOnce();
    CHECK(client->getState() == Client::CLOSING);
    delete client;
}

static void testTimeoutClock()
{
    int fds[2];
    CHECK(connectPair(fds));
    const std::time_t start = std::time(NULL);
    Client*           client = makeClient(fds[0], g_servers);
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
    Client* client = makeClient(fds[0], g_servers);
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
    Client* idle = makeClient(fds[0], g_servers);
    g_accessLog.str("");
    idle->handleTimeout();
    CHECK(idle->getState() == Client::CLOSING);
    CHECK(g_accessLog.str().empty());
    delete idle;
    close(fds[1]);

    CHECK(connectPair(fds));
    Client* notReading = makeClient(fds[0], g_servers);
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
    createTestFiles();
    const ServerConfig mainSite = makeServer("localhost", inRoot("main"));
    const ServerConfig secondSite = makeServer("example.com", inRoot("second"));
    g_servers.push_back(&mainSite);
    g_servers.push_back(&secondSite);

    std::streambuf* const terminal = std::cout.rdbuf(g_accessLog.rdbuf());
    testRequestInPieces();
    testHostChoosesTheServer();
    testHeadHasNoBody();
    testInvalidRequests();
    testOversizedRequestLine();
    testBodyOverTheLimit();
    testBodyInPieces();
    testWithoutServers();
    testKeepAlive();
    testKeepAliveInHttp10();
    testPipelining();
    testPipelinedAfterBody();
    testPipelinedPartialRequest();
    testIdleKeepAliveConnection();
    testPipelinedInvalidRequest();
    testNothingAnsweredAfterClose();
    testRouteEndsWithTheRequest();
    testDrainAfterRefusedRequest();
    testDrainTimeout();
    testExpectContinue();
    testExpectContinueNotNeeded();
    testTimeoutAfterContinue();
    testClientHangsUp();
    testClientGoneWhileWriting();
    testTimeoutClock();
    testTimeoutWithPartialRequest();
    testTimeoutWithoutRequest();
    std::cout.rdbuf(terminal);
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
