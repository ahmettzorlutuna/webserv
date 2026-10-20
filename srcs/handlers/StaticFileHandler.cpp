#include "handlers/StaticFileHandler.hpp"

#include <string>

#include "http/ErrorPages.hpp"
#include "http/MimeTypes.hpp"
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

HttpResponse StaticFileHandler::serveFile(const std::string& path,
                                          const LocationConfig* location) const
{
    std::string content;
    HttpResponse response;

    // Say "forbidden" for what we must not or cannot send, before trying to read it.
    if (!FileUtils::isRegularFile(path) || !FileUtils::isReadable(path))
        return ErrorPages::build(403, location);
    // The file is readable, but reading it may still fail (disk full, ...).
    if (!FileUtils::readFile(path, content))
        return ErrorPages::build(500, location);
    response.setStatus(200);
    response.setBody(content, MimeTypes::fromPath(path));
    return response;
}

HttpResponse StaticFileHandler::handle(const HttpRequest& request, const RouteResult& route) const
{
    (void)request;
    if (!FileUtils::exists(route.fsPath))
        return ErrorPages::build(404, route.location);
    // TODO(phase 2, http): directories (redirect, index files, autoindex) and HEAD.
    if (FileUtils::isDirectory(route.fsPath))
        return ErrorPages::build(501, route.location);
    return serveFile(route.fsPath, route.location);
}
