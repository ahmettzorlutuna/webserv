#include "http/HttpResponse.hpp"

#include <cstddef>

#include "http/StatusCodes.hpp"
#include "utils/StringUtils.hpp"

HttpResponse::HttpResponse()
    : _status(200), _headers(), _body(), _keepAlive(false)
{
}

HttpResponse::HttpResponse(const HttpResponse& other)
    : _status(other._status),
      _headers(other._headers),
      _body(other._body),
      _keepAlive(other._keepAlive)
{
}

HttpResponse& HttpResponse::operator=(const HttpResponse& other)
{
    if (this != &other)
    {
        _status = other._status;
        _headers = other._headers;
        _body = other._body;
        _keepAlive = other._keepAlive;
    }
    return *this;
}

HttpResponse::~HttpResponse()
{
}

void HttpResponse::setStatus(int code)
{
    _status = code;
}

void HttpResponse::setHeader(const std::string& name, const std::string& value)
{
    const std::string key = StringUtils::toLower(name);
    for (size_t i = 0; i < _headers.size(); ++i)
    {
        if (StringUtils::toLower(_headers[i].first) == key)
        {
            _headers[i].second = value;
            return;
        }
    }
    addHeader(name, value);
}

void HttpResponse::addHeader(const std::string& name, const std::string& value)
{
    _headers.push_back(std::make_pair(name, value));
}

void HttpResponse::setBody(const std::string& body, const std::string& contentType)
{
    _body = body;
    setHeader("Content-Type", contentType);
}

void HttpResponse::setKeepAlive(bool keepAlive)
{
    _keepAlive = keepAlive;
}

int HttpResponse::getStatus() const
{
    return _status;
}

const std::string& HttpResponse::getBody() const
{
    return _body;
}

bool HttpResponse::isKeepAlive() const
{
    return _keepAlive;
}

std::string HttpResponse::serialize() const
{
    // TODO(phase 2, http): add the Date, Server and Connection headers.
    std::string result = "HTTP/1.1 " + StringUtils::toString(_status) + " "
                       + StatusCodes::reasonPhrase(_status) + "\r\n";
    for (size_t i = 0; i < _headers.size(); ++i)
        result += _headers[i].first + ": " + _headers[i].second + "\r\n";
    result += "Content-Length: " + StringUtils::toString(_body.size()) + "\r\n";
    result += "\r\n";
    result += _body;
    return result;
}
