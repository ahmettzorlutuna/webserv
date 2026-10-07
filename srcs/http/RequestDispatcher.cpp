#include "http/RequestDispatcher.hpp"

#include <cstddef>

#include "http/StatusCodes.hpp"
#include "utils/StringUtils.hpp"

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

DispatchResult RequestDispatcher::dispatch(const HttpRequest& request, const RouteResult& route,
                                           const ConnectionInfo& connection) const
{
    // TODO(phase 2-3, http): decide in this order:
    //   return (redirect) -> allow_methods (405 + Allow) -> CGI by extension
    //   -> GET / POST / DELETE handlers.
    (void)request;
    (void)connection;
    DispatchResult result;
    result.response = makeError(501, route.location);
    return result;
}

HttpResponse RequestDispatcher::makeError(int status, const LocationConfig* location) const
{
    // TODO(phase 2, http): read the configured error_page file when there is one,
    // otherwise build the nginx-style default page.
    (void)location;
    HttpResponse response;
    response.setStatus(status);
    response.setBody(StringUtils::toString(status) + " " + StatusCodes::reasonPhrase(status) + "\n",
                     "text/plain");
    return response;
}

HttpResponse RequestDispatcher::fromCgiOutput(const std::string& rawOutput) const
{
    // TODO(phase 3, http): read "Status:", "Content-Type" and the other CGI headers;
    // the body starts after the first empty line.
    (void)rawOutput;
    return makeError(502, NULL);
}
