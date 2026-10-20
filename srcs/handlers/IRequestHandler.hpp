#ifndef IREQUESTHANDLER_HPP
#define IREQUESTHANDLER_HPP

#include "http/HttpRequest.hpp"
#include "http/HttpResponse.hpp"
#include "http/Router.hpp"

// Something that can answer a request: serve a file, store an upload, delete a file...
// The dispatcher picks one and calls it without knowing which kind it is, so a new kind
// of answer is a new class and the dispatcher stays as it is.
class IRequestHandler
{
public:
    virtual ~IRequestHandler() {}

    // Always returns a complete response, an error page included: a handler never fails
    // silently and never lets an exception go.
    virtual HttpResponse handle(const HttpRequest& request, const RouteResult& route) const = 0;
};

#endif
