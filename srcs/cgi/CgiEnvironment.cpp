#include "cgi/CgiEnvironment.hpp"

#include <cctype>
#include <map>
#include <vector>

#include "config/ServerConfig.hpp"
#include "http/HttpResponse.hpp"
#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    void addVariable(std::vector<std::string>& env, const std::string& name,
                     const std::string& value)
    {
        env.push_back(name + "=" + value);
    }

    // "example.com:8080" -> "example.com"; "[::1]:8080" -> "[::1]" (the colons inside the
    // brackets belong to the address).
    std::string hostWithoutPort(const std::string& host)
    {
        if (!host.empty() && host[0] == '[')                    // IPv6: keep up to the "]"
        {
            const std::string::size_type close = host.find(']');
            return close == std::string::npos ? host : host.substr(0, close + 1);
        }
        const std::string::size_type colon = host.find(':');
        return colon == std::string::npos ? host : host.substr(0, colon);
    }

    // The configured name first; the Host header only when the server has no name.
    std::string serverName(const HttpRequest& request, const RouteResult& route)
    {
        if (route.server != NULL && !route.server->getServerNames().empty())
            return route.server->getServerNames().front();
        return hostWithoutPort(request.getHeader("Host"));
    }

    // Headers that must NOT reach the script as HTTP_*:
    //  - content-type / content-length: they have their own CONTENT_* variables;
    //  - transfer-encoding: the body was un-chunked already, "chunked" would be a lie;
    //  - proxy: "HTTP_PROXY" is read by HTTP libraries as the proxy to use (httpoxy);
    //  - a name with "_": "X_Foo" would end up as the same HTTP_X_FOO as "X-Foo", so a client
    //    could pose as a header that only a trusted front end is supposed to set.
    bool reachesTheScript(const std::string& lowerName)
    {
        return lowerName != "content-type" && lowerName != "content-length"
            && lowerName != "transfer-encoding" && lowerName != "proxy"
            && lowerName.find('_') == std::string::npos;
    }

    // "user-agent" -> "HTTP_USER_AGENT"
    std::string httpVariableName(const std::string& lowerName)
    {
        std::string name = "HTTP_";

        for (size_t i = 0; i < lowerName.size(); ++i)
        {
            const char c = lowerName[i];
            name += (c == '-') ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return name;
    }
}

CgiRequest CgiEnvironment::build(const HttpRequest& request, const RouteResult& route,
                                 const ConnectionInfo& connection,
                                 const std::string& interpreter)
{
    CgiRequest cgi;

    cgi.interpreter = interpreter;
    cgi.scriptName = FileUtils::getBasename(route.fsPath);
    cgi.workingDir = FileUtils::getDirectory(route.fsPath);
    cgi.body = request.getBody();

    std::vector<std::string>& env = cgi.env;
    addVariable(env, "GATEWAY_INTERFACE", "CGI/1.1");
    addVariable(env, "SERVER_PROTOCOL", "HTTP/1.1");
    addVariable(env, "SERVER_SOFTWARE", SERVER_SOFTWARE);
    addVariable(env, "SERVER_NAME", serverName(request, route));
    addVariable(env, "SERVER_PORT", StringUtils::toString(connection.serverPort));
    addVariable(env, "REMOTE_ADDR", connection.remoteAddress);
    addVariable(env, "REQUEST_METHOD", request.getMethod());
    addVariable(env, "SCRIPT_NAME", request.getPath());
    addVariable(env, "SCRIPT_FILENAME", cgi.scriptName);       // the script runs in workingDir
    // The whole path of the request, not only what follows the script, and the target as the
    // client sent it: the CGI program of the 42 tester refuses a request without them.
    addVariable(env, "PATH_INFO", request.getPath());
    addVariable(env, "REQUEST_URI", request.getUri());
    addVariable(env, "QUERY_STRING", request.getQuery());
    addVariable(env, "REDIRECT_STATUS", "200");                // php-cgi refuses to run without it
    if (!cgi.body.empty())
        addVariable(env, "CONTENT_LENGTH", StringUtils::toString(cgi.body.size()));
    if (request.hasHeader("Content-Type"))
        addVariable(env, "CONTENT_TYPE", request.getHeader("Content-Type"));

    const std::map<std::string, std::string>& headers = request.getHeaders();
    for (std::map<std::string, std::string>::const_iterator it = headers.begin();
         it != headers.end(); ++it)
    {
        if (reachesTheScript(it->first))
            addVariable(env, httpVariableName(it->first), it->second);
    }
    return cgi;
}
