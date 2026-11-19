#ifndef CGIENVIRONMENT_HPP
#define CGIENVIRONMENT_HPP

#include <string>

#include "cgi/CgiRequest.hpp"
#include "http/ConnectionInfo.hpp"
#include "http/HttpRequest.hpp"
#include "http/Router.hpp"

// Turns an HTTP request into what a CGI script is started with (RFC 3875): the environment
// variables and the directory it runs in. The body for its stdin stays in the request.
class CgiEnvironment
{
public:
    // `interpreter` is the absolute path of the program that runs the script (".py" ->
    // "/usr/bin/python3"); `route.fsPath` is the script. The request headers become HTTP_*
    // variables, except the ones that could mislead the script (see the .cpp).
    static CgiRequest build(const HttpRequest& request, const RouteResult& route,
                            const ConnectionInfo& connection, const std::string& interpreter);
};

#endif
