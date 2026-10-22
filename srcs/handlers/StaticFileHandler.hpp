#ifndef STATICFILEHANDLER_HPP
#define STATICFILEHANDLER_HPP

#include "handlers/IRequestHandler.hpp"

// Answers GET and HEAD from the file system: the file itself, the index file of a
// directory, or a directory listing.
class StaticFileHandler : public IRequestHandler
{
public:
    StaticFileHandler();
    StaticFileHandler(const StaticFileHandler& other);
    StaticFileHandler& operator=(const StaticFileHandler& other);
    virtual ~StaticFileHandler();

    virtual HttpResponse handle(const HttpRequest& request, const RouteResult& route) const;

private:
    // The file itself: 200 with its content and a Content-Type chosen from the extension.
    // 403 when it is not an ordinary file or cannot be read, 500 when reading it fails.
    HttpResponse serveFile(const std::string& path, const LocationConfig* location) const;

    // A directory: 301 to the address with a final slash, else its index file, else a
    // directory listing when the location has autoindex on, else 403.
    HttpResponse serveDirectory(const HttpRequest& request, const RouteResult& route) const;

    // The directory listing page: 200 with a link for every entry, 403 when the directory
    // cannot be read. Names that start with a dot are left out.
    HttpResponse serveListing(const HttpRequest& request, const RouteResult& route) const;
};

#endif
