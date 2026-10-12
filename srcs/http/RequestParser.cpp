#include "http/RequestParser.hpp"

#include <vector>

#include "utils/StringUtils.hpp"

const int STATUS_BAD_REQUEST = 400;
const int STATUS_NOT_IMPLEMENTED = 501;
const int STATUS_VERSION_NOT_SUPPORTED = 505;

namespace
{
    // The shape "HTTP/<digit>.<digit>"; says nothing about which versions we support.
    bool hasHttpVersionFormat(const std::string& version)
    {
        return version.size() == 8
            && version.compare(0, 5, "HTTP/") == 0
            && version[5] >= '0' && version[5] <= '9'
            && version[6] == '.'
            && version[7] >= '0' && version[7] <= '9';
    }

    // Value 0-15 of a hex digit in either case, or -1 for any other character.
    int hexValue(char c)
    {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }
}

RequestParser::RequestParser()
    : _buffer(), _request(), _bodyLimit(0), _errorStatus(0)
{
}

RequestParser::~RequestParser()
{
}

void RequestParser::append(const char* data, size_t length)
{
    _buffer.append(data, length);
}

bool RequestParser::extractLine(std::string& line)
{
    const std::string::size_type newlinePos = _buffer.find('\n');
    if (newlinePos == std::string::npos)
        return false;

    // A lone "\n" is accepted too (like nginx), so "\r" is optional.
    std::string::size_type lineLength = newlinePos;
    if (lineLength > 0 && _buffer[lineLength - 1] == '\r')
        --lineLength;

    line = _buffer.substr(0, lineLength);
    _buffer.erase(0, newlinePos + 1);
    return true;
}

bool RequestParser::splitRequestLine(const std::string& line, std::string& method,
                                     std::string& target, std::string& version)
{
    const std::string::size_type firstSpace = line.find(' ');
    if (firstSpace == std::string::npos)
        return false;
    const std::string::size_type secondSpace = line.find(' ', firstSpace + 1);
    if (secondSpace == std::string::npos)
        return false;

    method = line.substr(0, firstSpace);
    target = line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    version = line.substr(secondSpace + 1);

    // An empty part means two spaces in a row; a space inside the version means a 4th part.
    return !method.empty() && !target.empty() && !version.empty()
        && version.find(' ') == std::string::npos;
}

int RequestParser::validateRequestLine(const std::string& method, const std::string& target,
                                       const std::string& version)
{
    // Method names are case-sensitive: "get" is malformed, "PATCH" is only unknown to us.
    for (size_t i = 0; i < method.size(); ++i)
    {
        if (method[i] < 'A' || method[i] > 'Z')
            return STATUS_BAD_REQUEST;
    }
    if (method != "GET" && method != "HEAD" && method != "POST" && method != "DELETE")
        return STATUS_NOT_IMPLEMENTED;

    if (target.empty() || target[0] != '/')
        return STATUS_BAD_REQUEST;

    if (!hasHttpVersionFormat(version))
        return STATUS_BAD_REQUEST;
    if (version != "HTTP/1.0" && version != "HTTP/1.1")
        return STATUS_VERSION_NOT_SUPPORTED;
    return 0;
}

void RequestParser::splitTarget(const std::string& target, std::string& path,
                                std::string& query)
{
    const std::string::size_type questionPos = target.find('?');
    if (questionPos == std::string::npos)
    {
        path = target;
        query.clear();
        return;
    }
    path = target.substr(0, questionPos);
    query = target.substr(questionPos + 1);
}

bool RequestParser::percentDecode(const std::string& encoded, std::string& decoded)
{
    decoded.clear();
    for (size_t i = 0; i < encoded.size(); ++i)
    {
        if (encoded[i] != '%')
        {
            decoded += encoded[i];
            continue;
        }
        // "%" must be followed by two more characters, both hex digits.
        if (i + 2 >= encoded.size())
            return false;
        const int high = hexValue(encoded[i + 1]);
        const int low = hexValue(encoded[i + 2]);
        if (high < 0 || low < 0 || (high == 0 && low == 0))
            return false;
        decoded += static_cast<char>(high * 16 + low);
        i += 2;
    }
    return true;
}

bool RequestParser::normalizePath(const std::string& path, std::string& result)
{
    const std::vector<std::string> parts = StringUtils::split(path, '/');
    std::vector<std::string> stack;

    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (parts[i] == ".")
            continue;
        if (parts[i] != "..")
        {
            stack.push_back(parts[i]);
            continue;
        }
        if (stack.empty())
            return false;
        stack.pop_back();
    }
    result.clear();
    for (size_t i = 0; i < stack.size(); ++i)
        result += "/" + stack[i];
    // The root, and a directory request ("/a/"), end with a slash.
    if (result.empty() || path[path.size() - 1] == '/')
        result += "/";
    return true;
}

RequestParser::Status RequestParser::parse()
{
    // TODO(phase 2, http): state machine over _buffer:
    //   request line -> headers (return HEADERS_DONE once) -> body -> DONE.
    //   Body: Content-Length or chunked (un-chunk it), at most _bodyLimit bytes (413).
    //   Limits: request line 8 KB (414), header block 32 KB (431).
    return NEED_MORE;
}

void RequestParser::setBodyLimit(size_t maxBytes)
{
    _bodyLimit = maxBytes;
}

int RequestParser::getErrorStatus() const
{
    return _errorStatus;
}

const HttpRequest& RequestParser::getRequest() const
{
    return _request;
}

void RequestParser::reset()
{
    // _buffer is kept: it may already hold the start of the next (pipelined) request.
    _request = HttpRequest();
    _bodyLimit = 0;
    _errorStatus = 0;
}
