#include "http/Router.hpp"

#include <cstddef>

// Like nginx: the first server whose server_name matches the Host header,
// otherwise the first server of the address (the default server).
static const ServerConfig* chooseServer(const std::vector<const ServerConfig*>& candidates,
                                        const std::string& hostHeader)
{
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        if (candidates[i]->matchesName(hostHeader))
            return candidates[i];
    }
    return candidates[0];
}

RouteResult::RouteResult()
    : server(NULL), location(NULL), fsPath()
{
}

RouteResult Router::resolve(const std::vector<const ServerConfig*>& candidates,
                            const HttpRequest& request)
{
    RouteResult route;
    if (candidates.empty())
        return route;
    route.server = chooseServer(candidates, request.getHeader("Host"));
    route.location = &route.server->findLocation(request.getPath());
    route.fsPath = route.location->mapToFilesystem(request.getPath());
    return route;
}
