#include "http/RequestDispatcher.hpp"

#include <cstddef>

#include "cgi/CgiEnvironment.hpp"
#include "cgi/CgiResponseParser.hpp"
#include "http/ErrorPages.hpp"
#include "utils/FileUtils.hpp"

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

    // A decision that is simply an answer, no CGI. The answer is taken by value and swapped
    // in: its body (a file may be big) is not copied on the way.
    DispatchResult answerWith(HttpResponse response)
    {
        DispatchResult result;

        result.response.swap(response);
        return result;
    }

    // The script of a CGI request; the core is asked to run it. What exists has to be a
    // readable file: a directory that is called "x.py" is no script. A script that does not
    // exist is handed to the program all the same, like nginx hands every matching request to
    // its FastCGI server: the program may answer for any path (the one of the 42 tester
    // does). If it has no answer, the request ends as a 404 (see fromCgiOutput()). Only the
    // directory has to be there, because the program runs in it.
    DispatchResult startScript(const HttpRequest& request, const RouteResult& route,
                               const ConnectionInfo& connection, const std::string& interpreter)
    {
        if (FileUtils::exists(route.fsPath))
        {
            if (!FileUtils::isRegularFile(route.fsPath))
                return answerWith(ErrorPages::build(404, route.location));
            if (!FileUtils::isReadable(route.fsPath))
                return answerWith(ErrorPages::build(403, route.location));
        }
        else if (!FileUtils::isDirectory(FileUtils::getDirectory(route.fsPath)))
            return answerWith(ErrorPages::build(404, route.location));

        DispatchResult result;
        result.startCgi = true;
        result.cgi = CgiEnvironment::build(request, route, connection, interpreter);
        return result;
    }
}

DispatchResult RequestDispatcher::respond(const HttpRequest& request, const RouteResult& route,
                                          const ConnectionInfo& connection) const
{
    const LocationConfig* location = route.location;

    // A Router always finds a location; a missing one is our own mistake, not the client's.
    if (location == NULL)
        return answerWith(makeError(500, NULL));
    if (location->getReturnCode() != 0)
        return answerWith(makeRedirect(*location));
    if (!location->isMethodAllowed(request.getMethod()))
        return answerWith(makeError(405, location));

    // The extension of the file decides: ".py" with "cgi .py /usr/bin/python3" is a script.
    const std::string interpreter =
        location->getCgiInterpreter(FileUtils::getExtension(route.fsPath));
    if (!interpreter.empty())
        return startScript(request, route, connection, interpreter);
    return answerWith(runHandler(request, route));
}

HttpResponse RequestDispatcher::runHandler(const HttpRequest& request,
                                           const RouteResult& route) const
{
    const std::string& method = request.getMethod();

    if (method == "GET" || method == "HEAD")
        return _staticFileHandler.handle(request, route);
    if (method == "POST")
        return _uploadHandler.handle(request, route);
    if (method == "DELETE")
        return _deleteHandler.handle(request, route);
    return makeError(501, route.location);
}

DispatchResult RequestDispatcher::dispatch(const HttpRequest& request, const RouteResult& route,
                                           const ConnectionInfo& connection) const
{
    DispatchResult result = respond(request, route, connection);

    // The answer to HEAD never has a body, whatever made it: a file, an error, a redirect.
    // (A CGI answer does not exist yet: the core applies the rule when the script is done.)
    if (!result.startCgi && request.getMethod() == "HEAD")
        result.response.setHeadOnly(true);
    return result;
}

HttpResponse RequestDispatcher::makeError(int status, const LocationConfig* location) const
{
    return ErrorPages::build(status, location);
}

HttpResponse RequestDispatcher::fromCgiOutput(std::string& rawOutput,
                                              const RouteResult& route) const
{
    HttpResponse response;

    // Nothing was printed, or something that is no answer: for a script that exists this is
    // a bad gateway; one that does not exist was simply not found by its program.
    // (One variable for both ways out: the compiler returns it without copying its body.)
    if (!CgiResponseParser::parse(rawOutput, response))
        response = makeError(FileUtils::exists(route.fsPath) ? 502 : 404, route.location);
    return response;
}
