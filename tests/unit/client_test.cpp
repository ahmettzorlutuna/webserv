// Unit tests for Client: the bytes of a request go through RequestParser, Router and
// RequestDispatcher, and real python3 scripts answer the CGI requests. The other end of a
// socketpair() plays the browser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/client_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/client_test && ./obj/client_test
#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/Client.hpp"
#include "core/ICgiContext.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

// The two sites below are built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/client_test_tmp";
static const char* const MAIN_PAGE = "<h1>main</h1>\n";   // 14 bytes
static const char* const SECOND_PAGE = "<h1>second</h1>\n";
static const char* const CUSTOM_400_PAGE = "<h1>custom 400</h1>\n";
static const char* const CUSTOM_502_PAGE = "<h1>custom 502</h1>\n";
// Small on purpose: a test goes over it with a few bytes.
const size_t BODY_LIMIT = 10;
// The CGI location takes bigger bodies: one does not fit into a pipe at once.
const size_t CGI_BODY_LIMIT = 1024 * 1024;
const size_t BIG_BODY_SIZE = 200000;

struct Script
{
    const char* name;
    const char* code;
};

// The scripts of main/cgi-bin. No "import cgi": the module is gone since Python 3.13.
static const Script SCRIPTS[] = {
    {"hello.py",
     "import os, sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\n')\n"
     "sys.stdout.write('query=' + os.environ.get('QUERY_STRING', ''))\n"},
    // Reads the body until EOF and tells its size.
    {"count.py",
     "import sys\n"
     "data = sys.stdin.buffer.read()\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nread %d bytes' % len(data))\n"},
    // No header block: no valid CGI answer (502).
    {"bad.py",
     "import sys\n"
     "sys.stdout.write('no headers here')\n"},
    // Answers after two seconds.
    {"late.py",
     "import sys, time\n"
     "time.sleep(2)\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nlate')\n"},
    // Never answers in time.
    {"sleep.py",
     "import time\n"
     "time.sleep(60)\n"},
    // Tells which of the fds in the query string are open in the CGI ("5,6").
    {"fds.py",
     "import os, sys\n"
     "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\n')\n"
     "for fd in os.environ['QUERY_STRING'].split(','):\n"
     "    try:\n"
     "        os.fstat(int(fd))\n"
     "        sys.stdout.write(fd + ' open\\n')\n"
     "    except OSError:\n"
     "        sys.stdout.write(fd + ' closed\\n')\n"},
};
static const size_t SCRIPT_COUNT = sizeof(SCRIPTS) / sizeof(SCRIPTS[0]);

// Plays ServerManager for the CGIs: hands out the fds of the test as the fds of the server,
// and reaps a stopped CGI at once (it was killed, so waitpid() returns in a moment).
class TestCgiContext : public ICgiContext
{
public:
    std::vector<int> getServerFds() const
    {
        return serverFds;
    }

    void reapLater(pid_t pid)
    {
        if (pid <= 0)
            return;
        int status = 0;
        waitpid(pid, &status, 0);
        statuses.push_back(status);
    }

    std::vector<int> serverFds;
    std::vector<int> statuses;   // how each stopped CGI ended (waitpid())
};

// The access log of the Client goes here instead of the terminal, so the tests can read it.
static std::ostringstream g_accessLog;
// The same for the error log (std::cerr), but only around the calls that write it: CHECK
// reports its failures on std::cerr too.
static std::ostringstream g_errorLog;
static TestCgiContext     g_cgiContext;
// The servers of one listen address, like port 8080 in default.conf: the first is the default.
static std::vector<const ServerConfig*> g_servers;

static std::string inRoot(const std::string& name)
{
    return std::string(ROOT_DIR) + "/" + name;
}

static std::string inCgiBin(const std::string& name)
{
    return inRoot("main/cgi-bin/" + name);
}

static void createTestFiles()
{
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(inRoot("main").c_str(), 0755);
    mkdir(inRoot("main/cgi-bin").c_str(), 0755);
    mkdir(inRoot("second").c_str(), 0755);
    FileUtils::writeFile(inRoot("main/index.html"), MAIN_PAGE);
    FileUtils::writeFile(inRoot("main/400.html"), CUSTOM_400_PAGE);
    FileUtils::writeFile(inRoot("main/502.html"), CUSTOM_502_PAGE);
    FileUtils::writeFile(inRoot("second/index.html"), SECOND_PAGE);
    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        FileUtils::writeFile(inCgiBin(SCRIPTS[i].name), SCRIPTS[i].code);
}

static void removeTestFiles()
{
    for (size_t i = 0; i < SCRIPT_COUNT; ++i)
        std::remove(inCgiBin(SCRIPTS[i].name).c_str());
    rmdir(inRoot("main/cgi-bin").c_str());
    std::remove(inRoot("main/index.html").c_str());
    std::remove(inRoot("main/400.html").c_str());
    std::remove(inRoot("main/502.html").c_str());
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

// Like "location /cgi-bin" in default.conf: ".py" runs with python3, and the error_page of
// 502 is set, so the answer to a broken script shows which page it got.
static LocationConfig makeCgiLocation(const std::string& root)
{
    LocationConfig location;
    location.setPath("/cgi-bin");
    location.setRoot(root);
    std::vector<std::string> methods;
    methods.push_back("GET");
    methods.push_back("HEAD");
    methods.push_back("POST");
    location.setAllowedMethods(methods);
    location.setCgiInterpreter(".py", "/usr/bin/python3");
    location.setClientMaxBodySize(CGI_BODY_LIMIT);
    location.setErrorPage(502, "/502.html");
    return location;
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
    return new Client(fd, info, servers, g_cgiContext);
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

// --- CGI --------------------------------------------------------------------

static struct pollfd makePollFd(int fd, short events)
{
    struct pollfd entry;
    entry.fd = fd;
    entry.events = events;
    entry.revents = 0;
    return entry;
}

static bool isReadable(int fd)
{
    struct pollfd entry = makePollFd(fd, POLLIN);
    return poll(&entry, 1, 0) > 0;
}

// Sends a request in pieces the socket can take and lets the Client read each of them, like
// poll() would. For requests bigger than the buffer of the socketpair.
static void feedRequest(Client& client, int peer, const std::string& request)
{
    const size_t pieceSize = 32768;
    for (size_t sent = 0; sent < request.size(); sent += pieceSize)
    {
        sendText(peer, request.substr(sent, pieceSize));
        while (client.getState() == Client::READING && isReadable(client.getFd()))
            client.readOnce();
    }
}

// Plays ServerManager while the CGI of the client runs: one poll() for the pipes that are
// open, one event each, then finishCgi() once the output is complete. 5 seconds at most.
static void runCgi(Client& client)
{
    const std::time_t deadline = std::time(NULL) + 5;
    while (client.getState() == Client::CGI && std::time(NULL) <= deadline)
    {
        std::vector<struct pollfd> fds;
        if (client.getCgiStdinFd() != -1)
            fds.push_back(makePollFd(client.getCgiStdinFd(), POLLOUT));
        if (client.getCgiStdoutFd() != -1)
            fds.push_back(makePollFd(client.getCgiStdoutFd(), POLLIN));
        if (!fds.empty() && poll(&fds[0], fds.size(), 100) > 0)
        {
            for (size_t i = 0; i < fds.size(); ++i)
            {
                if (fds[i].revents != 0)
                    client.handleCgiEvent(fds[i].fd);
            }
        }
        if (client.isCgiDone())
            client.finishCgi();
    }
}

// A request for a CGI script, on a new connection: the Client is left in state CGI.
static Client* startCgiRequest(int fds[2], const std::string& request)
{
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    g_cgiContext.statuses.clear();
    g_accessLog.str("");
    sendText(fds[1], request);
    client->readOnce();
    CHECK(client->getState() == Client::CGI);
    return client;
}

// The script's output becomes the response, and the connection stays open for the next one.
static void testCgiAnswer()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/hello.py?name=42 HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(client->getCgiStdoutFd() != -1);
    CHECK(client->getCgiStdinFd() == -1);   // no body: the CGI reads EOF at once
    CHECK(g_accessLog.str().empty());       // logged once the answer is known

    runCgi(*client);
    CHECK(client->getState() == Client::WRITING);
    CHECK(client->getCgiStdoutFd() == -1);
    CHECK(g_cgiContext.statuses.size() == 1);   // the pid was handed over to be reaped
    CHECK(endsWith(g_accessLog.str(), "\"GET /cgi-bin/hello.py?name=42 HTTP/1.1\" 200 13\n"));

    client->writeOnce();
    CHECK(client->getState() == Client::READING);
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(response, "\r\nContent-Type: text/plain\r\n"));
    CHECK(contains(response, "\r\nContent-Length: 13\r\n"));
    CHECK(contains(response, "\r\nConnection: keep-alive\r\n"));
    CHECK(endsWith(response, "\r\n\r\nquery=name=42"));
    CHECK(endsWith(exchange(*client, fds[1], "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"), MAIN_PAGE));
    delete client;
    close(fds[1]);
}

// The body reaches the script through its stdin: a big one in many writes, a chunked one
// without its chunk lines.
static void testCgiBody()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    feedRequest(*client, fds[1], "POST /cgi-bin/count.py HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
                                     + StringUtils::toString(BIG_BODY_SIZE) + "\r\n\r\n"
                                     + std::string(BIG_BODY_SIZE, 'x'));
    CHECK(client->getState() == Client::CGI);
    CHECK(client->getCgiStdinFd() != -1);
    runCgi(*client);
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    CHECK(endsWith(receiveText(fds[1]), "read " + StringUtils::toString(BIG_BODY_SIZE) + " bytes"));

    sendText(fds[1], "POST /cgi-bin/count.py HTTP/1.1\r\nHost: localhost\r\n"
                     "Transfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n");
    client->readOnce();
    CHECK(client->getState() == Client::CGI);
    runCgi(*client);
    client->writeOnce();
    CHECK(endsWith(receiveText(fds[1]), "read 11 bytes"));
    delete client;
    close(fds[1]);
}

// HEAD runs the script too, but the answer has no body: only its Content-Length is left.
static void testCgiHead()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "HEAD /cgi-bin/hello.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    runCgi(*client);
    client->writeOnce();
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(response, "\r\nContent-Length: 6\r\n"));   // "query="
    CHECK(endsWith(response, "\r\n\r\n"));
    CHECK(endsWith(g_accessLog.str(), "\"HEAD /cgi-bin/hello.py HTTP/1.1\" 200 0\n"));
    delete client;
    close(fds[1]);
}

// An output that is no CGI answer is a 502, with the error_page of the location like every
// other error of it.
static void testCgiBadOutput()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/bad.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    runCgi(*client);
    CHECK(client->getState() == Client::WRITING);
    client->writeOnce();
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 502 Bad Gateway\r\n"));
    CHECK(endsWith(response, CUSTOM_502_PAGE));
    CHECK(client->getState() == Client::READING);   // like nginx: the connection stays
    delete client;
    close(fds[1]);
}

// A script that does not exist is handed to its program too, which may answer for any path.
// python3 only complains on its stderr (hidden here), so the answer is a 404: not the 502 of
// a script that exists and is broken.
static void testCgiMissingScript()
{
    const int terminal = dup(STDERR_FILENO);
    const int nowhere = open("/dev/null", O_WRONLY);
    CHECK(terminal != -1 && nowhere != -1);
    dup2(nowhere, STDERR_FILENO);
    close(nowhere);

    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/nowhere.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    runCgi(*client);
    dup2(terminal, STDERR_FILENO);
    close(terminal);
    CHECK(client->getState() == Client::WRITING);
    CHECK(g_cgiContext.statuses.size() == 1);   // python3 was run, and reaped
    client->writeOnce();
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 404 Not Found\r\n"));
    CHECK(!contains(response, CUSTOM_502_PAGE));
    CHECK(contains(g_accessLog.str(), "\"GET /cgi-bin/nowhere.py HTTP/1.1\" 404 "));
    CHECK(client->getState() == Client::READING);
    delete client;
    close(fds[1]);
}

// A script that does not finish in time is killed and the answer is 504. The 60 seconds of
// the client do not count meanwhile, only the 10 of the CGI.
static void testCgiTimeout()
{
    const std::time_t started = std::time(NULL);
    int               fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/sleep.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(!client->isTimedOut(started + 9));
    CHECK(client->isTimedOut(started + 11));

    g_errorLog.str("");
    std::streambuf* const terminal = std::cerr.rdbuf(g_errorLog.rdbuf());
    client->handleTimeout();
    std::cerr.rdbuf(terminal);
    CHECK(client->getState() == Client::WRITING);
    CHECK(client->getCgiStdoutFd() == -1);
    CHECK(g_cgiContext.statuses.size() == 1);
    CHECK(WIFSIGNALED(g_cgiContext.statuses[0]) && WTERMSIG(g_cgiContext.statuses[0]) == SIGKILL);
    CHECK(contains(g_errorLog.str(), "[error] CGI timed out, client: 127.0.0.1"));
    CHECK(!client->isTimedOut(std::time(NULL) + 30));   // the 504 gets a whole timeout to be sent

    client->writeOnce();
    const std::string response = receiveText(fds[1]);
    CHECK(startsWith(response, "HTTP/1.1 504 Gateway Timeout\r\n"));
    CHECK(contains(response, "\r\nConnection: keep-alive\r\n"));
    CHECK(client->getState() == Client::READING);
    delete client;
    close(fds[1]);
}

// The answer of a slow CGI gets a whole timeout to be sent, counted from when it is ready,
// not from the request.
static void testCgiAnswerGetsItsOwnTimeout()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/late.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    runCgi(*client);   // two seconds
    CHECK(client->getState() == Client::WRITING);
    CHECK(!client->isTimedOut(std::time(NULL) + 58));   // 60 after the request would be over
    delete client;
    close(fds[1]);
}

// When the client goes away (ServerManager marks it closing), deleting it stops its CGI.
static void testCgiStopsWithTheClient()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/sleep.py HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->markClosing();
    CHECK(g_cgiContext.statuses.empty());   // only when the client is deleted
    delete client;
    CHECK(g_cgiContext.statuses.size() == 1);
    CHECK(WIFSIGNALED(g_cgiContext.statuses[0]) && WTERMSIG(g_cgiContext.statuses[0]) == SIGKILL);
    CHECK(g_accessLog.str().empty());   // there is no answer to log
    close(fds[1]);
}

// No fd left for the pipes: the CGI cannot start, and the answer is 500 at once. (The soft
// limit only: valgrind accepts that too.)
static void testCgiCannotStart()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    g_cgiContext.statuses.clear();
    sendText(fds[1], "GET /cgi-bin/hello.py HTTP/1.1\r\nHost: localhost\r\n\r\n");

    struct rlimit limit;
    CHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0);
    const rlim_t saved = limit.rlim_cur;
    limit.rlim_cur = 3;   // only 0, 1 and 2: pipe() fails
    CHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0);
    g_errorLog.str("");
    std::streambuf* const terminal = std::cerr.rdbuf(g_errorLog.rdbuf());
    client->readOnce();
    std::cerr.rdbuf(terminal);
    limit.rlim_cur = saved;
    CHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0);

    CHECK(client->getState() == Client::WRITING);
    CHECK(client->getCgiStdoutFd() == -1);
    CHECK(g_cgiContext.statuses.empty());   // nothing was started, so nothing to reap
    CHECK(contains(g_errorLog.str(), "pipe() failed"));
    client->writeOnce();
    CHECK(startsWith(receiveText(fds[1]), "HTTP/1.1 500 Internal Server Error\r\n"));
    delete client;
    close(fds[1]);
}

// The child closes every fd the server has open (here: both ends of the socketpair stand for
// them), so a closed client connection never stays open in a CGI.
static void testCgiClosesServerFds()
{
    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    g_cgiContext.serverFds.push_back(fds[0]);
    g_cgiContext.serverFds.push_back(fds[1]);
    const std::string fdList = StringUtils::toString(fds[0]) + "," + StringUtils::toString(fds[1]);
    sendText(fds[1], "GET /cgi-bin/fds.py?" + fdList + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
    client->readOnce();
    g_cgiContext.serverFds.clear();
    runCgi(*client);
    client->writeOnce();
    const std::string response = receiveText(fds[1]);
    CHECK(endsWith(response, "\r\n\r\n" + StringUtils::toString(fds[0]) + " closed\n"
                                 + StringUtils::toString(fds[1]) + " closed\n"));
    delete client;
    close(fds[1]);
}

// A request that came together with the CGI request waits in the parser: it is answered as
// soon as the answer of the CGI is out.
static void testPipelinedAfterCgi()
{
    int     fds[2];
    Client* client = startCgiRequest(fds, "GET /cgi-bin/hello.py?first HTTP/1.1\r\nHost: localhost\r\n\r\n"
                                          "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
    runCgi(*client);
    client->writeOnce();
    CHECK(endsWith(receiveText(fds[1]), "query=first"));
    CHECK(client->getState() == Client::WRITING);   // the second one, without a recv()
    client->writeOnce();
    CHECK(endsWith(receiveText(fds[1]), MAIN_PAGE));
    delete client;
    close(fds[1]);
}

// HEAD never gets a body, not even with an answer the dispatcher did not make: a parser
// error or a timeout.
static void testHeadErrorsHaveNoBody()
{
    const std::string refused = answerTo("HEAD / HTTP/1.1\r\n\r\n");   // no Host
    CHECK(startsWith(refused, "HTTP/1.1 400 Bad Request\r\n"));
    CHECK(endsWith(refused, "\r\n\r\n"));
    CHECK(endsWith(g_accessLog.str(), "\"HEAD / HTTP/1.1\" 400 0\n"));

    int fds[2];
    CHECK(connectPair(fds));
    Client* client = makeClient(fds[0], g_servers);
    sendText(fds[1], "HEAD /slow HTTP/1.1\r\nHost: loc");
    client->readOnce();
    client->handleTimeout();
    client->writeOnce();
    const std::string timedOut = receiveText(fds[1]);
    CHECK(startsWith(timedOut, "HTTP/1.1 408 Request Timeout\r\n"));
    CHECK(endsWith(timedOut, "\r\n\r\n"));
    delete client;
    close(fds[1]);
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    createTestFiles();
    ServerConfig mainSite = makeServer("localhost", inRoot("main"));
    mainSite.addLocation(makeCgiLocation(inRoot("main")));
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
    testCgiAnswer();
    testCgiBody();
    testCgiHead();
    testCgiBadOutput();
    testCgiMissingScript();
    testCgiTimeout();
    testCgiAnswerGetsItsOwnTimeout();
    testCgiStopsWithTheClient();
    testCgiCannotStart();
    testCgiClosesServerFds();
    testPipelinedAfterCgi();
    testHeadErrorsHaveNoBody();
    std::cout.rdbuf(terminal);
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
