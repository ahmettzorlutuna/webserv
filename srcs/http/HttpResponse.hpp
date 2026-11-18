#ifndef HTTPRESPONSE_HPP
#define HTTPRESPONSE_HPP

#include <ctime>
#include <string>
#include <utility>
#include <vector>

// Value of the Server header, and of the footer of the default error pages.
const char* const SERVER_SOFTWARE = "webserv/1.0";

// One HTTP response; serialize() turns it into the bytes sent to the client.
class HttpResponse
{
public:
    HttpResponse();
    HttpResponse(const HttpResponse& other);
    HttpResponse& operator=(const HttpResponse& other);
    ~HttpResponse();

    void setStatus(int code);
    // Replaces the header with the same name (names are case-insensitive).
    void setHeader(const std::string& name, const std::string& value);
    // Adds one more header line even if the name exists (e.g. several Set-Cookie).
    void addHeader(const std::string& name, const std::string& value);
    // Sets the body and its Content-Type header.
    void setBody(const std::string& body, const std::string& contentType);
    // The same without copying a byte, for a body that may be big (a file, the output of a
    // CGI): the two strings are exchanged, so `body` is left with what the response held.
    void takeBody(std::string& body, const std::string& contentType);
    // Exchanges everything with `other`; no body is copied.
    void swap(HttpResponse& other);
    void setKeepAlive(bool keepAlive);
    // The answer to a HEAD request: serialize() writes the headers, Content-Length included
    // (the size the body would have), but not the body itself.
    void setHeadOnly(bool headOnly);

    int                getStatus() const;
    const std::string& getBody() const;
    bool               isKeepAlive() const;
    bool               isHeadOnly() const;

    // Status line + headers + empty line + body (no body for a head-only response). The
    // headers that depend on the response itself are always written by us: Content-Length
    // and Connection (a copy set by a handler is dropped). Date and Server are added unless
    // a handler already set them.
    std::string serialize() const;

    // An HTTP date: formatDate(0) -> "Thu, 01 Jan 1970 00:00:00 GMT" (always UTC).
    static std::string formatDate(std::time_t time);

private:
    typedef std::vector<std::pair<std::string, std::string> > HeaderList;

    bool hasHeader(const std::string& name) const;   // names are case-insensitive
    bool hasNoBody() const;                          // the status forbids a body (204)

    int         _status;
    HeaderList  _headers;
    std::string _body;
    bool        _keepAlive;
    bool        _headOnly;
};

#endif
