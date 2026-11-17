// Unit tests for ServerManager: a real server runs in a child process and the test talks to it
// over TCP on 127.0.0.1:48081. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/server_manager_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/server_manager_test && ./obj/server_manager_test
// Not for valgrind: it brings its own operator new and refuses setrlimit(). Run valgrind on
// the server itself.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "core/ServerManager.hpp"
#include "core/Signals.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

const int TEST_PORT = 48081;
// The site is built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/server_manager_test_tmp";
static const char* const PAGE_PATH = "obj/server_manager_test_tmp/index.html";
static const char* const OK_LINE = "HTTP/1.1 200 OK";
static const char* const CLOSED = "closed";
const rlim_t NO_FD_LIMIT = 0;
// 0, 1, 2 and the listening socket leave room for 12 clients.
const rlim_t SMALL_FD_LIMIT = 16;
const size_t MORE_CLIENTS_THAN_FDS = 40;

// SIGUSR1 and SIGUSR2 switch this in the server: while it is set, memory is "out".
static volatile std::sig_atomic_t g_outOfMemory = 0;

// Every new of this program goes through here, std::string and the containers included.
void* operator new(std::size_t size) throw(std::bad_alloc)
{
    void* const memory = g_outOfMemory ? NULL : std::malloc(size);
    if (memory == NULL)
        throw std::bad_alloc();
    return memory;
}

void operator delete(void* memory) throw()
{
    std::free(memory);
}

static void setOutOfMemory(int signalNumber)
{
    g_outOfMemory = (signalNumber == SIGUSR1) ? 1 : 0;
}

static std::vector<ServerConfig> makeServers()
{
    LocationConfig location;
    location.setRoot(ROOT_DIR);
    ServerConfig server;
    server.addListen(ListenAddress("127.0.0.1", TEST_PORT));
    server.addLocation(location);
    return std::vector<ServerConfig>(1, server);
}

// The body of the child process: never returns. Its log lines go to /dev/null.
static void runServer(rlim_t fdLimit)
{
    std::signal(SIGUSR1, setOutOfMemory);
    std::signal(SIGUSR2, setOutOfMemory);
    setupSignals();
    if (std::freopen("/dev/null", "w", stdout) == NULL || std::freopen("/dev/null", "w", stderr) == NULL)
        std::exit(3);
    if (fdLimit != NO_FD_LIMIT)
    {
        struct rlimit limit;
        limit.rlim_cur = fdLimit;
        limit.rlim_max = fdLimit;
        if (setrlimit(RLIMIT_NOFILE, &limit) == -1)
            std::exit(3);
    }
    try
    {
        ServerManager manager(makeServers());
        manager.run();
    }
    catch (const std::exception&)
    {
        std::exit(2);   // what the server does when an exception gets out of the loop
    }
    std::exit(0);
}

static pid_t startServer(rlim_t fdLimit)
{
    const pid_t pid = fork();
    if (pid == 0)
        runServer(fdLimit);
    return pid;
}

// -1 while nobody listens: the child needs a moment to open its socket.
static int connectToServer()
{
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 300; ++i)
    {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0)
            return fd;
        close(fd);
        poll(NULL, 0, 10);
    }
    return -1;
}

// Sends one request and returns the first line of the answer: CLOSED if the server closes the
// connection instead, "" if nothing comes for 3 seconds.
static std::string askForPage(int fd)
{
    const std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
    struct pollfd     entry;
    char              buffer[4096];

    entry.fd = fd;
    entry.events = POLLIN;
    entry.revents = 0;
    if (send(fd, request.data(), request.size(), 0) == -1)
        return CLOSED;
    if (poll(&entry, 1, 3000) <= 0)
        return "";
    const ssize_t received = recv(fd, buffer, sizeof(buffer), 0);
    if (received <= 0)
        return CLOSED;
    const std::string answer(buffer, static_cast<size_t>(received));
    return answer.substr(0, answer.find("\r\n"));
}

// On a new connection, which is closed right after.
static std::string askForPageOnce()
{
    const int         fd = connectToServer();
    const std::string line = askForPage(fd);
    close(fd);
    return line;
}

// The server must still be there and stop cleanly. One that does not stop in 5 seconds is
// killed, so a hanging server fails the test instead of blocking it.
static bool stopServer(pid_t pid)
{
    int status = -1;
    kill(pid, SIGTERM);
    for (int i = 0; i < 500; ++i)
    {
        if (waitpid(pid, &status, WNOHANG) == pid)
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        poll(NULL, 0, 10);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return false;
}

// With no memory left, connections fail but the server does not: not even the log line about
// the failure may take it down. It works again as soon as there is memory.
static void testOutOfMemory()
{
    const pid_t pid = startServer(NO_FD_LIMIT);
    const int   connected = connectToServer();
    CHECK(askForPage(connected) == OK_LINE);

    kill(pid, SIGUSR1);
    poll(NULL, 0, 50);                       // the signal reaches the server
    CHECK(askForPage(connected) == CLOSED);  // no memory to store its request
    close(connected);
    CHECK(askForPageOnce() == CLOSED);       // no memory for a new Client

    kill(pid, SIGUSR2);
    poll(NULL, 0, 50);
    CHECK(askForPageOnce() == OK_LINE);
    CHECK(stopServer(pid));
}

// The CPU time the process used so far, in clock ticks (100 per second). In /proc/<pid>/stat
// they are the 14th and 15th fields, and the name in field 2 may hold spaces.
static long cpuTicks(pid_t pid)
{
    std::ifstream file(("/proc/" + StringUtils::toString(pid) + "/stat").c_str());
    std::string   line;
    std::string   skipped;
    long          userTicks = 0;
    long          systemTicks = 0;

    std::getline(file, line);
    std::istringstream fields(line.substr(line.rfind(')') + 1));
    for (int field = 3; field <= 13; ++field)
        fields >> skipped;
    fields >> userTicks >> systemTicks;
    return userTicks + systemTicks;
}

// At the fd limit accept() fails, and the waiting connections keep the listening socket
// readable. That must not become a busy loop, and they get in as soon as fds are free.
static void testFdLimit()
{
    const pid_t      pid = startServer(SMALL_FD_LIMIT);
    std::vector<int> clients;

    for (size_t i = 0; i < MORE_CLIENTS_THAN_FDS && (i == 0 || clients.back() != -1); ++i)
        clients.push_back(connectToServer());
    CHECK(clients.back() != -1);
    poll(NULL, 0, 200);                      // the server reaches its limit
    const long ticksBefore = cpuTicks(pid);
    poll(NULL, 0, 1000);
    CHECK(cpuTicks(pid) - ticksBefore < 20);   // a busy loop would use about 100

    for (size_t i = 0; i < clients.size(); ++i)
        close(clients[i]);
    CHECK(askForPageOnce() == OK_LINE);
    CHECK(stopServer(pid));
}

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    FileUtils::writeFile(PAGE_PATH, "<h1>page</h1>\n");

    testOutOfMemory();
    testFdLimit();

    std::remove(PAGE_PATH);
    rmdir(ROOT_DIR);
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
