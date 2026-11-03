#ifndef LOGGER_HPP
#define LOGGER_HPP

#include <cstddef>
#include <ctime>
#include <string>

// nginx-style log lines: the access log goes to stdout, the error log to stderr.
// Times are in UTC.
namespace Logger
{
    // 127.0.0.1 - - [09/Oct/2026:14:02:11 +0000] "GET / HTTP/1.1" 200 612
    void access(const std::string& remoteAddress, const std::string& requestLine,
                int status, size_t bodyBytes);

    // 2026/10/09 14:02:11 [error] message
    void error(const std::string& message);

    // 2026/10/09 14:02:11 [notice] message
    void notice(const std::string& message);

    // The same lines for a given time, without printing them (used by the tests).
    // Bytes of the request line that could break the line or the terminal become \xHH.
    std::string formatAccess(std::time_t time, const std::string& remoteAddress,
                             const std::string& requestLine, int status, size_t bodyBytes);
    std::string formatError(std::time_t time, const std::string& level, const std::string& message);
}

#endif
