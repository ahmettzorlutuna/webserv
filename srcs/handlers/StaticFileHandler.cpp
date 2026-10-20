#include "handlers/StaticFileHandler.hpp"

#include "http/ErrorPages.hpp"
#include "utils/FileUtils.hpp"

StaticFileHandler::StaticFileHandler()
{
}

StaticFileHandler::StaticFileHandler(const StaticFileHandler& other)
    : IRequestHandler(other)
{
}

StaticFileHandler& StaticFileHandler::operator=(const StaticFileHandler& other)
{
    (void)other;
    return *this;
}

StaticFileHandler::~StaticFileHandler()
{
}

HttpResponse StaticFileHandler::handle(const HttpRequest& request, const RouteResult& route) const
{
    (void)request;
    if (!FileUtils::exists(route.fsPath))
        return ErrorPages::build(404, route.location);
    // TODO(phase 2, http): directories, index files, autoindex and serving the file itself.
    return ErrorPages::build(501, route.location);
}
