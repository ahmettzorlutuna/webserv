#include "handlers/StaticFileHandler.hpp"

#include <cstddef>
#include <string>
#include <vector>

#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "http/MimeTypes.hpp"
#include "utils/FileUtils.hpp"

namespace
{
    // "/docs" -> "/docs/", "/my%20dir?x=1" -> "/my%20dir/?x=1". The raw form of the request
    // target is used, not the decoded path: a Location header must stay a valid URL.
    HttpResponse redirectToDirectory(const HttpRequest& request)
    {
        const std::string& uri = request.getUri();
        const std::string::size_type queryPos = uri.find('?');
        std::string target = uri.substr(0, queryPos) + "/";
        HttpResponse response = ErrorPages::build(301, NULL);

        if (queryPos != std::string::npos)
            target += uri.substr(queryPos);
        response.setHeader("Location", target);
        return response;
    }
}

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

HttpResponse StaticFileHandler::serveDirectory(const HttpRequest& request,
                                               const RouteResult& route) const
{
    const std::string& path = request.getPath();
    const std::vector<std::string>& indexFiles = route.location->getIndexFiles();

    // Without the final slash the relative links of the page would break: ask for it.
    if (path.empty() || path[path.size() - 1] != '/')
        return redirectToDirectory(request);
    for (size_t i = 0; i < indexFiles.size(); ++i)
    {
        const std::string candidate = FileUtils::joinPath(route.fsPath, indexFiles[i]);
        if (FileUtils::isRegularFile(candidate))
            return serveFile(candidate, route.location);
    }
    // TODO(phase 2, http): the directory listing when autoindex is on.
    if (route.location->isAutoindexOn())
        return ErrorPages::build(501, route.location);
    return ErrorPages::build(403, route.location);
}

HttpResponse StaticFileHandler::handle(const HttpRequest& request, const RouteResult& route) const
{
    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (route.location == NULL)
        return ErrorPages::build(500, NULL);
    if (!FileUtils::exists(route.fsPath))
        return ErrorPages::build(404, route.location);
    // TODO(phase 2, http): HEAD.
    if (FileUtils::isDirectory(route.fsPath))
        return serveDirectory(request, route);
    return serveFile(route.fsPath, route.location);
}
