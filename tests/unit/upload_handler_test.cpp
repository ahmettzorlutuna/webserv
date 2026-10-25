// Unit tests for UploadHandler. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/upload_handler_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/upload_handler_test && ./obj/upload_handler_test
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "handlers/UploadHandler.hpp"
#include "http/HttpRequest.hpp"
#include "http/Router.hpp"
#include "utils/FileUtils.hpp"

// The upload store is a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/upload_handler_test_tmp";
static const char* const STORE_DIR = "obj/upload_handler_test_tmp/store";
static const char* const LOCKED_DIR = "obj/upload_handler_test_tmp/locked";
static const char* const NOT_A_DIR = "obj/upload_handler_test_tmp/plain_file.txt";

static std::string inStore(const std::string& name)
{
    return std::string(STORE_DIR) + "/" + name;
}

// The sorted names of everything the uploads left in the store.
static std::vector<std::string> storeNames()
{
    std::vector<std::string> names;

    FileUtils::listDirectory(STORE_DIR, names);
    std::sort(names.begin(), names.end());
    return names;
}

static void clearStore()
{
    const std::vector<std::string> names = storeNames();

    for (size_t i = 0; i < names.size(); ++i)
        std::remove(inStore(names[i]).c_str());
}

static void removeTestFiles()
{
    clearStore();
    rmdir(STORE_DIR);
    rmdir(LOCKED_DIR);
    std::remove(NOT_A_DIR);
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(STORE_DIR, 0755);
    mkdir(LOCKED_DIR, 0755);
    chmod(LOCKED_DIR, 0555);                // nobody can create files in it
    FileUtils::writeFile(NOT_A_DIR, "x");
}

// A location whose uploads go to `store`; the uploaded files are fetched under `locationPath`.
static LocationConfig makeLocation(const std::string& locationPath, const std::string& store)
{
    LocationConfig location;

    location.setPath(locationPath);
    location.setAllowedMethods(std::vector<std::string>(1, "POST"));
    location.setUploadStore(store);
    return location;
}

// A POST request. `path` is the decoded path; the raw uri is the same (no escapes in tests).
static HttpRequest makePost(const std::string& path, const std::string& body,
                            const std::string& contentType)
{
    HttpRequest request;

    request.setMethod("POST");
    request.setUri(path);
    request.setPath(path);
    request.setVersion("HTTP/1.1");
    request.setHeader("Content-Type", contentType);
    request.setBody(body);
    return request;
}

static HttpResponse upload(const LocationConfig& location, const std::string& path,
                           const std::string& body,
                           const std::string& contentType = "application/octet-stream")
{
    const UploadHandler handler;
    RouteResult route;

    route.location = &location;
    return handler.handle(makePost(path, body, contentType), route);
}

static bool hasHeaderLine(const HttpResponse& response, const std::string& line)
{
    return response.serialize().find("\r\n" + line + "\r\n") != std::string::npos;
}

static std::string contentOf(const std::string& name)
{
    std::string content = "<missing>";

    FileUtils::readFile(inStore(name), content);
    return content;
}

static void testRawBodyIsStoredUnderTheNameOfThePath()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = upload(location, "/uploads/notes.txt", "hello");

    CHECK(response.getStatus() == 201);
    CHECK(contentOf("notes.txt") == "hello");
    CHECK(hasHeaderLine(response, "Location: /uploads/notes.txt"));
    CHECK(hasHeaderLine(response, "Content-Type: text/html"));
    CHECK(response.getBody().find("201 Created") != std::string::npos);
    CHECK(response.getBody().find("<a href=\"/uploads/notes.txt\">notes.txt</a>")
          != std::string::npos);
    CHECK(storeNames().size() == 1);
}

static void testAnExistingFileIsNeverOverwritten()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    upload(location, "/uploads/photo.png", "first");
    const HttpResponse second = upload(location, "/uploads/photo.png", "second");
    const HttpResponse third = upload(location, "/uploads/photo.png", "third");

    CHECK(contentOf("photo.png") == "first");                  // the original stays
    CHECK(contentOf("photo_1.png") == "second");
    CHECK(contentOf("photo_2.png") == "third");
    CHECK(second.getStatus() == 201);
    CHECK(hasHeaderLine(second, "Location: /uploads/photo_1.png"));
    CHECK(hasHeaderLine(third, "Location: /uploads/photo_2.png"));
    CHECK(storeNames().size() == 3);

    upload(location, "/uploads/data", "a");                    // no extension
    upload(location, "/uploads/data", "b");
    CHECK(contentOf("data_1") == "b");
}

static void testBinaryBodiesAreStoredByteForByte()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    std::string bytes;

    for (int byte = 0; byte < 256; ++byte)
        bytes += static_cast<char>(byte);
    CHECK(upload(location, "/uploads/blob.bin", bytes).getStatus() == 201);
    CHECK(contentOf("blob.bin") == bytes);
}

static void testAPathWithoutAFileNameGetsAGeneratedName()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    const HttpResponse first = upload(location, "/uploads", "one");
    CHECK(first.getStatus() == 201);
    upload(location, "/uploads/", "two");
    upload(location, "/uploads/", "three");

    const std::vector<std::string> names = storeNames();
    CHECK(names.size() == 3);                                  // three different files
    for (size_t i = 0; i < names.size(); ++i)
        CHECK(names[i].compare(0, 7, "upload_") == 0);
    CHECK(first.serialize().find("\r\nLocation: /uploads/upload_") != std::string::npos);
}

static void testOnlyThePartAfterTheLocationCountsAsTheName()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    // The store is flat: a deeper path still gives one plain file name.
    upload(location, "/uploads/sub/dir/inner.txt", "x");
    CHECK(contentOf("inner.txt") == "x");
    // The location's own name is not a file name ("uploads" must not become a file).
    upload(location, "/uploads", "y");
    CHECK(!FileUtils::exists(inStore("uploads")));
    CHECK(storeNames().size() == 2);
}

static void testNamesThatCannotBeUsedAreReplaced()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    upload(location, "/uploads/..", "a");
    upload(location, "/uploads/back\\slash.txt", "b");
    upload(location, "/uploads/" + std::string(300, 'x'), "c");     // too long for a file name
    upload(location, "/uploads/with" + std::string(1, '\x01') + "control", "d");

    const std::vector<std::string> names = storeNames();
    CHECK(names.size() == 4);
    for (size_t i = 0; i < names.size(); ++i)
        CHECK(names[i].compare(0, 7, "upload_") == 0);
}

static void testTheNameIsEncodedInTheLocationAndEscapedInThePage()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = upload(location, "/uploads/a b#1<&>.txt", "x");

    CHECK(response.getStatus() == 201);
    CHECK(contentOf("a b#1<&>.txt") == "x");
    CHECK(hasHeaderLine(response, "Location: /uploads/a%20b%231%3C%26%3E.txt"));
    CHECK(response.getBody().find("<a href=\"/uploads/a%20b%231%3C%26%3E.txt\">"
                                  "a b#1&lt;&amp;&gt;.txt</a>") != std::string::npos);
    CHECK(response.getBody().find("1<&>") == std::string::npos);   // never raw in the page
}

static void testTheLocationOfTheRootHasNoDoubleSlash()
{
    clearStore();
    const LocationConfig location = makeLocation("/", STORE_DIR);
    const HttpResponse response = upload(location, "/x.txt", "x");

    CHECK(hasHeaderLine(response, "Location: /x.txt"));
}

static void testAnEmptyBodyIsABadRequest()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    CHECK(upload(location, "/uploads/empty.txt", "").getStatus() == 400);
    CHECK(storeNames().empty());                               // and nothing was created
}

static void testLocationsWithoutAUsableStore()
{
    clearStore();

    // No upload_store at all: this location does not take uploads.
    const LocationConfig none = makeLocation("/uploads", "");
    const HttpResponse refused = upload(none, "/uploads/a.txt", "x");
    CHECK(refused.getStatus() == 405);
    CHECK(refused.serialize().find("Allow:") == std::string::npos);   // it would list POST

    // The store is not a directory: a mistake in the configuration.
    const LocationConfig notADirectory = makeLocation("/uploads", NOT_A_DIR);
    CHECK(upload(notADirectory, "/uploads/a.txt", "x").getStatus() == 500);
    const LocationConfig missing = makeLocation("/uploads", inStore("no_such_dir"));
    CHECK(upload(missing, "/uploads/a.txt", "x").getStatus() == 500);

    // The store cannot be written (root can write everywhere, so only for other users).
    if (geteuid() != 0)
    {
        const LocationConfig locked = makeLocation("/uploads", LOCKED_DIR);
        CHECK(upload(locked, "/uploads/a.txt", "x").getStatus() == 403);
    }
    CHECK(storeNames().empty());
}

static void testAMissingLocationIsAnInternalError()
{
    const UploadHandler handler;
    RouteResult route;                                  // a Router always sets the location

    CHECK(handler.handle(makePost("/uploads/a.txt", "x", "text/plain"), route).getStatus() == 500);
}

int main()
{
    createTestFiles();
    testRawBodyIsStoredUnderTheNameOfThePath();
    testAnExistingFileIsNeverOverwritten();
    testBinaryBodiesAreStoredByteForByte();
    testAPathWithoutAFileNameGetsAGeneratedName();
    testOnlyThePartAfterTheLocationCountsAsTheName();
    testNamesThatCannotBeUsedAreReplaced();
    testTheNameIsEncodedInTheLocationAndEscapedInThePage();
    testTheLocationOfTheRootHasNoDoubleSlash();
    testAnEmptyBodyIsABadRequest();
    testLocationsWithoutAUsableStore();
    testAMissingLocationIsAnInternalError();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
