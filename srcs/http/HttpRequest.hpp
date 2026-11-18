#ifndef HTTPREQUEST_HPP
#define HTTPREQUEST_HPP

#include <cstddef>
#include <map>
#include <string>

// One parsed HTTP request. RequestParser fills it with the setters;
// the rest of the server only reads it.
class HttpRequest
{
public:
    HttpRequest();
    HttpRequest(const HttpRequest& other);
    HttpRequest& operator=(const HttpRequest& other);
    ~HttpRequest();

    // --- Filled by RequestParser ---
    void setMethod(const std::string& method);
    void setUri(const std::string& uri);
    void setPath(const std::string& path);
    void setQuery(const std::string& query);
    void setVersion(const std::string& version);
    void setHeader(const std::string& name, const std::string& value);
    void setBody(const std::string& body);
    void appendBody(const char* data, size_t length);
    // Exchanges the body with `other` without copying a byte: how a big body moves on.
    void swapBody(std::string& other);

    // --- Read by the rest of the server ---
    const std::string& getMethod() const;   // "GET"
    const std::string& getUri() const;      // raw request target: "/a%20b?x=1"
    const std::string& getPath() const;     // decoded and normalized, no query: "/a b"
    const std::string& getQuery() const;    // "x=1"
    const std::string& getVersion() const;  // "HTTP/1.1"
    bool               hasHeader(const std::string& name) const;  // names are case-insensitive
    std::string        getHeader(const std::string& name) const;  // "" if missing
    const std::map<std::string, std::string>& getHeaders() const; // keys are lowercase
    const std::string& getBody() const;     // already un-chunked
    bool               isKeepAlive() const;

private:
    std::string                        _method;
    std::string                        _uri;
    std::string                        _path;
    std::string                        _query;
    std::string                        _version;
    std::map<std::string, std::string> _headers;
    std::string                        _body;
};

#endif
