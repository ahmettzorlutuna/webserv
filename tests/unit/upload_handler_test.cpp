// Unit tests for UploadHandler. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/upload_handler_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/upload_handler_test && ./obj/upload_handler_test
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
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
    CHECK(hasHeaderLine(response, "Content-Type: text/html; charset=utf-8"));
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

static void testANameOutsideAsciiIsShownAsItIs()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    // The Turkish word for "day": its second letter is two bytes in UTF-8.
    const HttpResponse response = upload(location, "/uploads/g\xc3\xbcn.txt", "x");

    CHECK(response.getStatus() == 201);
    CHECK(contentOf("g\xc3\xbcn.txt") == "x");
    CHECK(hasHeaderLine(response, "Location: /uploads/g%C3%BCn.txt"));
    // The page shows the bytes of the name and says which encoding they are in.
    CHECK(hasHeaderLine(response, "Content-Type: text/html; charset=utf-8"));
    CHECK(response.getBody().find("<a href=\"/uploads/g%C3%BCn.txt\">g\xc3\xbcn.txt</a>")
          != std::string::npos);
}

static void testTheLocationOfTheRootHasNoDoubleSlash()
{
    clearStore();
    const LocationConfig location = makeLocation("/", STORE_DIR);
    const HttpResponse response = upload(location, "/x.txt", "x");

    CHECK(hasHeaderLine(response, "Location: /x.txt"));
}

// An empty body is an empty file (the 42 tester posts 0 bytes and wants a 2xx answer).
static void testAnEmptyBodyIsAnEmptyFile()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = upload(location, "/uploads/empty.txt", "");

    CHECK(response.getStatus() == 201);
    CHECK(hasHeaderLine(response, "Location: /uploads/empty.txt"));
    std::string stored = "not read yet";
    CHECK(FileUtils::readFile(inStore("empty.txt"), stored) && stored.empty());

    // Without a name in the path the empty file gets a generated one, like any other body.
    const HttpResponse unnamed = upload(location, "/uploads", "");
    CHECK(unnamed.getStatus() == 201);
    CHECK(storeNames().size() == 2);
    clearStore();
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

// ---------------------------------------------------------------------------------------
// multipart/form-data
// ---------------------------------------------------------------------------------------

static const char* const FORM_TYPE = "multipart/form-data; boundary=XYZ";
static const char* const FORM_END = "--XYZ--\r\n";

static std::string formFile(const std::string& fileName, const std::string& data,
                            const std::string& fieldName = "file")
{
    return "--XYZ\r\nContent-Disposition: form-data; name=\"" + fieldName + "\"; filename=\""
           + fileName + "\"\r\nContent-Type: application/octet-stream\r\n\r\n" + data + "\r\n";
}

static std::string formField(const std::string& name, const std::string& value)
{
    return "--XYZ\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value
           + "\r\n";
}

static HttpResponse uploadForm(const LocationConfig& location, const std::string& body,
                               const std::string& contentType = FORM_TYPE)
{
    return upload(location, "/uploads", body, contentType);
}

static void testAFileFromAForm()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = uploadForm(location, formFile("photo.png", "PNGDATA") + FORM_END);

    CHECK(response.getStatus() == 201);
    CHECK(contentOf("photo.png") == "PNGDATA");
    CHECK(hasHeaderLine(response, "Location: /uploads/photo.png"));
    CHECK(response.getBody().find("<a href=\"/uploads/photo.png\">photo.png</a>")
          != std::string::npos);
    CHECK(storeNames().size() == 1);
}

static void testSeveralFilesAndFields()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = uploadForm(location, formField("title", "Holiday")
        + formFile("one.txt", "1", "f1") + formFile("two.txt", "22", "f2") + FORM_END);

    CHECK(response.getStatus() == 201);
    CHECK(contentOf("one.txt") == "1");
    CHECK(contentOf("two.txt") == "22");
    CHECK(storeNames().size() == 2);                          // the field "title" is no file
    CHECK(hasHeaderLine(response, "Location: /uploads/one.txt"));   // the first file
    CHECK(response.getBody().find("two.txt") != std::string::npos); // every file is listed
}

static void testTheSentNameIsReducedToAPlainName()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    uploadForm(location, formFile("../../etc/passwd", "a") + FORM_END);
    uploadForm(location, formFile("C:\\fakepath\\winfile.txt", "b") + FORM_END);
    uploadForm(location, formFile("dir/sub/deep.txt", "c") + FORM_END);

    CHECK(contentOf("passwd") == "a");                        // inside the store, not in /etc
    CHECK(contentOf("winfile.txt") == "b");
    CHECK(contentOf("deep.txt") == "c");
    CHECK(storeNames().size() == 3);
    CHECK(!FileUtils::exists(std::string(ROOT_DIR) + "/../etc/passwd"));
}

static void testNamesThatCannotBeUsedGetAGeneratedName()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    uploadForm(location, formFile("..", "1") + FORM_END);
    uploadForm(location, formFile("a/", "2") + FORM_END);                    // nothing after the '/'
    uploadForm(location, formFile(std::string(300, 'x') + ".txt", "3") + FORM_END);
    uploadForm(location, formFile("with" + std::string(1, '\0') + "nul.txt", "4") + FORM_END);
    uploadForm(location, formFile("", "5 has data but no name") + FORM_END);

    const std::vector<std::string> names = storeNames();
    CHECK(names.size() == 5);
    for (size_t i = 0; i < names.size(); ++i)
        CHECK(names[i].compare(0, 7, "upload_") == 0);
}

static void testAFormWithoutAChosenFileIsNotAnUpload()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    // A browser sends filename="" and no data when no file was chosen.
    CHECK(uploadForm(location, formFile("", "") + FORM_END).getStatus() == 400);
    CHECK(uploadForm(location, formField("title", "only a field") + FORM_END).getStatus() == 400);
    CHECK(uploadForm(location, std::string(FORM_END)).getStatus() == 400);     // no part at all
    CHECK(storeNames().empty());

    // A chosen file next to an empty chooser: only the real one is stored.
    CHECK(uploadForm(location, formFile("", "") + formFile("real.txt", "x") + FORM_END)
              .getStatus() == 201);
    CHECK(storeNames().size() == 1);
}

static void testFormFilesAreNeverOverwritten()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    uploadForm(location, formFile("a.txt", "first") + FORM_END);
    uploadForm(location, formFile("a.txt", "second") + FORM_END);
    // The same name twice in one form:
    const HttpResponse twice = uploadForm(location, formFile("b.txt", "x") + formFile("b.txt", "y")
                                                    + FORM_END);

    CHECK(contentOf("a.txt") == "first");
    CHECK(contentOf("a_1.txt") == "second");
    CHECK(contentOf("b.txt") == "x");
    CHECK(contentOf("b_1.txt") == "y");
    CHECK(twice.getBody().find("b_1.txt") != std::string::npos);
}

static void testFormFilesAreStoredByteForByte()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    std::string bytes;

    for (int byte = 0; byte < 256; ++byte)
        bytes += static_cast<char>(byte);
    bytes += "\r\n--XYZQ\r\n--XYZ x\r\n\r\n";                  // look-alikes of a delimiter
    CHECK(uploadForm(location, formFile("blob.bin", bytes) + FORM_END).getStatus() == 201);
    CHECK(contentOf("blob.bin") == bytes);
}

static void testFormNamesAreProtectedInTheAnswer()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const HttpResponse response = uploadForm(location, formFile("a b#1<&>.txt", "x") + FORM_END);

    CHECK(response.getStatus() == 201);
    CHECK(hasHeaderLine(response, "Location: /uploads/a%20b%231%3C%26%3E.txt"));
    CHECK(response.getBody().find("a b#1&lt;&amp;&gt;.txt") != std::string::npos);
    CHECK(response.getBody().find("1<&>") == std::string::npos);
}

static void testBrokenFormsAreABadRequest()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const std::string good = formFile("a.txt", "x") + FORM_END;

    CHECK(uploadForm(location, good, "multipart/form-data").getStatus() == 400);          // no boundary
    CHECK(uploadForm(location, good, "multipart/form-data; boundary=").getStatus() == 400);
    CHECK(uploadForm(location, good, "multipart/form-data; boundary=OTHER").getStatus() == 400);
    CHECK(uploadForm(location, "just text, no parts").getStatus() == 400);
    CHECK(uploadForm(location, formFile("a.txt", "x")).getStatus() == 400);             // never closed
    CHECK(uploadForm(location, "").getStatus() == 400);
    CHECK(storeNames().empty());
}

static void testTheContentTypeIsReadIgnoringTheLetterCase()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);

    CHECK(uploadForm(location, formFile("a.txt", "x") + FORM_END,
                     "Multipart/Form-Data; Boundary=XYZ").getStatus() == 201);
    CHECK(contentOf("a.txt") == "x");
}

// Lets no file grow beyond `bytes` (0: back to `saved`), like a disk that is full: the write
// of a bigger file stops in the middle. SIGXFSZ is ignored, so that write() fails instead of
// ending the test.
static void limitFileSize(rlim_t bytes, struct rlimit& saved)
{
    struct rlimit limit;

    if (bytes == 0)
    {
        setrlimit(RLIMIT_FSIZE, &saved);
        std::signal(SIGXFSZ, SIG_DFL);
        return;
    }
    getrlimit(RLIMIT_FSIZE, &saved);
    limit = saved;
    limit.rlim_cur = bytes;
    std::signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &limit);
}

// When a later file cannot be stored, the files of the same request are removed again: the
// client got an error, so nothing of that request may stay behind, not even the half of the
// file whose write failed.
static void testAFailedFormLeavesNothingBehind()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    struct rlimit        saved;

    limitFileSize(64, saved);
    const HttpResponse response = uploadForm(location, formFile("a.txt", "A")
                                                      + formFile("b.txt", std::string(100000, 'B'))
                                                      + formFile("c.txt", "C") + FORM_END);
    const HttpResponse raw = upload(location, "/uploads/raw.bin", std::string(100000, 'R'));
    limitFileSize(0, saved);

    CHECK(response.getStatus() == 500);
    CHECK(raw.getStatus() == 500);
    CHECK(!FileUtils::exists(inStore("a.txt")));                // written first, then taken back
    CHECK(!FileUtils::exists(inStore("b.txt")));                // its first 64 bytes are gone too
    CHECK(!FileUtils::exists(inStore("c.txt")));                // never reached
    CHECK(storeNames().empty());
}

// A link in the store is a taken name like any other, also a link that leads nowhere. Writing
// under its name would create the file where the link points to: outside the store.
static void testALinkInTheStoreIsNeverWrittenThrough()
{
    clearStore();
    const LocationConfig location = makeLocation("/uploads", STORE_DIR);
    const std::string    outside = std::string(ROOT_DIR) + "/outside.txt";

    std::remove(outside.c_str());
    CHECK(symlink("../outside.txt", inStore("b.txt").c_str()) == 0);    // leads out of the store
    const HttpResponse response = upload(location, "/uploads/b.txt", "data");

    CHECK(response.getStatus() == 201);
    CHECK(hasHeaderLine(response, "Location: /uploads/b_1.txt"));
    CHECK(contentOf("b_1.txt") == "data");
    CHECK(!FileUtils::exists(outside));
    clearStore();

    // A form with that file name is stored the same way.
    CHECK(symlink("../outside.txt", inStore("b.txt").c_str()) == 0);
    CHECK(uploadForm(location, formFile("b.txt", "form data") + FORM_END).getStatus() == 201);
    CHECK(contentOf("b_1.txt") == "form data");
    CHECK(!FileUtils::exists(outside));
    clearStore();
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
    testANameOutsideAsciiIsShownAsItIs();
    testTheLocationOfTheRootHasNoDoubleSlash();
    testAnEmptyBodyIsAnEmptyFile();
    testLocationsWithoutAUsableStore();
    testAFileFromAForm();
    testSeveralFilesAndFields();
    testTheSentNameIsReducedToAPlainName();
    testNamesThatCannotBeUsedGetAGeneratedName();
    testAFormWithoutAChosenFileIsNotAnUpload();
    testFormFilesAreNeverOverwritten();
    testFormFilesAreStoredByteForByte();
    testFormNamesAreProtectedInTheAnswer();
    testBrokenFormsAreABadRequest();
    testTheContentTypeIsReadIgnoringTheLetterCase();
    testAFailedFormLeavesNothingBehind();
    testALinkInTheStoreIsNeverWrittenThrough();
    testAMissingLocationIsAnInternalError();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
