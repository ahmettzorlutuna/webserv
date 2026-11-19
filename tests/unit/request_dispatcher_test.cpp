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
    chmod(inRoot("cgi/secret.py").c_str(), 0644);
    std::remove(inRoot("cgi/secret.py").c_str());
    std::remove(inRoot("cgi/hello.py").c_str());
    rmdir(inRoot("cgi/folder.py").c_str());
    rmdir(inRoot("cgi").c_str());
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
    mkdir(inRoot("cgi").c_str(), 0755);
    mkdir(inRoot("cgi/folder.py").c_str(), 0755);
    FileUtils::writeFile(inRoot("cgi/hello.py"), "print('hi')\n");
    FileUtils::writeFile(inRoot("cgi/secret.py"), "print('no')\n");
    chmod(inRoot("cgi/secret.py").c_str(), 0000);               // nobody can read it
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
    CHECK(notAllowed.serialize().find("\r\nAllow: GET\r\n") != std::string::npos);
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
    const LocationConfig location = siteAllowing("GET", "HEAD");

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

// HEAD is a method like the others: a location that lists only GET refuses it (nginx would
// answer it; the 42 tester asks for this 405), and a location may list HEAD without GET.
static void testHeadHasToBeListed()
{
    const LocationConfig getOnly = siteAllowing("GET");
    const DispatchResult refused = dispatchTo(getOnly, "HEAD", "/hello.txt", inRoot("hello.txt"));
    CHECK(refused.response.getStatus() == 405);
    CHECK(refused.response.isHeadOnly());
    CHECK(hasHeaderLine(refused.response, "Allow: GET"));
    CHECK(dispatchTo(getOnly, "GET", "/hello.txt", inRoot("hello.txt")).response.getStatus() == 200);

    const LocationConfig headOnly = siteAllowing("HEAD");
    CHECK(dispatchTo(headOnly, "HEAD", "/hello.txt", inRoot("hello.txt")).response.getStatus() == 200);
    const DispatchResult get = dispatchTo(headOnly, "GET", "/hello.txt", inRoot("hello.txt"));
    CHECK(get.response.getStatus() == 405);
    CHECK(hasHeaderLine(get.response, "Allow: HEAD"));

    // Without allow_methods a location is read-only: GET and HEAD, nothing else.
    LocationConfig defaults;
    defaults.setRoot(ROOT_DIR);
    CHECK(dispatchTo(defaults, "GET", "/hello.txt", inRoot("hello.txt")).response.getStatus() == 200);
    CHECK(dispatchTo(defaults, "HEAD", "/hello.txt", inRoot("hello.txt")).response.getStatus() == 200);
    const DispatchResult post = dispatchTo(defaults, "POST", "/hello.txt", inRoot("hello.txt"));
    CHECK(post.response.getStatus() == 405);
    CHECK(hasHeaderLine(post.response, "Allow: GET, HEAD"));
}

static void testMethodsThatAreNotAllowed()
{
    const LocationConfig location = siteAllowing("GET");

    const DispatchResult post = dispatchTo(location, "POST", "/hello.txt", inRoot("hello.txt"));
    CHECK(post.response.getStatus() == 405);
    CHECK(hasHeaderLine(post.response, "Allow: GET"));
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

    // GET is answered from the store as a file; nothing is created by it.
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
    CHECK(hasHeaderLine(refused.response, "Allow: GET, POST"));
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

// A location where ".py" runs with python3 and ".sh" with sh.
static LocationConfig cgiLocation(const std::string& first, const std::string& second = "")
{
    LocationConfig location = siteAllowing(first, second);

    location.setCgiInterpreter(".py", "/usr/bin/python3");
    location.setCgiInterpreter(".sh", "/bin/sh");
    return location;
}

static DispatchResult dispatchCgi(const LocationConfig& location, const std::string& method,
                                  const std::string& uri, const std::string& fsPath,
                                  const std::string& body = "")
{
    const RequestDispatcher dispatcher;
    HttpRequest request = makeRequest(method, uri);
    ConnectionInfo connection;

    request.setBody(body);
    connection.remoteAddress = "10.1.2.3";
    connection.serverPort = 8080;
    return dispatcher.dispatch(request, makeRoute(&location, fsPath), connection);
}

static bool hasEnv(const CgiRequest& cgi, const std::string& entry)
{
    for (size_t i = 0; i < cgi.env.size(); ++i)
    {
        if (cgi.env[i] == entry)
            return true;
    }
    return false;
}

static void testAScriptIsHandedToTheCore()
{
    const LocationConfig location = cgiLocation("GET", "POST");
    const DispatchResult get =
        dispatchCgi(location, "GET", "/cgi/hello.py?name=ali", inRoot("cgi/hello.py"));

    CHECK(get.startCgi);
    CHECK(get.cgi.interpreter == "/usr/bin/python3");
    CHECK(get.cgi.scriptName == "hello.py");
    CHECK(get.cgi.workingDir == inRoot("cgi"));
    CHECK(hasEnv(get.cgi, "REQUEST_METHOD=GET"));
    CHECK(hasEnv(get.cgi, "QUERY_STRING=name=ali"));
    CHECK(hasEnv(get.cgi, "REMOTE_ADDR=10.1.2.3"));             // the connection reaches the script
    CHECK(hasEnv(get.cgi, "SERVER_PORT=8080"));

    const DispatchResult post =
        dispatchCgi(location, "POST", "/cgi/hello.py", inRoot("cgi/hello.py"), "a=1");
    CHECK(post.startCgi);
    CHECK(hasEnv(post.cgi, "CONTENT_LENGTH=3"));                // the body stays in the request

    // HEAD runs the script too, where it is allowed; the core removes the body of its answer.
    CHECK(dispatchCgi(cgiLocation("GET", "HEAD"), "HEAD", "/cgi/hello.py", inRoot("cgi/hello.py"))
              .startCgi);
    const DispatchResult head = dispatchCgi(location, "HEAD", "/cgi/hello.py", inRoot("cgi/hello.py"));
    CHECK(!head.startCgi);
    CHECK(head.response.getStatus() == 405);
}

static void testTheInterpreterDependsOnTheExtension()
{
    const LocationConfig location = cgiLocation("GET");

    CHECK(dispatchCgi(location, "GET", "/cgi/x.sh", inRoot("cgi/hello.py")).cgi.interpreter
          == "/usr/bin/python3");           // the file is hello.py, whatever the URL says
    FileUtils::writeFile(inRoot("cgi/run.sh"), "echo hi\n");
    const DispatchResult shell = dispatchCgi(location, "GET", "/cgi/run.sh", inRoot("cgi/run.sh"));
    CHECK(shell.startCgi);
    CHECK(shell.cgi.interpreter == "/bin/sh");
    CHECK(shell.cgi.scriptName == "run.sh");
    std::remove(inRoot("cgi/run.sh").c_str());
}

static void testOtherFilesAreStillServedAsFiles()
{
    const LocationConfig location = cgiLocation("GET");
    const DispatchResult text = dispatchCgi(location, "GET", "/hello.txt", inRoot("hello.txt"));

    CHECK(!text.startCgi);                                      // ".txt" has no interpreter
    CHECK(text.response.getStatus() == 200);
    CHECK(text.response.getBody() == "hello\n");
    CHECK(!dispatchCgi(location, "GET", "/docs", inRoot("docs")).startCgi);
}

// The program is asked even for a script that does not exist: it may answer for any path,
// like the CGI program of the 42 tester, which is posted to "youpla.bla" and has no such
// file. What the program says then decides (see the fromCgiOutput() test below).
static void testAMissingScriptIsStillHandedToItsProgram()
{
    const LocationConfig location = cgiLocation("GET", "POST");

    const DispatchResult missing =
        dispatchCgi(location, "POST", "/cgi/no.py?x=1", inRoot("cgi/no.py"), "body");
    CHECK(missing.startCgi);
    CHECK(missing.cgi.interpreter == "/usr/bin/python3");
    CHECK(missing.cgi.scriptName == "no.py");
    CHECK(missing.cgi.workingDir == inRoot("cgi"));
    CHECK(hasEnv(missing.cgi, "CONTENT_LENGTH=4"));
    CHECK(hasEnv(missing.cgi, "PATH_INFO=/cgi/no.py"));
    CHECK(hasEnv(missing.cgi, "REQUEST_URI=/cgi/no.py?x=1"));

    // The program runs in the directory of the script: without that directory nothing can
    // run, so the answer is known at once.
    const DispatchResult noDirectory =
        dispatchCgi(location, "GET", "/cgi/nowhere/no.py", inRoot("cgi/nowhere/no.py"));
    CHECK(!noDirectory.startCgi);
    CHECK(noDirectory.response.getStatus() == 404);
    // A file is no directory either.
    const DispatchResult underAFile =
        dispatchCgi(location, "GET", "/hello.txt/no.py", inRoot("hello.txt/no.py"));
    CHECK(!underAFile.startCgi);
    CHECK(underAFile.response.getStatus() == 404);
}

static void testAScriptThatCannotRunIsAnError()
{
    const LocationConfig location = cgiLocation("GET");

    // A directory that happens to be called "folder.py" is not a script.
    const DispatchResult folder =
        dispatchCgi(location, "GET", "/cgi/folder.py", inRoot("cgi/folder.py"));
    CHECK(!folder.startCgi);
    CHECK(folder.response.getStatus() == 404);

    const DispatchResult secret =
        dispatchCgi(location, "GET", "/cgi/secret.py", inRoot("cgi/secret.py"));
    CHECK(!secret.startCgi);
    CHECK(secret.response.getStatus() == 403);
}

static void testRedirectsAndMethodRulesComeBeforeTheScript()
{
    const LocationConfig getOnly = cgiLocation("GET");
    const DispatchResult refused =
        dispatchCgi(getOnly, "POST", "/cgi/hello.py", inRoot("cgi/hello.py"), "x");
    CHECK(!refused.startCgi);
    CHECK(refused.response.getStatus() == 405);

    LocationConfig moved = cgiLocation("GET");
    moved.setReturn(301, "/elsewhere");
    const DispatchResult redirected =
        dispatchCgi(moved, "GET", "/cgi/hello.py", inRoot("cgi/hello.py"));
    CHECK(!redirected.startCgi);
    CHECK(redirected.response.getStatus() == 301);
}

// fromCgiOutput() for an output given as text: the dispatcher takes the body out of the
// string it gets, so it gets its own one.
static HttpResponse answerFor(const std::string& output, const RouteResult& route)
{
    const RequestDispatcher dispatcher;
    std::string             raw = output;

    return dispatcher.fromCgiOutput(raw, route);
}

static void testFromCgiOutputTurnsTheScriptOutputIntoAnAnswer()
{
    const RouteResult script = makeRoute(NULL, inRoot("cgi/hello.py"));

    const HttpResponse good =
        answerFor("Status: 201 Created\nContent-Type: text/plain\n\nmade\n", script);
    CHECK(good.getStatus() == 201);
    CHECK(good.getBody() == "made\n");
    CHECK(hasHeaderLine(good, "Content-Type: text/plain"));

    // Output that is no answer (a crashed or silent script) is a 502 with our own page.
    const HttpResponse silent = answerFor("", script);
    CHECK(silent.getStatus() == 502);
    CHECK(silent.getBody() == ErrorPages::build(502, NULL).getBody());
    CHECK(answerFor("Traceback (most recent call last):\n  boom\n", script).getStatus()
          == 502);                                   // a Python error: no header block

    // The body is moved into the answer: the output gives its memory away, nothing is copied.
    const RequestDispatcher dispatcher;
    const std::string       body(1000000, 'x');
    std::string             output = "Content-Type: text/plain\n\n" + body;
    const char* const       memory = output.data();
    const HttpResponse      big = dispatcher.fromCgiOutput(output, script);
    CHECK(big.getBody() == body);
    CHECK(big.getBody().data() == memory);
}

// The program was run for a script that does not exist. An answer of the program is the
// answer; without one the script was simply not found (python3 prints "can't open file" on
// its stderr and nothing on its stdout).
static void testFromCgiOutputForAScriptThatDoesNotExist()
{
    LocationConfig location = cgiLocation("GET");
    FileUtils::writeFile(inRoot("hello.txt"), "hello\n");
    location.setErrorPage(404, "/hello.txt");                   // any file shows which page it is
    const RouteResult missing = makeRoute(&location, inRoot("cgi/no.py"));

    const HttpResponse answered =
        answerFor("Status: 200 OK\r\nContent-Type: text/html\r\n\r\nUPPER", missing);
    CHECK(answered.getStatus() == 200);
    CHECK(answered.getBody() == "UPPER");

    const HttpResponse silent = answerFor("", missing);
    CHECK(silent.getStatus() == 404);
    CHECK(silent.getBody() == "hello\n");                       // the error_page of the location
    CHECK(answerFor("no header block", missing).getStatus() == 404);
    CHECK(answerFor("", makeRoute(NULL, inRoot("cgi/no.py"))).getBody()
          == ErrorPages::build(404, NULL).getBody());
}

int main()
{
    createTestFiles();
    testAScriptIsHandedToTheCore();
    testTheInterpreterDependsOnTheExtension();
    testOtherFilesAreStillServedAsFiles();
    testAMissingScriptIsStillHandedToItsProgram();
    testAScriptThatCannotRunIsAnError();
    testRedirectsAndMethodRulesComeBeforeTheScript();
    testFromCgiOutputTurnsTheScriptOutputIntoAnAnswer();
    testFromCgiOutputForAScriptThatDoesNotExist();
    testMakeErrorUsesErrorPages();
    testGetServesTheStaticSite();
    testHeadIsAGetWithoutBody();
    testHeadHasToBeListed();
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
