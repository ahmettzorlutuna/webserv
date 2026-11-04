#ifndef DELETEHANDLER_HPP
#define DELETEHANDLER_HPP

#include "handlers/IRequestHandler.hpp"

// Answers DELETE by removing the file the request path points to. Only files are removed:
// a directory is never deleted, not even an empty one. The answer is 204 (no body).
class DeleteHandler : public IRequestHandler
{
public:
    DeleteHandler();
    DeleteHandler(const DeleteHandler& other);
    DeleteHandler& operator=(const DeleteHandler& other);
    virtual ~DeleteHandler();

    virtual HttpResponse handle(const HttpRequest& request, const RouteResult& route) const;
};

#endif
