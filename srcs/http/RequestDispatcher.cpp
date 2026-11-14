#include "http/RequestDispatcher.hpp"

#include <cstddef>

#include "cgi/CgiResponseParser.hpp"
#include "http/ErrorPages.hpp"

DispatchResult::DispatchResult()
    : startCgi(false), response(), cgi()
{
}

RequestDispatcher::RequestDispatcher()
{
}

RequestDispatcher::RequestDispatcher(const RequestDispatcher& other)
{
    (void)other;
}

RequestDispatcher& RequestDispatcher::operator=(const RequestDispatcher& other)
{
    (void)other;
    return *this;
}

RequestDispatcher::~RequestDispatcher()
{
}

namespace
{
    // The answer of a `return` directive: its status, a Location header and the small page
    // nginx shows. The default page is used on purpose, not an error_page of the location.
    HttpResponse makeRedirect(const LocationConfig& location)
    {
        HttpResponse response = ErrorPages::build(location.getReturnCode(), NULL);

        response.setHeader("Location", location.getReturnTarget());
        return response;
    }
}

HttpResponse RequestDispatcher::respond(const HttpRequest& request, const RouteResult& route) const
{
    const LocationConfig* location = route.location;
    const std::string& method = request.getMethod();

    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (location == NULL)
        return makeError(500, NULL);
    if (location->getReturnCode() != 0)
        return makeRedirect(*location);
    if (!location->isMethodAllowed(method))
        return makeError(405, location);
    // TODO(phase 3, http): run a CGI script when the extension asks for it.
    if (method == "GET" || method == "HEAD")
        return _staticFileHandler.handle(request, route);
    if (method == "POST")
        return _uploadHandler.handle(request, route);
    if (method == "DELETE")
        return _deleteHandler.handle(request, route);
    return makeError(501, location);
}

DispatchResult RequestDispatcher::dispatch(const HttpRequest& request, const RouteResult& route,
                                           const ConnectionInfo& connection) const
{
    DispatchResult result;

    (void)connection;                       // the CGI environment will need it
    result.response = respond(request, route);
    // The answer to HEAD never has a body, whatever made it: a file, an error, a redirect.
    if (request.getMethod() == "HEAD")
        result.response.setHeadOnly(true);
    return result;
}

HttpResponse RequestDispatcher::makeError(int status, const LocationConfig* location) const
{
    return ErrorPages::build(status, location);
}

HttpResponse RequestDispatcher::fromCgiOutput(const std::string& rawOutput) const
{
    HttpResponse response;

    // A script that printed nothing, or something that is no answer, is a bad gateway.
    if (!CgiResponseParser::parse(rawOutput, response))
        return makeError(502, NULL);
    return response;
}
