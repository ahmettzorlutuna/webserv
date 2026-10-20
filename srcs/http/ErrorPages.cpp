#include "http/ErrorPages.hpp"

#include <cstddef>
#include <vector>

#include "config/LocationConfig.hpp"
#include "http/StatusCodes.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    // The page nginx shows: the status twice (title and heading) and the server name.
    std::string defaultPage(int status)
    {
        const std::string title = StringUtils::toString(status) + " "
                                + StatusCodes::reasonPhrase(status);

        return "<html>\n"
               "<head><title>" + title + "</title></head>\n"
               "<body>\n"
               "<center><h1>" + title + "</h1></center>\n"
               "<hr><center>" + SERVER_SOFTWARE + "</center>\n"
               "</body>\n"
               "</html>\n";
    }

    // Reads the file named by the location's `error_page` for this status. False when the
    // location has none, or when the file is missing or unreadable.
    bool readCustomPage(int status, const LocationConfig* location, std::string& page)
    {
        if (location == NULL)
            return false;
        const std::string uri = location->getErrorPage(status);
        if (uri.empty())
            return false;
        // The file is read straight from the location's root: no internal redirect, so
        // a broken error page can never lead to a loop.
        return FileUtils::readFile(location->getRoot() + uri, page);
    }

    // The value of the Allow header: the methods of the location, with HEAD right after GET
    // (a location that allows GET allows HEAD too).
    std::string allowedMethods(const LocationConfig& location)
    {
        const std::vector<std::string>& methods = location.getAllowedMethods();
        const bool allowsGet = location.isMethodAllowed("GET");
        std::string list;

        for (size_t i = 0; i < methods.size(); ++i)
        {
            if (methods[i] == "HEAD" && allowsGet)
                continue;                   // written after GET below, never twice
            if (!list.empty())
                list += ", ";
            list += methods[i];
            if (methods[i] == "GET")
                list += ", HEAD";
        }
        return list;
    }
}

namespace ErrorPages
{
    HttpResponse build(int status, const LocationConfig* location)
    {
        HttpResponse response;
        std::string page;

        response.setStatus(status);
        if (!readCustomPage(status, location, page))
            page = defaultPage(status);
        response.setBody(page, "text/html");
        // A 405 must say which methods would work.
        if (status == 405 && location != NULL)
            response.setHeader("Allow", allowedMethods(*location));
        return response;
    }
}
