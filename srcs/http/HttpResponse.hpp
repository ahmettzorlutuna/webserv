#ifndef HTTPRESPONSE_HPP
#define HTTPRESPONSE_HPP

#include <string>
#include <utility>
#include <vector>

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
    void setKeepAlive(bool keepAlive);

    int                getStatus() const;
    const std::string& getBody() const;
    bool               isKeepAlive() const;

    // Status line + headers + empty line + body. Content-Length is always added.
    std::string serialize() const;

private:
    typedef std::vector<std::pair<std::string, std::string> > HeaderList;

    int         _status;
    HeaderList  _headers;
    std::string _body;
    bool        _keepAlive;
};

#endif
