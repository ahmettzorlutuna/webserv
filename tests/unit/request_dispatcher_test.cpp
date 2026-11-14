// Unit tests for RequestDispatcher. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/request_dispatcher_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/request_dispatcher_test && ./obj/request_dispatcher_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "http/RequestDispatcher.hpp"
#include "utils/FileUtils.hpp"

// The site below is built in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/request_dispatcher_test_tmp";

static std::string inRoot(const std::string& name)
{
    return std::string(ROOT_DIR) + "/" + name;
}

// Whatever the upload tests stored in the "uploads" directory.
static void clearUploads()
{
    std::vector<std::string> names;

    FileUtils::listDirectory(inRoot("uploads"), names);
    for (size_t i = 0; i < names.size(); ++i)
        std::remove(inRoot("uploads/" + names[i]).c_str());
}

static void removeTestFiles()
{
    clearUploads();
    std::remove(inRoot("hello.txt").c_str());
    std::remove(inRoot("victim.txt").c_str());
    std::remove(inRoot("docs/index.html").c_str());
    rmdir(inRoot("docs").c_str());
    rmdir(inRoot("uploads").c_str());
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(inRoot("docs").c_str(), 0755);
    mkdir(inRoot("uploads").c_str(), 0755);
    FileUtils::writeFile(inRoot("hello.txt"), "hello\n");
    FileUtils::writeFile(inRoot("docs/index.html"), "<h1>docs</h1>");
}

// A request for `uri` (without escapes, so that path == uri up to '?').
static HttpRequest makeRequest(const std::string& method, const std::string& uri)
{
    HttpRequest request;
    const std::string::size_type questionPos = uri.find('?');

    request.setMethod(method);
    request.setUri(uri);
    request.setPath(uri.substr(0, questionPos));
    request.setQuery(questionPos == std::string::npos ? "" : uri.substr(questionPos + 1));
    request.setVersion("HTTP/1.1");
    return request;
}

static RouteResult makeRoute(const LocationConfig* location, const std::string& fsPath)
{
    RouteResult route;

    route.location = location;
    route.fsPath = fsPath;
    return route;
}

// A location that allows exactly these methods and serves the test site.
static LocationConfig siteAllowing(const std::string& first, const std::string& second = "",
                                   const std::string& third = "")
{
    LocationConfig location;
    std::vector<std::string> methods(1, first);

    if (!second.empty())
        methods.push_back(second);
    if (!third.empty())
        methods.push_back(third);
    location.setRoot(ROOT_DIR);
    location.setAllowedMethods(methods);
    return location;
}

static DispatchResult dispatchTo(const LocationConfig& location, const std::string& method,
                                 const std::string& uri, const std::string& fsPath)
{
    const RequestDispatcher dispatcher;

    return dispatcher.dispatch(makeRequest(method, uri), makeRoute(&location, fsPath),
                               ConnectionInfo());
}

static bool hasHeaderLine(const HttpResponse& response, const std::string& line)
{
    return response.serialize().find("\r\n" + line + "\r\n") != std::string::npos;
}

// makeError() is only a front door to ErrorPages: both must give the same answer.
static void testMakeErrorUsesErrorPages()
{
    const RequestDispatcher dispatcher;
    LocationConfig location;

    location.setAllowedMethods(std::vector<std::string>(1, "GET"));

    const HttpResponse withoutLocation = dispatcher.makeError(404, NULL);
    CHECK(withoutLocation.getStatus() == 404);
    CHECK(withoutLocation.getBody() == ErrorPages::build(404, NULL).getBody());
    CHECK(withoutLocation.serialize().find("Content-Type: text/html\r\n") != std::string::npos);

    const HttpResponse notAllowed = dispatcher.makeError(405, &location);
    CHECK(notAllowed.getStatus() == 405);
    CHECK(notAllowed.serialize().find("\r\nAllow: GET, HEAD\r\n") != std::string::npos);
    CHECK(notAllowed.getBody() == ErrorPages::build(405, &location).getBody());
}

static void testGetServesTheStaticSite()
{
    const LocationConfig location = siteAllowing("GET");

    const DispatchResult file = dispatchTo(location, "GET", "/hello.txt", inRoot("hello.txt"));
    CHECK(!file.startCgi);
    CHECK(file.response.getStatus() == 200);
    CHECK(file.response.getBody() == "hello\n");
    CHECK(!file.response.isHeadOnly());

    CHECK(dispatchTo(location, "GET", "/nope.txt", inRoot("nope.txt")).response.getStatus() == 404);
    CHECK(dispatchTo(location, "GET", "/docs", inRoot("docs")).response.getStatus() == 301);
    CHECK(dispatchTo(location, "GET", "/docs/", inRoot("docs/")).response.getBody()
          == "<h1>docs</h1>");
}

static void testHeadIsAGetWithoutBody()
{
    const LocationConfig location = siteAllowing("GET");   // GET brings HEAD with it

    const DispatchResult file = dispatchTo(location, "HEAD", "/hello.txt", inRoot("hello.txt"));
    CHECK(file.response.getStatus() == 200);
    CHECK(file.response.isHeadOnly());
    CHECK(hasHeaderLine(file.response, "Content-Length: 6"));        // the size it would have
    CHECK(file.response.serialize().find("hello") == std::string::npos);

    // The same for every kind of answer: an error, a redirect, a 405.
    CHECK(dispatchTo(location, "HEAD", "/nope.txt", inRoot("nope.txt")).response.isHeadOnly());
    CHECK(dispatchTo(location, "HEAD", "/nope.txt", inRoot("nope.txt")).response.getStatus() == 404);
    CHECK(dispatchTo(location, "HEAD", "/docs", inRoot("docs")).response.isHeadOnly());
    CHECK(dispatchTo(location, "HEAD", "/docs", inRoot("docs")).response.getStatus() == 301);

    const LocationConfig postOnly = siteAllowing("POST");
    const DispatchResult refused = dispatchTo(postOnly, "HEAD", "/hello.txt", inRoot("hello.txt"));
    CHECK(refused.response.getStatus() == 405);
    CHECK(refused.response.isHeadOnly());
}

static void testMethodsThatAreNotAllowed()
{
    const LocationConfig location = siteAllowing("GET");

    const DispatchResult post = dispatchTo(location, "POST", "/hello.txt", inRoot("hello.txt"));
    CHECK(post.response.getStatus() == 405);
    CHECK(hasHeaderLine(post.response, "Allow: GET, HEAD"));
    CHECK(!post.startCgi);

    CHECK(dispatchTo(location, "DELETE", "/hello.txt", inRoot("hello.txt")).response.getStatus()
          == 405);
    // A GET to a location that only takes POST is refused too.
    const LocationConfig postOnly = siteAllowing("POST");
    const DispatchResult get = dispatchTo(postOnly, "GET", "/hello.txt", inRoot("hello.txt"));
    CHECK(get.response.getStatus() == 405);
    CHECK(hasHeaderLine(get.response, "Allow: POST"));
}

// A location that takes uploads: it lives at /up and stores into the "uploads" directory.
static LocationConfig uploadSite()
{
    LocationConfig location = siteAllowing("GET", "POST", "DELETE");

    location.setPath("/up");
    location.setUploadStore(inRoot("uploads"));
    return location;
}

static DispatchResult dispatchPost(const LocationConfig& location, const std::string& uri,
                                   const std::string& body, const std::string& contentType)
{
    const RequestDispatcher dispatcher;
    HttpRequest request = makeRequest("POST", uri);

    request.setHeader("Content-Type", contentType);
    request.setBody(body);
    return dispatcher.dispatch(request, makeRoute(&location, inRoot("uploads")), ConnectionInfo());
}

static void testPostStoresAnUpload()
{
    clearUploads();
    const LocationConfig location = uploadSite();

    const DispatchResult raw = dispatchPost(location, "/up/notes.txt", "hello", "text/plain");
    CHECK(!raw.startCgi);
    CHECK(raw.response.getStatus() == 201);
    CHECK(hasHeaderLine(raw.response, "Location: /up/notes.txt"));
    std::string stored;
    CHECK(FileUtils::readFile(inRoot("uploads/notes.txt"), stored) && stored == "hello");

    const std::string form = "--XYZ\r\nContent-Disposition: form-data; name=\"f\"; filename=\"a.png\""
                             "\r\nContent-Type: image/png\r\n\r\nPNG\r\n--XYZ--\r\n";
    const DispatchResult multipart = dispatchPost(location, "/up", form,
                                                  "multipart/form-data; boundary=XYZ");
    CHECK(multipart.response.getStatus() == 201);
    CHECK(FileUtils::readFile(inRoot("uploads/a.png"), stored) && stored == "PNG");
    clearUploads();
}

static void testPostWithoutAnUploadStoreIsRefused()
{
    clearUploads();
    const LocationConfig location = siteAllowing("GET", "POST");        // no upload_store

    const DispatchResult result = dispatchPost(location, "/x.txt", "data", "text/plain");
    CHECK(result.response.getStatus() == 405);
    CHECK(result.response.serialize().find("Allow:") == std::string::npos);
}

static void testOnlyPostReachesTheUploadHandler()
{
    clearUploads();
    const LocationConfig location = uploadSite();

    // HEAD and GET are answered from the store as files; nothing is created by them.
    CHECK(dispatchTo(location, "HEAD", "/up/new.txt", inRoot("uploads/new.txt"))
              .response.getStatus() == 404);
    CHECK(dispatchTo(location, "GET", "/up/new.txt", inRoot("uploads/new.txt"))
              .response.getStatus() == 404);
    // A POST that the location does not allow never gets to the handler.
    const LocationConfig getOnly = siteAllowing("GET");
    CHECK(dispatchPost(getOnly, "/up/x.txt", "data", "text/plain").response.getStatus() == 405);
    std::vector<std::string> names;
    FileUtils::listDirectory(inRoot("uploads"), names);
    CHECK(names.empty());
}

static void testDeleteRemovesAFile()
{
    const LocationConfig location = siteAllowing("GET", "POST", "DELETE");
    FileUtils::writeFile(inRoot("victim.txt"), "bye");

    const DispatchResult removed =
        dispatchTo(location, "DELETE", "/victim.txt", inRoot("victim.txt"));
    CHECK(removed.response.getStatus() == 204);
    CHECK(removed.response.getBody().empty());
    CHECK(!removed.startCgi);
    CHECK(!FileUtils::exists(inRoot("victim.txt")));
    CHECK(dispatchTo(location, "DELETE", "/victim.txt", inRoot("victim.txt")).response.getStatus()
          == 404);
    CHECK(dispatchTo(location, "DELETE", "/docs", inRoot("docs")).response.getStatus() == 403);
    CHECK(FileUtils::isDirectory(inRoot("docs")));
}

static void testDeleteNeedsThePermissionOfTheLocation()
{
    const LocationConfig location = siteAllowing("GET", "POST");        // no DELETE
    const DispatchResult refused =
        dispatchTo(location, "DELETE", "/hello.txt", inRoot("hello.txt"));

    CHECK(refused.response.getStatus() == 405);
    CHECK(hasHeaderLine(refused.response, "Allow: GET, HEAD, POST"));
    CHECK(FileUtils::exists(inRoot("hello.txt")));                       // nothing was removed
}

static void testRedirects()
{
    LocationConfig moved = siteAllowing("GET");
    moved.setReturn(301, "/");

    const DispatchResult same = dispatchTo(moved, "GET", "/old-page", inRoot("old-page"));
    CHECK(same.response.getStatus() == 301);
    CHECK(hasHeaderLine(same.response, "Location: /"));
    CHECK(same.response.getBody().find("301 Moved Permanently") != std::string::npos);
    CHECK(!same.startCgi);

    // The redirect comes before the method check, and before the file system is asked.
    CHECK(dispatchTo(moved, "POST", "/old-page", inRoot("old-page")).response.getStatus() == 301);
    CHECK(dispatchTo(moved, "GET", "/hello.txt", inRoot("hello.txt")).response.getStatus() == 301);

    LocationConfig elsewhere = siteAllowing("GET");
    elsewhere.setReturn(302, "http://example.com/x?a=1");
    const DispatchResult found = dispatchTo(elsewhere, "GET", "/go", inRoot("go"));
    CHECK(found.response.getStatus() == 302);
    CHECK(hasHeaderLine(found.response, "Location: http://example.com/x?a=1"));
    CHECK(found.response.getBody().find("302 Found") != std::string::npos);
}

static void testMissingLocationIsAnInternalError()
{
    const RequestDispatcher dispatcher;
    const DispatchResult result = dispatcher.dispatch(makeRequest("GET", "/x"),
                                                      makeRoute(NULL, inRoot("hello.txt")),
                                                      ConnectionInfo());

    CHECK(result.response.getStatus() == 500);
    CHECK(!result.startCgi);
}

static void testFromCgiOutputTurnsTheScriptOutputIntoAnAnswer()
{
    const RequestDispatcher dispatcher;

    const HttpResponse good =
        dispatcher.fromCgiOutput("Status: 201 Created\nContent-Type: text/plain\n\nmade\n");
    CHECK(good.getStatus() == 201);
    CHECK(good.getBody() == "made\n");
    CHECK(hasHeaderLine(good, "Content-Type: text/plain"));

    // Output that is no answer (a crashed or silent script) is a 502 with our own page.
    const HttpResponse silent = dispatcher.fromCgiOutput("");
    CHECK(silent.getStatus() == 502);
    CHECK(silent.getBody() == ErrorPages::build(502, NULL).getBody());
    CHECK(dispatcher.fromCgiOutput("Traceback (most recent call last):\n  boom\n")
              .getStatus() == 502);                  // a Python error: no header block
}

int main()
{
    createTestFiles();
    testFromCgiOutputTurnsTheScriptOutputIntoAnAnswer();
    testMakeErrorUsesErrorPages();
    testGetServesTheStaticSite();
    testHeadIsAGetWithoutBody();
    testMethodsThatAreNotAllowed();
    testPostStoresAnUpload();
    testPostWithoutAnUploadStoreIsRefused();
    testOnlyPostReachesTheUploadHandler();
    testDeleteRemovesAFile();
    testDeleteNeedsThePermissionOfTheLocation();
    testRedirects();
    testMissingLocationIsAnInternalError();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
