// Unit tests for StaticFileHandler. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/static_file_handler_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/static_file_handler_test && ./obj/static_file_handler_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "handlers/StaticFileHandler.hpp"
#include "http/HttpRequest.hpp"
#include "http/Router.hpp"
#include "utils/FileUtils.hpp"

// The site below is built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/static_handler_test_tmp";

static std::string inRoot(const std::string& name)
{
    return std::string(ROOT_DIR) + "/" + name;
}

static void removeTestFiles()
{
    std::remove(inRoot("errors/404.html").c_str());
    rmdir(inRoot("errors").c_str());
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(inRoot("errors").c_str(), 0755);
    FileUtils::writeFile(inRoot("errors/404.html"), "<h1>Custom 404</h1>\n");
}

// A GET request for `uri`. The uri must not contain escapes ("%20"), so path == uri up to '?'.
static HttpRequest makeRequest(const std::string& uri)
{
    HttpRequest request;
    const std::string::size_type questionPos = uri.find('?');

    request.setMethod("GET");
    request.setUri(uri);
    request.setPath(uri.substr(0, questionPos));
    request.setQuery(questionPos == std::string::npos ? "" : uri.substr(questionPos + 1));
    request.setVersion("HTTP/1.1");
    return request;
}

// What the Router would hand over for this location and file system path.
static RouteResult makeRoute(const LocationConfig& location, const std::string& fsPath)
{
    RouteResult route;

    route.location = &location;
    route.fsPath = fsPath;
    return route;
}

static void testMissingPathGives404()
{
    LocationConfig location;
    location.setRoot(ROOT_DIR);

    // Used through the interface, the way the dispatcher will use every handler.
    const StaticFileHandler staticHandler;
    const IRequestHandler& handler = staticHandler;

    const HttpResponse response = handler.handle(makeRequest("/nothing.html"),
                                                 makeRoute(location, inRoot("nothing.html")));

    CHECK(response.getStatus() == 404);
    CHECK(response.getBody().find("404 Not Found") != std::string::npos);

    CHECK(handler.handle(makeRequest("/x"), makeRoute(location, "")).getStatus() == 404);
    CHECK(handler.handle(makeRequest("/x"), makeRoute(location, inRoot("a/b/c.html")))
              .getStatus() == 404);
}

static void testMissingPathUsesTheCustomErrorPage()
{
    LocationConfig location;
    location.setRoot(ROOT_DIR);
    location.setErrorPage(404, "/errors/404.html");

    const StaticFileHandler handler;
    const HttpResponse response = handler.handle(makeRequest("/nothing.html"),
                                                 makeRoute(location, inRoot("nothing.html")));

    CHECK(response.getStatus() == 404);
    CHECK(response.getBody() == "<h1>Custom 404</h1>\n");
}

int main()
{
    createTestFiles();
    testMissingPathGives404();
    testMissingPathUsesTheCustomErrorPage();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
