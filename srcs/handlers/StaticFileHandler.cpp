#include "handlers/StaticFileHandler.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "http/MimeTypes.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    // One line of the listing, like  <a href="images/">images/</a>. The name goes into the
    // address percent-encoded and into the text HTML-escaped; a directory ends with a slash.
    std::string listingLine(const std::string& name, bool isDirectory)
    {
        const std::string suffix = isDirectory ? "/" : "";

        return "<a href=\"" + StringUtils::percentEncode(name) + suffix + "\">"
             + StringUtils::htmlEscape(name + suffix) + "</a>\n";
    }

    // "/docs" -> "/docs/", "/my%20dir?x=1" -> "/my%20dir/?x=1". The raw form of the request
    // target is used, not the decoded path: a Location header must stay a valid URL.
    // It starts with one slash only: "//docs/" would be read as the host "docs" by a browser.
    HttpResponse redirectToDirectory(const HttpRequest& request)
    {
        const std::string& uri = request.getUri();
        const std::string::size_type queryPos = uri.find('?');
        std::string path = uri.substr(0, queryPos);
        const std::string::size_type nameStart = path.find_first_not_of('/');
        path.erase(0, nameStart == std::string::npos ? path.size() : nameStart);
        std::string target = "/" + path + "/";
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
        response = ErrorPages::build(403, location);
    // The file is readable, but reading it may still fail (disk full, ...).
    else if (!FileUtils::readFile(path, content))
        response = ErrorPages::build(500, location);
    else
    {
        response.setStatus(200);
        response.takeBody(content, MimeTypes::fromPath(path));   // moved, not copied
    }
    // One variable for every way out: the compiler returns it without copying a big file.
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
    if (route.location->isAutoindexOn())
        return serveListing(request, route);
    // No index file and no listing: there is nothing to show. (nginx answers 403 here; the
    // 42 tester asks for 404.)
    return ErrorPages::build(404, route.location);
}

HttpResponse StaticFileHandler::serveListing(const HttpRequest& request,
                                             const RouteResult& route) const
{
    std::vector<std::string> names;
    HttpResponse response;

    if (!FileUtils::listDirectory(route.fsPath, names))
        return ErrorPages::build(403, route.location);
    std::sort(names.begin(), names.end());          // readdir() gives no useful order

    // The path comes from the request: it is escaped like every other name.
    const std::string title = "Index of " + StringUtils::htmlEscape(request.getPath());
    std::string page = "<html>\n<head><title>" + title + "</title></head>\n"
                       "<body>\n<h1>" + title + "</h1><hr><pre>";

    if (request.getPath() != "/")                   // the root of the site has no parent
        page += "<a href=\"../\">../</a>\n";
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (names[i][0] == '.')                     // .git, .env, ...: not for the public
            continue;
        const std::string fullPath = FileUtils::joinPath(route.fsPath, names[i]);
        page += listingLine(names[i], FileUtils::isDirectory(fullPath));
    }
    page += "</pre><hr></body>\n</html>\n";
    response.setStatus(200);
    response.setBody(page, MimeTypes::HTML_UTF8);
    return response;
}

HttpResponse StaticFileHandler::handle(const HttpRequest& request, const RouteResult& route) const
{
    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (route.location == NULL)
        return ErrorPages::build(500, NULL);
    if (!FileUtils::exists(route.fsPath))
        return ErrorPages::build(404, route.location);
    if (FileUtils::isDirectory(route.fsPath))
        return serveDirectory(request, route);
    return serveFile(route.fsPath, route.location);
}
