// Unit tests for ErrorPages. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/error_pages_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/error_pages_test && ./obj/error_pages_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "utils/FileUtils.hpp"

// The pages below live in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/error_pages_test_tmp";

static std::string inRoot(const std::string& name)
{
    return std::string(ROOT_DIR) + "/" + name;
}

static void removeTestFiles()
{
    chmod(inRoot("errors/secret.html").c_str(), 0600);
    std::remove(inRoot("errors/404.html").c_str());
    std::remove(inRoot("errors/50x.html").c_str());
    std::remove(inRoot("errors/secret.html").c_str());
    rmdir(inRoot("errors/folder.html").c_str());
    rmdir(inRoot("errors").c_str());
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(inRoot("errors").c_str(), 0755);
    mkdir(inRoot("errors/folder.html").c_str(), 0755);
    FileUtils::writeFile(inRoot("errors/404.html"), "<h1>Custom 404</h1>\n");
    FileUtils::writeFile(inRoot("errors/50x.html"), "<h1>Custom server error</h1>");
    FileUtils::writeFile(inRoot("errors/secret.html"), "<h1>secret</h1>");
    chmod(inRoot("errors/secret.html").c_str(), 0000);
}

// The default page, as nginx draws it.
static std::string defaultPage(const std::string& title)
{
    return "<html>\n"
           "<head><title>" + title + "</title></head>\n"
           "<body>\n"
           "<center><h1>" + title + "</h1></center>\n"
           "<hr><center>webserv/1.0</center>\n"
           "</body>\n"
           "</html>\n";
}

static LocationConfig locationWithRoot()
{
    LocationConfig location;

    location.setRoot(ROOT_DIR);
    return location;
}

static void testDefaultPages()
{
    HttpResponse response = ErrorPages::build(404, NULL);

    CHECK(response.getStatus() == 404);
    CHECK(response.getBody() == defaultPage("404 Not Found"));
    CHECK(response.serialize().find("Content-Type: text/html\r\n") != std::string::npos);

    CHECK(ErrorPages::build(403, NULL).getBody() == defaultPage("403 Forbidden"));
    CHECK(ErrorPages::build(500, NULL).getBody() == defaultPage("500 Internal Server Error"));
    CHECK(ErrorPages::build(413, NULL).getStatus() == 413);
    CHECK(ErrorPages::build(599, NULL).getBody() == defaultPage("599 Unknown"));
}

static void testLocationWithoutErrorPage()
{
    const LocationConfig location = locationWithRoot();

    // The location is known, but it has no error_page at all.
    CHECK(ErrorPages::build(404, &location).getBody() == defaultPage("404 Not Found"));
}

static void testCustomPages()
{
    LocationConfig location = locationWithRoot();
    location.setErrorPage(404, "/errors/404.html");
    location.setErrorPage(502, "/errors/50x.html");
    location.setErrorPage(503, "/errors/50x.html");        // one file for several statuses

    HttpResponse notFound = ErrorPages::build(404, &location);
    CHECK(notFound.getStatus() == 404);                      // the status does not change
    CHECK(notFound.getBody() == "<h1>Custom 404</h1>\n");   // the file, byte for byte
    CHECK(notFound.serialize().find("Content-Type: text/html\r\n") != std::string::npos);

    CHECK(ErrorPages::build(502, &location).getBody() == "<h1>Custom server error</h1>");
    CHECK(ErrorPages::build(503, &location).getStatus() == 503);
    CHECK(ErrorPages::build(503, &location).getBody() == "<h1>Custom server error</h1>");

    // A status without an error_page keeps the default page.
    CHECK(ErrorPages::build(403, &location).getBody() == defaultPage("403 Forbidden"));
    CHECK(ErrorPages::build(500, &location).getBody() == defaultPage("500 Internal Server Error"));
}

static void testBrokenCustomPages()
{
    LocationConfig location = locationWithRoot();

    // Whatever is wrong with the file, the answer is still the default page: an error page
    // must never fail.
    location.setErrorPage(404, "/errors/missing.html");
    CHECK(ErrorPages::build(404, &location).getBody() == defaultPage("404 Not Found"));

    location.setErrorPage(404, "/errors/folder.html");     // a directory, not a file
    CHECK(ErrorPages::build(404, &location).getBody() == defaultPage("404 Not Found"));

    location.setErrorPage(404, "/no_such_dir/404.html");
    CHECK(ErrorPages::build(404, &location).getBody() == defaultPage("404 Not Found"));

    if (geteuid() != 0)                                    // root can read everything
    {
        location.setErrorPage(404, "/errors/secret.html");
        CHECK(ErrorPages::build(404, &location).getBody() == defaultPage("404 Not Found"));
    }
    CHECK(ErrorPages::build(404, &location).getStatus() == 404);
}

// True when the serialized response has exactly this header line.
static bool hasHeaderLine(const HttpResponse& response, const std::string& line)
{
    return response.serialize().find("\r\n" + line + "\r\n") != std::string::npos;
}

static bool hasNoAllowHeader(const HttpResponse& response)
{
    return response.serialize().find("Allow:") == std::string::npos;
}

static LocationConfig locationAllowing(const std::string& first, const std::string& second = "",
                                       const std::string& third = "")
{
    LocationConfig location;
    std::vector<std::string> methods(1, first);

    if (!second.empty())
        methods.push_back(second);
    if (!third.empty())
        methods.push_back(third);
    location.setAllowedMethods(methods);
    return location;
}

// The 405 answer for a location (a function, because the address of a temporary is not
// allowed).
static HttpResponse build405(const LocationConfig& location)
{
    return ErrorPages::build(405, &location);
}

static void testAllowHeader()
{
    // The methods as the location lists them: nothing is added (GET does not bring HEAD with
    // it), nothing is put in another order.
    CHECK(hasHeaderLine(build405(locationAllowing("GET")), "Allow: GET"));
    CHECK(hasHeaderLine(build405(locationAllowing("GET", "POST", "DELETE")),
                        "Allow: GET, POST, DELETE"));
    CHECK(hasHeaderLine(build405(locationAllowing("POST", "GET")),
                        "Allow: POST, GET"));
    CHECK(hasHeaderLine(build405(locationAllowing("GET", "HEAD", "POST")),
                        "Allow: GET, HEAD, POST"));
    CHECK(hasHeaderLine(build405(locationAllowing("HEAD", "GET")),
                        "Allow: HEAD, GET"));
    CHECK(hasHeaderLine(build405(locationAllowing("POST")), "Allow: POST"));
    CHECK(hasHeaderLine(build405(locationAllowing("POST", "DELETE")),
                        "Allow: POST, DELETE"));
    CHECK(hasHeaderLine(build405(locationAllowing("HEAD")), "Allow: HEAD"));

    // A location without allow_methods is read-only: GET and HEAD.
    const LocationConfig defaults;
    CHECK(hasHeaderLine(ErrorPages::build(405, &defaults), "Allow: GET, HEAD"));
}

static void testAllowOnlyFor405()
{
    const LocationConfig location = locationAllowing("GET");

    CHECK(hasNoAllowHeader(ErrorPages::build(404, &location)));
    CHECK(hasNoAllowHeader(ErrorPages::build(403, &location)));
    CHECK(hasNoAllowHeader(ErrorPages::build(413, &location)));
    // Without a location we cannot know the methods.
    CHECK(hasNoAllowHeader(ErrorPages::build(405, NULL)));
    CHECK(ErrorPages::build(405, NULL).getBody() == defaultPage("405 Method Not Allowed"));
}

static void test405WithCustomPage()
{
    LocationConfig location = locationWithRoot();

    location.setAllowedMethods(std::vector<std::string>(1, "GET"));
    location.setErrorPage(405, "/errors/50x.html");
    HttpResponse response = ErrorPages::build(405, &location);

    CHECK(response.getStatus() == 405);
    CHECK(response.getBody() == "<h1>Custom server error</h1>");
    CHECK(hasHeaderLine(response, "Allow: GET"));
}

int main()
{
    createTestFiles();
    testDefaultPages();
    testLocationWithoutErrorPage();
    testCustomPages();
    testBrokenCustomPages();
    testAllowHeader();
    testAllowOnlyFor405();
    test405WithCustomPage();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
