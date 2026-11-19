#include "http/HttpResponse.hpp"

#include <algorithm>
#include <cstddef>

#include "http/StatusCodes.hpp"
#include "utils/StringUtils.hpp"

HttpResponse::HttpResponse()
    : _status(200), _headers(), _body(), _keepAlive(false), _headOnly(false)
{
}

HttpResponse::HttpResponse(const HttpResponse& other)
    : _status(other._status),
      _headers(other._headers),
      _body(other._body),
      _keepAlive(other._keepAlive),
      _headOnly(other._headOnly)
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
        _headOnly = other._headOnly;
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

void HttpResponse::takeBody(std::string& body, const std::string& contentType)
{
    _body.swap(body);
    setHeader("Content-Type", contentType);
}

void HttpResponse::swap(HttpResponse& other)
{
    std::swap(_status, other._status);
    _headers.swap(other._headers);
    _body.swap(other._body);
    std::swap(_keepAlive, other._keepAlive);
    std::swap(_headOnly, other._headOnly);
}

void HttpResponse::setKeepAlive(bool keepAlive)
{
    _keepAlive = keepAlive;
}

void HttpResponse::setHeadOnly(bool headOnly)
{
    _headOnly = headOnly;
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

bool HttpResponse::isHeadOnly() const
{
    return _headOnly;
}

bool HttpResponse::hasHeader(const std::string& name) const
{
    const std::string key = StringUtils::toLower(name);

    for (size_t i = 0; i < _headers.size(); ++i)
    {
        if (StringUtils::toLower(_headers[i].first) == key)
            return true;
    }
    return false;
}

std::string HttpResponse::formatDate(std::time_t time)
{
    char buffer[64];
    const struct tm* parts = std::gmtime(&time);

    // gmtime() or strftime() failing is not expected; a valid date is still better than none.
    if (parts == NULL
        || std::strftime(buffer, sizeof(buffer), "%a, %d %b %Y %H:%M:%S GMT", parts) == 0)
        return "Thu, 01 Jan 1970 00:00:00 GMT";
    return buffer;
}

bool HttpResponse::hasNoBody() const
{
    return _status == 204;
}

std::string HttpResponse::serialize() const
{
    std::string result = "HTTP/1.1 " + StringUtils::toString(_status) + " "
                       + StatusCodes::reasonPhrase(_status) + "\r\n";

    for (size_t i = 0; i < _headers.size(); ++i)
    {
        // These two depend on the response itself: a copy from a handler could contradict them.
        const std::string name = StringUtils::toLower(_headers[i].first);
        if (name == "content-length" || name == "connection")
            continue;
        result += _headers[i].first + ": " + _headers[i].second + "\r\n";
    }
    // A 204 has no body and, by RFC 9110, no Content-Length either.
    if (!hasNoBody())
        result += "Content-Length: " + StringUtils::toString(_body.size()) + "\r\n";
    if (!hasHeader("Date"))
        result += "Date: " + formatDate(std::time(NULL)) + "\r\n";
    if (!hasHeader("Server"))
        result += std::string("Server: ") + SERVER_SOFTWARE + "\r\n";
    result += _keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    result += "\r\n";
    // An answer to HEAD has no body, even though Content-Length above counted it.
    if (!_headOnly && !hasNoBody())
        result += _body;
    return result;
}
