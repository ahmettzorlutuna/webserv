#include "handlers/UploadHandler.hpp"

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    const size_t MAX_FILE_NAME_BYTES = 200;       // file systems stop at 255; stay below
    const size_t MAX_RENAME_ATTEMPTS = 10000;     // "photo_1.png" ... "photo_10000.png"

    bool isMultipart(const HttpRequest& request)
    {
        const std::string type = StringUtils::toLower(request.getHeader("Content-Type"));

        return type.compare(0, 19, "multipart/form-data") == 0;
    }

    // A name we accept for a file in the store: one plain name, never a path.
    bool isUsableFileName(const std::string& name)
    {
        if (name.empty() || name == "." || name == ".." || name.size() > MAX_FILE_NAME_BYTES)
            return false;
        for (size_t i = 0; i < name.size(); ++i)
        {
            const unsigned char byte = static_cast<unsigned char>(name[i]);
            if (name[i] == '/' || name[i] == '\\' || byte < 0x20 || byte == 0x7f)
                return false;
        }
        return true;
    }

    // The file name the client asked for: what follows the path of the location, reduced to
    // its last part. "/uploads/notes.txt" in the location "/uploads" gives "notes.txt";
    // "/uploads" and "/uploads/" give "" (no name was asked for).
    std::string requestedFileName(const std::string& requestPath, const std::string& locationPath)
    {
        std::string prefix = locationPath;

        if (!prefix.empty() && prefix[prefix.size() - 1] == '/')
            prefix.erase(prefix.size() - 1);                    // "/" -> "", "/up/" -> "/up"
        if (requestPath.compare(0, prefix.size(), prefix) != 0)
            return FileUtils::getBasename(requestPath);
        return FileUtils::getBasename(requestPath.substr(prefix.size()));
    }

    // "upload_1700000000": when two uploads share a second, findFreeName() separates them.
    std::string generatedFileName()
    {
        return "upload_" + StringUtils::toString(std::time(NULL));
    }

    // The 201 answer: a Location header for the first file and a page listing all of them.
    // The names go into the addresses percent-encoded and into the text HTML-escaped.
    HttpResponse createdResponse(const std::string& locationPath,
                                 const std::vector<std::string>& names)
    {
        HttpResponse response;
        std::string page = "<html>\n<head><title>201 Created</title></head>\n"
                           "<body>\n<h1>201 Created</h1>\n<ul>\n";

        for (size_t i = 0; i < names.size(); ++i)
        {
            const std::string url = FileUtils::joinPath(locationPath,
                                                        StringUtils::percentEncode(names[i]));
            if (i == 0)
                response.setHeader("Location", url);
            page += "<li><a href=\"" + StringUtils::htmlEscape(url) + "\">"
                  + StringUtils::htmlEscape(names[i]) + "</a></li>\n";
        }
        page += "</ul>\n</body>\n</html>\n";
        response.setStatus(201);
        response.setBody(page, "text/html");
        return response;
    }
}

UploadHandler::UploadHandler()
{
}

UploadHandler::UploadHandler(const UploadHandler& other)
    : IRequestHandler(other)
{
}

UploadHandler& UploadHandler::operator=(const UploadHandler& other)
{
    (void)other;
    return *this;
}

UploadHandler::~UploadHandler()
{
}

HttpResponse UploadHandler::saveRawBody(const HttpRequest& request, const RouteResult& route) const
{
    const std::string& store = route.location->getUploadStore();
    std::string name = requestedFileName(request.getPath(), route.location->getPath());
    std::vector<std::string> saved;

    if (request.getBody().empty())
        return ErrorPages::build(400, route.location);          // nothing to store
    if (!isUsableFileName(name))
        name = generatedFileName();
    name = FileUtils::findFreeName(store, name, MAX_RENAME_ATTEMPTS);
    if (name.empty() || !FileUtils::writeFile(FileUtils::joinPath(store, name), request.getBody()))
        return ErrorPages::build(500, route.location);
    saved.push_back(name);
    return createdResponse(route.location->getPath(), saved);
}

HttpResponse UploadHandler::handle(const HttpRequest& request, const RouteResult& route) const
{
    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (route.location == NULL)
        return ErrorPages::build(500, NULL);
    const std::string& store = route.location->getUploadStore();

    // No Allow header on this 405 (location NULL): it would list POST, which is the problem.
    if (store.empty())
        return ErrorPages::build(405, NULL);
    if (!FileUtils::isDirectory(store))
        return ErrorPages::build(500, route.location);          // a mistake in the configuration
    if (!FileUtils::isWritable(store))
        return ErrorPages::build(403, route.location);
    // TODO(phase 3, http): multipart/form-data.
    if (isMultipart(request))
        return ErrorPages::build(501, route.location);
    return saveRawBody(request, route);
}
