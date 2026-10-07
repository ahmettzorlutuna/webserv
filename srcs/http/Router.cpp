#include "http/Router.hpp"

#include <cstddef>

RouteResult::RouteResult()
    : server(NULL), location(NULL), fsPath()
{
}

RouteResult Router::resolve(const std::vector<const ServerConfig*>& candidates,
                            const HttpRequest& request)
{
    // TODO(phase 2, core): pick the candidate whose server_name matches the Host
    // header (ServerConfig::matchesName); fall back to the first candidate.
    RouteResult route;
    if (candidates.empty())
        return route;
    route.server = candidates[0];
    route.location = &route.server->findLocation(request.getPath());
    route.fsPath = route.location->mapToFilesystem(request.getPath());
    return route;
}
