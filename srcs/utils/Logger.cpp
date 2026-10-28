#include "utils/Logger.hpp"

#include <iostream>

#include "utils/StringUtils.hpp"

namespace
{
    std::string formatTime(std::time_t time, const char* format)
    {
        char             buffer[64];
        const struct tm* parts = std::gmtime(&time);

        if (parts == NULL || std::strftime(buffer, sizeof(buffer), format, parts) == 0)
            return "-";
        return buffer;
    }

    // The request line comes from the client: control bytes, '"' and '\' are written as
    // \xHH (like nginx), so a request can never fake a log line or color the terminal.
    std::string escapeForLog(const std::string& text)
    {
        const char* const hexDigits = "0123456789ABCDEF";
        std::string       result;

        for (size_t i = 0; i < text.size(); ++i)
        {
            const unsigned char byte = static_cast<unsigned char>(text[i]);
            if (byte < 0x20 || byte >= 0x7f || byte == '"' || byte == '\\')
            {
                result += "\\x";
                result += hexDigits[byte >> 4];
                result += hexDigits[byte & 0x0f];
            }
            else
                result += text[i];
        }
        return result;
    }
}

namespace Logger
{
    std::string formatAccess(std::time_t time, const std::string& remoteAddress,
                             const std::string& requestLine, int status, size_t bodyBytes)
    {
        return remoteAddress + " - - [" + formatTime(time, "%d/%b/%Y:%H:%M:%S +0000") + "] \""
             + escapeForLog(requestLine) + "\" " + StringUtils::toString(status) + " "
             + StringUtils::toString(bodyBytes);
    }

    std::string formatError(std::time_t time, const std::string& level, const std::string& message)
    {
        return formatTime(time, "%Y/%m/%d %H:%M:%S") + " [" + level + "] " + message;
    }

    void access(const std::string& remoteAddress, const std::string& requestLine,
                int status, size_t bodyBytes)
    {
        std::cout << formatAccess(std::time(NULL), remoteAddress, requestLine, status, bodyBytes)
                  << std::endl;
    }

    void error(const std::string& message)
    {
        std::cerr << formatError(std::time(NULL), "error", message) << std::endl;
    }

    void notice(const std::string& message)
    {
        std::cerr << formatError(std::time(NULL), "notice", message) << std::endl;
    }
}
