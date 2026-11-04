#include "handlers/DeleteHandler.hpp"

#include <cstdio>
#include <string>

#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "utils/FileUtils.hpp"

DeleteHandler::DeleteHandler()
{
}

DeleteHandler::DeleteHandler(const DeleteHandler& other)
    : IRequestHandler(other)
{
}

DeleteHandler& DeleteHandler::operator=(const DeleteHandler& other)
{
    (void)other;
    return *this;
}

DeleteHandler::~DeleteHandler()
{
}

HttpResponse DeleteHandler::handle(const HttpRequest&, const RouteResult& route) const
{
    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (route.location == NULL)
        return ErrorPages::build(500, NULL);
    if (!FileUtils::exists(route.fsPath))
        return ErrorPages::build(404, route.location);

    // std::remove deletes an empty directory too, so this check has to come first.
    if (FileUtils::isDirectory(route.fsPath))
        return ErrorPages::build(403, route.location);

    // Removing a file changes its directory, so the directory is what must be writable.
    if (!FileUtils::isWritable(FileUtils::getDirectory(route.fsPath)))
        return ErrorPages::build(403, route.location);
    if (std::remove(route.fsPath.c_str()) != 0)
        return ErrorPages::build(500, route.location);

    HttpResponse response;
    response.setStatus(204);
    return response;
}
