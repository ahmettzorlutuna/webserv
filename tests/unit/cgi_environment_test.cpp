// Unit tests for CgiEnvironment. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/cgi_environment_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/cgi_environment_test && ./obj/cgi_environment_test
#include <string>
#include <vector>

#include "cgi/CgiEnvironment.hpp"
#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "config/ServerConfig.hpp"
#include "http/ConnectionInfo.hpp"
#include "http/HttpRequest.hpp"
#include "http/Router.hpp"

static const char* const MISSING = "<missing>";

// The value of the variable `name` in the environment, or MISSING.
static std::string envValue(const CgiRequest& cgi, const std::string& name)
{
    const std::string prefix = name + "=";

    for (size_t i = 0; i < cgi.env.size(); ++i)
    {
        if (cgi.env[i].compare(0, prefix.size(), prefix) == 0)
            return cgi.env[i].substr(prefix.size());
    }
    return MISSING;
}

// How many entries are called `name` (a variable must never appear twice).
static size_t envCount(const CgiRequest& cgi, const std::string& name)
{
    const std::string prefix = name + "=";
    size_t count = 0;

    for (size_t i = 0; i < cgi.env.size(); ++i)
    {
        if (cgi.env[i].compare(0, prefix.size(), prefix) == 0)
            ++count;
    }
    return count;
}

static HttpRequest makeRequest(const std::string& method, const std::string& path,
                               const std::string& query = "")
{
    HttpRequest request;

    request.setMethod(method);
    request.setUri(query.empty() ? path : path + "?" + query);
    request.setPath(path);
    request.setQuery(query);
    request.setVersion("HTTP/1.1");
    return request;
}

static ConnectionInfo makeConnection()
{
    ConnectionInfo connection;

    connection.remoteAddress = "10.0.0.7";
    connection.serverPort = 8080;
    return connection;
}

static RouteResult makeRoute(const ServerConfig* server, const std::string& fsPath)
{
    RouteResult route;

    route.server = server;
    route.fsPath = fsPath;
    return route;
}

static CgiRequest build(const HttpRequest& request, const ServerConfig* server = NULL,
                        const std::string& fsPath = "www/cgi-bin/hello.py")
{
    return CgiEnvironment::build(request, makeRoute(server, fsPath), makeConnection(),
                                 "/usr/bin/python3");
}

static void testTheFixedVariablesOfAGet()
{
    HttpRequest request = makeRequest("GET", "/cgi-bin/hello.py", "name=ali&x=%20y");
    request.setHeader("Host", "example.com:8080");
    const CgiRequest cgi = build(request);

    CHECK(envValue(cgi, "GATEWAY_INTERFACE") == "CGI/1.1");
    CHECK(envValue(cgi, "SERVER_PROTOCOL") == "HTTP/1.1");
    CHECK(envValue(cgi, "SERVER_SOFTWARE") == "webserv/1.0");
    CHECK(envValue(cgi, "SERVER_PORT") == "8080");
    CHECK(envValue(cgi, "REMOTE_ADDR") == "10.0.0.7");
    CHECK(envValue(cgi, "REQUEST_METHOD") == "GET");
    CHECK(envValue(cgi, "SCRIPT_NAME") == "/cgi-bin/hello.py");
    CHECK(envValue(cgi, "SCRIPT_FILENAME") == "hello.py");
    CHECK(envValue(cgi, "PATH_INFO") == "/cgi-bin/hello.py");      // the whole path
    CHECK(envValue(cgi, "REQUEST_URI") == "/cgi-bin/hello.py?name=ali&x=%20y");
    CHECK(envValue(cgi, "QUERY_STRING") == "name=ali&x=%20y");     // exactly as sent
    CHECK(envValue(cgi, "REDIRECT_STATUS") == "200");
    CHECK(envCount(cgi, "REQUEST_METHOD") == 1);
}

// PATH_INFO is the path the server understood (escapes decoded), REQUEST_URI is the target
// as the client wrote it. The CGI program of the 42 tester builds the path from REQUEST_URI
// and refuses the request when PATH_INFO is empty or another path.
static void testThePathAndTheTargetOfTheRequest()
{
    HttpRequest request = makeRequest("POST", "/directory/my script.bla", "a=1");
    request.setUri("/directory/my%20script.bla?a=1");
    const CgiRequest cgi = build(request, NULL, "YoupiBanane/my script.bla");

    CHECK(envValue(cgi, "PATH_INFO") == "/directory/my script.bla");
    CHECK(envValue(cgi, "REQUEST_URI") == "/directory/my%20script.bla?a=1");
    CHECK(envValue(cgi, "SCRIPT_NAME") == "/directory/my script.bla");
    CHECK(envValue(cgi, "QUERY_STRING") == "a=1");
    CHECK(envCount(cgi, "PATH_INFO") == 1);
    CHECK(envCount(cgi, "REQUEST_URI") == 1);

    // A header cannot pose as one of them: it only arrives under its HTTP_ name.
    request.setHeader("Path-Info", "/etc/passwd");
    request.setHeader("Request-Uri", "/other");
    const CgiRequest withHeaders = build(request, NULL, "YoupiBanane/my script.bla");
    CHECK(envValue(withHeaders, "PATH_INFO") == "/directory/my script.bla");
    CHECK(envValue(withHeaders, "REQUEST_URI") == "/directory/my%20script.bla?a=1");
    CHECK(envValue(withHeaders, "HTTP_PATH_INFO") == "/etc/passwd");
}

static void testTheScriptIsRunFromItsOwnDirectory()
{
    const HttpRequest request = makeRequest("GET", "/cgi-bin/hello.py");
    const CgiRequest cgi = build(request);

    CHECK(cgi.interpreter == "/usr/bin/python3");
    CHECK(cgi.scriptName == "hello.py");
    CHECK(cgi.workingDir == "www/cgi-bin");

    const CgiRequest local = build(request, NULL, "hello.py");     // no directory in the path
    CHECK(local.scriptName == "hello.py");
    CHECK(local.workingDir == ".");
}

static void testAGetHasNoBodyVariables()
{
    const CgiRequest cgi = build(makeRequest("GET", "/cgi-bin/hello.py"));

    CHECK(envValue(cgi, "CONTENT_LENGTH") == MISSING);
    CHECK(envValue(cgi, "CONTENT_TYPE") == MISSING);
    CHECK(envValue(cgi, "QUERY_STRING") == "");                    // present, but empty
}

// The body itself stays in the request (the core moves it to the script's stdin): only its
// length and its type go into the environment.
static void testTheLengthAndTheTypeOfAPostBodyGoToTheEnvironment()
{
    HttpRequest request = makeRequest("POST", "/cgi-bin/form.py");
    request.setHeader("Content-Type", "application/x-www-form-urlencoded");
    request.setBody("a=1&b=2");
    const CgiRequest cgi = build(request);

    CHECK(request.getBody() == "a=1&b=2");
    CHECK(envValue(cgi, "REQUEST_METHOD") == "POST");
    CHECK(envValue(cgi, "CONTENT_LENGTH") == "7");
    CHECK(envValue(cgi, "CONTENT_TYPE") == "application/x-www-form-urlencoded");
}

static void testHeadersBecomeHttpVariables()
{
    HttpRequest request = makeRequest("GET", "/cgi-bin/env.py");
    request.setHeader("Host", "example.com");
    request.setHeader("User-Agent", "curl/8.0");
    request.setHeader("Cookie", "a=1; b=2");
    request.setHeader("X-Custom-Thing", "yes");
    const CgiRequest cgi = build(request);

    CHECK(envValue(cgi, "HTTP_HOST") == "example.com");
    CHECK(envValue(cgi, "HTTP_USER_AGENT") == "curl/8.0");
    CHECK(envValue(cgi, "HTTP_COOKIE") == "a=1; b=2");
    CHECK(envValue(cgi, "HTTP_X_CUSTOM_THING") == "yes");
}

static void testContentTypeAndLengthAreNotRepeatedAsHttpVariables()
{
    HttpRequest request = makeRequest("POST", "/cgi-bin/form.py");
    request.setHeader("Content-Type", "text/plain");
    request.setHeader("Content-Length", "3");
    request.setBody("abc");
    const CgiRequest cgi = build(request);

    CHECK(envValue(cgi, "HTTP_CONTENT_TYPE") == MISSING);
    CHECK(envValue(cgi, "HTTP_CONTENT_LENGTH") == MISSING);
    CHECK(envCount(cgi, "CONTENT_LENGTH") == 1);
    CHECK(envCount(cgi, "CONTENT_TYPE") == 1);
}

static void testHeadersThatCouldMisleadTheScriptAreDropped()
{
    HttpRequest request = makeRequest("GET", "/cgi-bin/env.py");
    request.setHeader("X_Foo", "fake");              // would look like "X-Foo" in the environment
    request.setHeader("Proxy", "http://evil:8080");  // httpoxy: libraries trust HTTP_PROXY
    request.setHeader("Transfer-Encoding", "chunked");   // the body was un-chunked already
    request.setHeader("Accept", "*/*");
    const CgiRequest cgi = build(request);

    CHECK(envValue(cgi, "HTTP_X_FOO") == MISSING);
    CHECK(envValue(cgi, "HTTP_PROXY") == MISSING);
    CHECK(envValue(cgi, "HTTP_TRANSFER_ENCODING") == MISSING);
    CHECK(envValue(cgi, "HTTP_ACCEPT") == "*/*");    // the others still arrive
}

static void testAClientCannotOverwriteAFixedVariable()
{
    HttpRequest request = makeRequest("GET", "/cgi-bin/env.py");
    request.setHeader("Redirect-Status", "404");
    request.setHeader("Request-Method", "DELETE");
    const CgiRequest cgi = build(request);

    CHECK(envValue(cgi, "REDIRECT_STATUS") == "200");
    CHECK(envValue(cgi, "REQUEST_METHOD") == "GET");
    CHECK(envValue(cgi, "HTTP_REQUEST_METHOD") == "DELETE");    // only under its own name
    CHECK(envCount(cgi, "REQUEST_METHOD") == 1);
}

static void testTheServerNameComesFromTheConfigurationFirst()
{
    ServerConfig server;
    server.addServerName("site.test");
    server.addServerName("www.site.test");

    HttpRequest request = makeRequest("GET", "/cgi-bin/hello.py");
    request.setHeader("Host", "other.test:8080");
    CHECK(envValue(build(request, &server), "SERVER_NAME") == "site.test");
}

static void testTheServerNameFallsBackToTheHostHeader()
{
    const ServerConfig withoutNames;                 // no server_name at all
    HttpRequest request = makeRequest("GET", "/cgi-bin/hello.py");

    request.setHeader("Host", "other.test:8080");
    CHECK(envValue(build(request, &withoutNames), "SERVER_NAME") == "other.test");
    CHECK(envValue(build(request, NULL), "SERVER_NAME") == "other.test");

    request.setHeader("Host", "other.test");         // no port to strip
    CHECK(envValue(build(request), "SERVER_NAME") == "other.test");

    request.setHeader("Host", "[::1]:8080");         // IPv6: the colons inside [] stay
    CHECK(envValue(build(request), "SERVER_NAME") == "[::1]");

    const HttpRequest noHost = makeRequest("GET", "/cgi-bin/hello.py");
    CHECK(envValue(build(noHost), "SERVER_NAME") == "");
}

static void testVariablesAreNeverDuplicated()
{
    HttpRequest request = makeRequest("POST", "/cgi-bin/form.py", "q=1");
    request.setHeader("Host", "example.com");
    request.setHeader("Content-Type", "text/plain");
    request.setBody("abc");
    const CgiRequest cgi = build(request);

    for (size_t i = 0; i < cgi.env.size(); ++i)
    {
        const std::string name = cgi.env[i].substr(0, cgi.env[i].find('='));
        CHECK(cgi.env[i].find('=') != std::string::npos);      // always NAME=value
        CHECK(envCount(cgi, name) == 1);
    }
}

int main()
{
    testTheFixedVariablesOfAGet();
    testThePathAndTheTargetOfTheRequest();
    testTheScriptIsRunFromItsOwnDirectory();
    testAGetHasNoBodyVariables();
    testTheLengthAndTheTypeOfAPostBodyGoToTheEnvironment();
    testHeadersBecomeHttpVariables();
    testContentTypeAndLengthAreNotRepeatedAsHttpVariables();
    testHeadersThatCouldMisleadTheScriptAreDropped();
    testAClientCannotOverwriteAFixedVariable();
    testTheServerNameComesFromTheConfigurationFirst();
    testTheServerNameFallsBackToTheHostHeader();
    testVariablesAreNeverDuplicated();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
