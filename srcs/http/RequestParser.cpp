#include "http/RequestParser.hpp"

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
