// Unit tests for the log line formats of Logger. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/logger_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/logger_test && ./obj/logger_test
#include <ctime>
#include <string>

#include "check.hpp"
#include "utils/Logger.hpp"

// 2026-10-09 14:02:11 UTC
const std::time_t SAMPLE_TIME = 1791554531;

static void testAccessLine()
{
    CHECK(Logger::formatAccess(SAMPLE_TIME, "127.0.0.1", "GET / HTTP/1.1", 200, 612)
          == "127.0.0.1 - - [09/Oct/2026:14:02:11 +0000] \"GET / HTTP/1.1\" 200 612");
    CHECK(Logger::formatAccess(0, "10.0.0.7", "-", 408, 0)
          == "10.0.0.7 - - [01/Jan/1970:00:00:00 +0000] \"-\" 408 0");
}

// A request line cannot end the log line, fake a quote or send terminal escape codes.
static void testAccessLineEscapesClientBytes()
{
    const std::string requestLine = std::string("GET /\x1b[31m\"x\\ \t") + '\x7f' + "\xc3\xa7";
    CHECK(Logger::formatAccess(0, "1.2.3.4", requestLine, 400, 5)
          == "1.2.3.4 - - [01/Jan/1970:00:00:00 +0000] \"GET /\\x1B[31m\\x22x\\x5C \\x09\\x7F\\xC3\\xA7\" 400 5");
    CHECK(Logger::formatAccess(0, "1.2.3.4", std::string("a\nb\rc", 5), 400, 0)
          == "1.2.3.4 - - [01/Jan/1970:00:00:00 +0000] \"a\\x0Ab\\x0Dc\" 400 0");
}

static void testErrorLine()
{
    CHECK(Logger::formatError(SAMPLE_TIME, "error", "accept() failed")
          == "2026/10/09 14:02:11 [error] accept() failed");
    CHECK(Logger::formatError(0, "notice", "listening on 0.0.0.0:8080")
          == "1970/01/01 00:00:00 [notice] listening on 0.0.0.0:8080");
}

int main()
{
    testAccessLine();
    testAccessLineEscapesClientBytes();
    testErrorLine();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
