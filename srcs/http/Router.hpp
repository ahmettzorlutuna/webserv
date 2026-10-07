#ifndef ROUTER_HPP
#define ROUTER_HPP

#include <string>
#include <vector>

#include "config/ServerConfig.hpp"
#include "http/HttpRequest.hpp"

// Where a request goes inside the configuration.
struct RouteResult
{
    const ServerConfig*   server;     // server block chosen by the Host header
    const LocationConfig* location;   // longest matching location of that server
    std::string           fsPath;     // file system path of the requested URI

    RouteResult();
};

class Router
{
public:
    // `candidates` are the servers listening on the address the client used.
    // The first one is the default server (like nginx).
    static RouteResult resolve(const std::vector<const ServerConfig*>& candidates,
                               const HttpRequest& request);
};

#endif
