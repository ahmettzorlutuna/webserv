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
};

#endif
