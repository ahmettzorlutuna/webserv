// Unit tests for Router, ServerConfig::findLocation/matchesName and
// LocationConfig::mapToFilesystem. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/router_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/router_test && ./obj/router_test
#include <string>
#include <vector>

#include "check.hpp"
#include "http/Router.hpp"

static LocationConfig makeLocation(const std::string& path, const std::string& root,
                                   const std::string& alias)
{
    LocationConfig location;
    location.setPath(path);
    location.setRoot(root);
    location.setAlias(alias);
    return location;
}

static HttpRequest makeRequest(const std::string& host, const std::string& path)
{
    HttpRequest request;
    request.setPath(path);
    if (!host.empty())
        request.setHeader("Host", host);
    return request;
}

// Routes `path` through a single server and checks the chosen location and file path.
static void checkRoute(const ServerConfig& server, const std::string& path,
                       const std::string& expectedLocation, const std::string& expectedFsPath)
{
    const std::vector<const ServerConfig*> candidates(1, &server);
    const RouteResult route = Router::resolve(candidates, makeRequest("", path));
    const std::string location = (route.location != NULL) ? route.location->getPath() : "(null)";
    if (location != expectedLocation || route.fsPath != expectedFsPath)
        std::cerr << path << "\n  expected: " << expectedLocation << " -> " << expectedFsPath
                  << "\n  actual:   " << location << " -> " << route.fsPath << std::endl;
    CHECK(location == expectedLocation && route.fsPath == expectedFsPath);
}

// The table of FAZ_REHBERI A2.2, plus a few edge cases.
static void testLocations()
{
    ServerConfig server;
    server.addLocation(makeLocation("/a/b", "./www", ""));   // added before "/a" on purpose
    server.addLocation(makeLocation("/", "./www", ""));
    server.addLocation(makeLocation("/kapouet", "./www", "/tmp/www"));
    server.addLocation(makeLocation("/a", "./www", ""));
    server.addLocation(makeLocation("/dir/", "./www", ""));   // written with a trailing '/'

    checkRoute(server, "/", "/", "./www/");
    checkRoute(server, "/index.html", "/", "./www/index.html");
    checkRoute(server, "/kapouet/pouic/toto/pouet", "/kapouet", "/tmp/www/pouic/toto/pouet");
    checkRoute(server, "/kapouet", "/kapouet", "/tmp/www");
    checkRoute(server, "/kapouet/", "/kapouet", "/tmp/www/");
    checkRoute(server, "/kapouetX", "/", "./www/kapouetX");
    checkRoute(server, "/a/b/c", "/a/b", "./www/a/b/c");
    checkRoute(server, "/a/bc", "/a", "./www/a/bc");
    checkRoute(server, "/a", "/a", "./www/a");
    checkRoute(server, "/ab", "/", "./www/ab");
    checkRoute(server, "/dir/x", "/dir/", "./www/dir/x");
    checkRoute(server, "/dirx", "/", "./www/dirx");

    // With alias, a trailing '/' of the URI stays in the file path.
    ServerConfig aliasRoot;
    aliasRoot.addLocation(makeLocation("/", "./www", "/tmp/www"));
    aliasRoot.addLocation(makeLocation("/dir/", "./www", "/tmp/d"));
    checkRoute(aliasRoot, "/pouic", "/", "/tmp/www/pouic");
    checkRoute(aliasRoot, "/", "/", "/tmp/www/");
    checkRoute(aliasRoot, "/dir/", "/dir/", "/tmp/d/");
    checkRoute(aliasRoot, "/dir/x", "/dir/", "/tmp/d/x");

    // No location matches: fall back to the first one instead of crashing.
    ServerConfig noRoot;
    noRoot.addLocation(makeLocation("/only", "./www", ""));
    checkRoute(noRoot, "/other", "/only", "./www/other");
}

static void testHosts()
{
    ServerConfig site;
    site.addServerName("localhost");
    site.addLocation(makeLocation("/", "./www/main", ""));

    ServerConfig example;
    example.addServerName("example.com");
    example.addServerName("www.example.com");
    example.addLocation(makeLocation("/", "./www/second", ""));

    CHECK(example.matchesName("example.com"));
    CHECK(example.matchesName("example.com:8080"));
    CHECK(example.matchesName("EXAMPLE.com"));
    CHECK(example.matchesName("www.example.com:80"));
    CHECK(!example.matchesName("example.com.evil.org"));
    CHECK(!example.matchesName("sub.example.com"));
    CHECK(!example.matchesName(""));

    std::vector<const ServerConfig*> candidates;
    candidates.push_back(&site);
    candidates.push_back(&example);

    RouteResult route = Router::resolve(candidates, makeRequest("example.com:8080", "/index.html"));
    CHECK(route.server == &example && route.fsPath == "./www/second/index.html");
    route = Router::resolve(candidates, makeRequest("EXAMPLE.com", "/"));
    CHECK(route.server == &example);
    route = Router::resolve(candidates, makeRequest("unknown.org", "/index.html"));
    CHECK(route.server == &site && route.fsPath == "./www/main/index.html");
    route = Router::resolve(candidates, makeRequest("", "/"));   // HTTP/1.0 without Host
    CHECK(route.server == &site);
    route = Router::resolve(candidates, makeRequest("127.0.0.1:8080", "/"));
    CHECK(route.server == &site);

    const std::vector<const ServerConfig*> none;
    route = Router::resolve(none, makeRequest("example.com", "/"));
    CHECK(route.server == NULL && route.location == NULL && route.fsPath.empty());
}

int main()
{
    testLocations();
    testHosts();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
