// Unit tests for StaticFileHandler. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/static_file_handler_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/static_file_handler_test && ./obj/static_file_handler_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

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

// Every file the tests create, so that removing them is one loop.
static const char* const TEST_FILES[] =
{
    "errors/404.html", "errors/403.html", "hello.txt", "page.html", "UPPER.HTML",
    "image.png", "empty.txt", "noextension", "secret.txt", "index.html",
    "docs/index.html", "htm_only/index.htm", "both/index.html", "both/index.htm",
    "locked/index.html"
};

// Every directory, the deepest first, so that removing them is one loop too.
static const char* const TEST_DIRS[] =
{
    "index_dir/index.html", "index_dir", "docs", "plain", "htm_only", "both", "my dir",
    "locked", "listing/sub", "listing", "emptydir", "noaccess", "errors"
};

// The names in the directory listing test. They are odd on purpose: each one needs one of the
// two protections (HTML escaping in the text, %XX in the address). The one with "\xc3\xbc" is
// the Turkish word for "day": a letter outside ASCII, two bytes in UTF-8.
static const char* const LISTING_FILES[] =
{
    "a.txt", "b.txt", ".hidden", "hash#.txt", "q?.txt", "space name.txt", "weird <&\".txt",
    "g\xc3\xbcn.txt"
};

// Every byte value, including '\0', "\r\n" and bytes above 127.
static std::string binarySample()
{
    std::string sample;

    for (int byte = 0; byte < 256; ++byte)
        sample += static_cast<char>(byte);
    return sample;
}

static void removeTestFiles()
{
    for (size_t i = 0; i < sizeof(TEST_FILES) / sizeof(TEST_FILES[0]); ++i)
        std::remove(inRoot(TEST_FILES[i]).c_str());
    for (size_t i = 0; i < sizeof(LISTING_FILES) / sizeof(LISTING_FILES[0]); ++i)
        std::remove(inRoot(std::string("listing/") + LISTING_FILES[i]).c_str());
    for (size_t i = 0; i < sizeof(TEST_DIRS) / sizeof(TEST_DIRS[0]); ++i)
        rmdir(inRoot(TEST_DIRS[i]).c_str());
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    for (size_t i = sizeof(TEST_DIRS) / sizeof(TEST_DIRS[0]); i > 0; --i)    // the outer one first
        mkdir(inRoot(TEST_DIRS[i - 1]).c_str(), 0755);
    FileUtils::writeFile(inRoot("errors/404.html"), "<h1>Custom 404</h1>\n");
    FileUtils::writeFile(inRoot("index.html"), "<h1>root</h1>");
    FileUtils::writeFile(inRoot("docs/index.html"), "<h1>docs</h1>");
    FileUtils::writeFile(inRoot("htm_only/index.htm"), "<h1>htm</h1>");
    FileUtils::writeFile(inRoot("both/index.html"), "<h1>html wins</h1>");
    FileUtils::writeFile(inRoot("both/index.htm"), "<h1>htm loses</h1>");
    FileUtils::writeFile(inRoot("locked/index.html"), "locked content");
    chmod(inRoot("locked/index.html").c_str(), 0000);
    for (size_t i = 0; i < sizeof(LISTING_FILES) / sizeof(LISTING_FILES[0]); ++i)
        FileUtils::writeFile(inRoot(std::string("listing/") + LISTING_FILES[i]), "x");
    chmod(inRoot("noaccess").c_str(), 0000);
    FileUtils::writeFile(inRoot("errors/403.html"), "<h1>Custom 403</h1>\n");
    FileUtils::writeFile(inRoot("hello.txt"), "hello\n");
    FileUtils::writeFile(inRoot("page.html"), "<html><body>Hi</body></html>\n");
    FileUtils::writeFile(inRoot("UPPER.HTML"), "<p>upper</p>");
    FileUtils::writeFile(inRoot("image.png"), binarySample());
    FileUtils::writeFile(inRoot("empty.txt"), "");
    FileUtils::writeFile(inRoot("noextension"), "data");
    FileUtils::writeFile(inRoot("secret.txt"), "secret");
    chmod(inRoot("secret.txt").c_str(), 0000);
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

// True when the serialized response has exactly this header line.
static bool hasHeaderLine(const HttpResponse& response, const std::string& line)
{
    return response.serialize().find("\r\n" + line + "\r\n") != std::string::npos;
}

// Asks the handler for the file `name` of the test site, with a location that has error pages.
static HttpResponse getFile(const std::string& name)
{
    LocationConfig location;
    const StaticFileHandler handler;

    location.setRoot(ROOT_DIR);
    location.setErrorPage(403, "/errors/403.html");
    location.setErrorPage(404, "/errors/404.html");
    return handler.handle(makeRequest("/" + name), makeRoute(location, inRoot(name)));
}

static void testServesAFile()
{
    const HttpResponse text = getFile("hello.txt");

    CHECK(text.getStatus() == 200);
    CHECK(text.getBody() == "hello\n");
    CHECK(hasHeaderLine(text, "Content-Type: text/plain"));
    CHECK(hasHeaderLine(text, "Content-Length: 6"));

    const HttpResponse page = getFile("page.html");
    CHECK(page.getStatus() == 200);
    CHECK(page.getBody() == "<html><body>Hi</body></html>\n");
    CHECK(hasHeaderLine(page, "Content-Type: text/html"));
}

static void testContentTypeComesFromTheExtension()
{
    CHECK(hasHeaderLine(getFile("UPPER.HTML"), "Content-Type: text/html"));          // letter case
    CHECK(hasHeaderLine(getFile("image.png"), "Content-Type: image/png"));
    CHECK(hasHeaderLine(getFile("noextension"), "Content-Type: application/octet-stream"));
}

static void testBinaryAndEmptyFiles()
{
    const HttpResponse image = getFile("image.png");

    CHECK(image.getStatus() == 200);
    CHECK(image.getBody() == binarySample());                       // not a byte lost or changed
    CHECK(hasHeaderLine(image, "Content-Length: 256"));

    const HttpResponse empty = getFile("empty.txt");
    CHECK(empty.getStatus() == 200);                                // an empty file is not an error
    CHECK(empty.getBody() == "");
    CHECK(hasHeaderLine(empty, "Content-Length: 0"));
}

static void testUnreadableFileGives403()
{
    if (geteuid() == 0)                                             // root can read everything
        return;
    const HttpResponse response = getFile("secret.txt");

    CHECK(response.getStatus() == 403);
    CHECK(response.getBody() == "<h1>Custom 403</h1>\n");
    CHECK(response.getBody().find("secret") == std::string::npos);  // the content never leaks
}

// A GET for a directory. `uri` is the raw request target, `decodedPath` what the parser made
// of it, `fsPath` what the Router made of that. The location knows index.html and index.htm.
static HttpResponse getDirectory(const std::string& uri, const std::string& decodedPath,
                                 const std::string& fsPath, bool autoindex = false)
{
    LocationConfig location;
    std::vector<std::string> indexFiles;
    const StaticFileHandler handler;
    HttpRequest request = makeRequest(uri);

    indexFiles.push_back("index.html");
    indexFiles.push_back("index.htm");
    location.setRoot(ROOT_DIR);
    location.setIndexFiles(indexFiles);
    location.setAutoindex(autoindex);
    location.setErrorPage(403, "/errors/403.html");
    location.setErrorPage(404, "/errors/404.html");
    request.setPath(decodedPath);
    return handler.handle(request, makeRoute(location, fsPath));
}

static void testDirectoryWithoutSlashRedirects()
{
    const HttpResponse response = getDirectory("/docs", "/docs", inRoot("docs"));

    CHECK(response.getStatus() == 301);
    CHECK(hasHeaderLine(response, "Location: /docs/"));
    CHECK(hasHeaderLine(response, "Content-Type: text/html"));
    CHECK(response.getBody().find("301 Moved Permanently") != std::string::npos);

    // The Location keeps the raw form: "%20" stays "%20" ...
    CHECK(hasHeaderLine(getDirectory("/my%20dir", "/my dir", inRoot("my dir")),
                        "Location: /my%20dir/"));
    // ... and the query string comes along untouched.
    CHECK(hasHeaderLine(getDirectory("/docs?x=1&y=%20", "/docs", inRoot("docs")),
                        "Location: /docs/?x=1&y=%20"));
    CHECK(getDirectory("/docs?x=1", "/docs", inRoot("docs")).getStatus() == 301);

    // The Location starts with one slash, however many the request had: a browser reads
    // "//docs/" as the host "docs", and would leave the site.
    CHECK(hasHeaderLine(getDirectory("//docs", "/docs", inRoot("docs")), "Location: /docs/"));
    CHECK(hasHeaderLine(getDirectory("///docs?x=1", "/docs", inRoot("docs")), "Location: /docs/?x=1"));
    CHECK(hasHeaderLine(getDirectory("//my%20dir", "/my dir", inRoot("my dir")), "Location: /my%20dir/"));
    CHECK(hasHeaderLine(getDirectory("/docs//sub", "/docs/sub", inRoot("docs")), "Location: /docs//sub/"));
}

static void testDirectoryServesItsIndexFile()
{
    const HttpResponse docs = getDirectory("/docs/", "/docs/", inRoot("docs/"));

    CHECK(docs.getStatus() == 200);
    CHECK(docs.getBody() == "<h1>docs</h1>");
    CHECK(hasHeaderLine(docs, "Content-Type: text/html"));

    // A path with or without the final slash finds the same index file.
    CHECK(getDirectory("/docs/", "/docs/", inRoot("docs")).getBody() == "<h1>docs</h1>");
    // The root of the site.
    CHECK(getDirectory("/", "/", std::string(ROOT_DIR) + "/").getBody() == "<h1>root</h1>");
    // Only index.htm exists: the second name of the list is tried.
    CHECK(getDirectory("/htm_only/", "/htm_only/", inRoot("htm_only/")).getBody() == "<h1>htm</h1>");
    // Both exist: the first name of the list wins.
    CHECK(getDirectory("/both/", "/both/", inRoot("both/")).getBody() == "<h1>html wins</h1>");
}

// No index file and no listing: the directory has nothing to show, which is a 404 (the 42
// tester asks for it; nginx would say 403).
static void testDirectoryWithoutIndexFileIs404()
{
    HttpResponse plain = getDirectory("/plain/", "/plain/", inRoot("plain/"));

    CHECK(plain.getStatus() == 404);
    CHECK(plain.getBody() == "<h1>Custom 404</h1>\n");
    // Without the final slash the redirect still comes first.
    CHECK(getDirectory("/plain", "/plain", inRoot("plain")).getStatus() == 301);

    // "index.html" exists, but it is a directory, not a file.
    CHECK(getDirectory("/index_dir/", "/index_dir/", inRoot("index_dir/")).getStatus() == 404);

    // An index file that exists but cannot be read is still forbidden, like any other file.
    if (geteuid() != 0)                                             // root can read everything
    {
        HttpResponse locked = getDirectory("/locked/", "/locked/", inRoot("locked/"));
        CHECK(locked.getStatus() == 403);
        CHECK(locked.getBody().find("locked content") == std::string::npos);
    }
}

// True when every snippet is in `text`, one after the other in the given order.
static bool appearInOrder(const std::string& text, const std::vector<std::string>& snippets)
{
    std::string::size_type pos = 0;

    for (size_t i = 0; i < snippets.size(); ++i)
    {
        pos = text.find(snippets[i], pos);
        if (pos == std::string::npos)
            return false;
        pos += snippets[i].size();
    }
    return true;
}

static void testListingShowsTheEntries()
{
    const HttpResponse response = getDirectory("/listing/", "/listing/", inRoot("listing/"), true);
    const std::string& page = response.getBody();
    std::vector<std::string> expected;

    CHECK(response.getStatus() == 200);
    // The names are written as the file system has them, in UTF-8, and the answer says so: a
    // browser that has to guess shows two wrong letters for each letter outside ASCII.
    CHECK(response.serialize().find("\r\nContent-Type: text/html; charset=utf-8\r\n")
          != std::string::npos);
    CHECK(page.find("<title>Index of /listing/</title>") != std::string::npos);
    CHECK(page.find("<h1>Index of /listing/</h1>") != std::string::npos);

    // The parent link first, then the names in sorted order; a directory ends with a slash.
    expected.push_back("<a href=\"../\">../</a>");
    expected.push_back("<a href=\"a.txt\">a.txt</a>");
    expected.push_back("<a href=\"b.txt\">b.txt</a>");
    expected.push_back("<a href=\"g%C3%BCn.txt\">g\xc3\xbcn.txt</a>");
    expected.push_back("<a href=\"hash%23.txt\">hash#.txt</a>");
    expected.push_back("<a href=\"q%3F.txt\">q?.txt</a>");
    expected.push_back("<a href=\"space%20name.txt\">space name.txt</a>");
    expected.push_back("<a href=\"sub/\">sub/</a>");
    CHECK(appearInOrder(page, expected));
    CHECK(page.find(".hidden") == std::string::npos);               // dot files stay hidden
}

static void testListingProtectsTheNames()
{
    const std::string page = getDirectory("/listing/", "/listing/", inRoot("listing/"), true)
                                  .getBody();

    // The odd file name  weird <&".txt  is escaped for the text and encoded for the address.
    CHECK(page.find("<a href=\"weird%20%3C%26%22.txt\">weird &lt;&amp;&quot;.txt</a>")
          != std::string::npos);
    CHECK(page.find("weird <") == std::string::npos);               // never raw in the page

    // The path in the title comes from the request, so it is escaped too.
    const std::string title = getDirectory("/%3Cb%3E/", "/<b>/", inRoot("listing/"), true)
                                   .getBody();
    CHECK(title.find("<title>Index of /&lt;b&gt;/</title>") != std::string::npos);
    CHECK(title.find("<b>") == std::string::npos);
}

static void testListingEdgeCases()
{
    // The root of the site has no parent to link to.
    const std::string root = getDirectory("/", "/", inRoot("emptydir/"), true).getBody();
    CHECK(root.find("<a href=") == std::string::npos);
    CHECK(root.find("Index of /") != std::string::npos);

    // An empty directory still lists: just the parent link.
    const HttpResponse empty = getDirectory("/emptydir/", "/emptydir/", inRoot("emptydir/"), true);
    CHECK(empty.getStatus() == 200);
    CHECK(empty.getBody().find("<a href=\"../\">../</a>") != std::string::npos);

    // An index file wins over the listing.
    CHECK(getDirectory("/docs/", "/docs/", inRoot("docs/"), true).getBody() == "<h1>docs</h1>");
    // Without autoindex the same directory has nothing to show.
    CHECK(getDirectory("/listing/", "/listing/", inRoot("listing/"), false).getStatus() == 404);

    if (geteuid() != 0)                                             // root can open everything
        CHECK(getDirectory("/noaccess/", "/noaccess/", inRoot("noaccess/"), true).getStatus()
              == 403);
}

static void testMissingLocationIsAnInternalError()
{
    const StaticFileHandler handler;
    RouteResult route;                                   // a Router always sets the location

    route.fsPath = inRoot("hello.txt");
    CHECK(handler.handle(makeRequest("/hello.txt"), route).getStatus() == 500);
}

int main()
{
    createTestFiles();
    testMissingPathGives404();
    testMissingPathUsesTheCustomErrorPage();
    testServesAFile();
    testContentTypeComesFromTheExtension();
    testBinaryAndEmptyFiles();
    testUnreadableFileGives403();
    testDirectoryWithoutSlashRedirects();
    testDirectoryServesItsIndexFile();
    testDirectoryWithoutIndexFileIs404();
    testListingShowsTheEntries();
    testListingProtectsTheNames();
    testListingEdgeCases();
    testMissingLocationIsAnInternalError();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
