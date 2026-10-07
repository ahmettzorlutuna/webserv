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
