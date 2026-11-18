#include "http/HttpRequest.hpp"

#include <vector>

#include "utils/StringUtils.hpp"

HttpRequest::HttpRequest()
    : _method(), _uri(), _path(), _query(), _version(), _headers(), _body()
{
}

HttpRequest::HttpRequest(const HttpRequest& other)
    : _method(other._method),
      _uri(other._uri),
      _path(other._path),
      _query(other._query),
      _version(other._version),
      _headers(other._headers),
      _body(other._body)
{
}

HttpRequest& HttpRequest::operator=(const HttpRequest& other)
{
    if (this != &other)
    {
        _method = other._method;
        _uri = other._uri;
        _path = other._path;
        _query = other._query;
        _version = other._version;
        _headers = other._headers;
        _body = other._body;
    }
    return *this;
}

HttpRequest::~HttpRequest()
{
}

// --- Setters (RequestParser) ------------------------------------------------

void HttpRequest::setMethod(const std::string& method)
{
    _method = method;
}

void HttpRequest::setUri(const std::string& uri)
{
    _uri = uri;
}

void HttpRequest::setPath(const std::string& path)
{
    _path = path;
}

void HttpRequest::setQuery(const std::string& query)
{
    _query = query;
}

void HttpRequest::setVersion(const std::string& version)
{
    _version = version;
}

void HttpRequest::setHeader(const std::string& name, const std::string& value)
{
    _headers[StringUtils::toLower(name)] = value;
}

void HttpRequest::setBody(const std::string& body)
{
    _body = body;
}

void HttpRequest::appendBody(const char* data, size_t length)
{
    _body.append(data, length);
}

void HttpRequest::swapBody(std::string& other)
{
    _body.swap(other);
}

// --- Getters ----------------------------------------------------------------

const std::string& HttpRequest::getMethod() const
{
    return _method;
}

const std::string& HttpRequest::getUri() const
{
    return _uri;
}

const std::string& HttpRequest::getPath() const
{
    return _path;
}

const std::string& HttpRequest::getQuery() const
{
    return _query;
}

const std::string& HttpRequest::getVersion() const
{
    return _version;
}

bool HttpRequest::hasHeader(const std::string& name) const
{
    return _headers.find(StringUtils::toLower(name)) != _headers.end();
}

std::string HttpRequest::getHeader(const std::string& name) const
{
    std::map<std::string, std::string>::const_iterator it = _headers.find(StringUtils::toLower(name));
    if (it == _headers.end())
        return "";
    return it->second;
}

const std::map<std::string, std::string>& HttpRequest::getHeaders() const
{
    return _headers;
}

const std::string& HttpRequest::getBody() const
{
    return _body;
}

// The Connection header is a list ("close, TE"): true when `option` is one of its words,
// whatever their letter case.
static bool hasConnectionOption(const std::string& header, const std::string& option)
{
    const std::vector<std::string> words = StringUtils::split(header, ',');

    for (size_t i = 0; i < words.size(); ++i)
    {
        if (StringUtils::toLower(StringUtils::trim(words[i])) == option)
            return true;
    }
    return false;
}

bool HttpRequest::isKeepAlive() const
{
    const std::string connection = getHeader("Connection");

    // "close" always wins. Without it HTTP/1.1 keeps the connection open, and HTTP/1.0
    // closes it unless the client asks for "keep-alive".
    if (hasConnectionOption(connection, "close"))
        return false;
    if (_version == "HTTP/1.0")
        return hasConnectionOption(connection, "keep-alive");
    return true;
}
