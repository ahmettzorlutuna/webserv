#ifndef REQUESTDISPATCHER_HPP
#define REQUESTDISPATCHER_HPP

#include <string>

#include "cgi/CgiRequest.hpp"
#include "config/LocationConfig.hpp"
#include "handlers/DeleteHandler.hpp"
#include "handlers/StaticFileHandler.hpp"
#include "handlers/UploadHandler.hpp"
#include "http/ConnectionInfo.hpp"
#include "http/HttpRequest.hpp"
#include "http/HttpResponse.hpp"
#include "http/Router.hpp"

// What the core must do with a request: send `response`, or run `cgi` first.
struct DispatchResult
{
    bool         startCgi;
    HttpResponse response;   // used when startCgi is false
    CgiRequest   cgi;        // used when startCgi is true

    DispatchResult();
};

// Decides how a complete request is answered: redirect, 405, CGI or a handler.
class RequestDispatcher
{
public:
    RequestDispatcher();
    RequestDispatcher(const RequestDispatcher& other);
    RequestDispatcher& operator=(const RequestDispatcher& other);
    ~RequestDispatcher();

    DispatchResult dispatch(const HttpRequest& request, const RouteResult& route,
                            const ConnectionInfo& connection) const;

    // Error response with the location's error_page, or the default page.
    // `location` may be NULL when the error happens before routing (e.g. 400).
    HttpResponse makeError(int status, const LocationConfig* location) const;

    // Turns the raw CGI output (headers, empty line, body) into a response. Output that is
    // empty or invalid is a 502, or a 404 when the script of `route` does not exist: the
    // program had nothing to run. Both use the error_page of the location like every other
    // error (no location: the default page).
    // The body is moved out of `rawOutput`, not copied: it holds nothing useful afterwards.
    HttpResponse fromCgiOutput(std::string& rawOutput, const RouteResult& route) const;

private:
    // The decision without the HEAD rule: redirect, 405, a CGI script or a handler, in that
    // order.
    DispatchResult respond(const HttpRequest& request, const RouteResult& route,
                           const ConnectionInfo& connection) const;

    // GET and HEAD serve a file, POST stores an upload, DELETE removes a file.
    HttpResponse runHandler(const HttpRequest& request, const RouteResult& route) const;

    // The handlers are stateless, so copying a dispatcher has nothing to copy for them.
    StaticFileHandler _staticFileHandler;
    UploadHandler     _uploadHandler;
    DeleteHandler     _deleteHandler;
};

#endif
