// Unit tests for DeleteHandler. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/delete_handler_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/delete_handler_test && ./obj/delete_handler_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "handlers/DeleteHandler.hpp"
#include "http/HttpRequest.hpp"
#include "http/Router.hpp"
#include "utils/FileUtils.hpp"

// Everything happens in a scratch directory under obj/ (which is not committed).
static const char* const ROOT_DIR = "obj/delete_handler_test_tmp";
static const char* const FILE_A = "obj/delete_handler_test_tmp/a.txt";
static const char* const FILE_B = "obj/delete_handler_test_tmp/b.txt";
static const char* const SUB_DIR = "obj/delete_handler_test_tmp/sub";
static const char* const SUB_FILE = "obj/delete_handler_test_tmp/sub/inner.txt";
static const char* const EMPTY_DIR = "obj/delete_handler_test_tmp/empty";
static const char* const LOCKED_DIR = "obj/delete_handler_test_tmp/locked";
static const char* const LOCKED_FILE = "obj/delete_handler_test_tmp/locked/kept.txt";

static void removeTestFiles()
{
    chmod(LOCKED_DIR, 0755);                // a locked directory cannot be emptied
    std::remove(LOCKED_FILE);
    std::remove(SUB_FILE);
    std::remove(FILE_A);
    std::remove(FILE_B);
    rmdir(LOCKED_DIR);
    rmdir(EMPTY_DIR);
    rmdir(SUB_DIR);
    rmdir(ROOT_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(ROOT_DIR, 0755);
    mkdir(SUB_DIR, 0755);
    mkdir(EMPTY_DIR, 0755);
    mkdir(LOCKED_DIR, 0755);
    FileUtils::writeFile(FILE_A, "aaa");
    FileUtils::writeFile(FILE_B, "bbb");
    FileUtils::writeFile(SUB_FILE, "inner");
    FileUtils::writeFile(LOCKED_FILE, "kept");
    chmod(LOCKED_DIR, 0555);                // nobody can remove files from it
}

static LocationConfig makeLocation()
{
    LocationConfig location;

    location.setPath("/files");
    location.setAllowedMethods(std::vector<std::string>(1, "DELETE"));
    return location;
}

// A DELETE of the file system path `fsPath` (what the Router would have found).
static HttpResponse remove_(const std::string& fsPath)
{
    const DeleteHandler handler;
    const LocationConfig location = makeLocation();
    HttpRequest request;
    RouteResult route;

    request.setMethod("DELETE");
    request.setUri("/files/x");
    request.setPath("/files/x");
    request.setVersion("HTTP/1.1");
    route.location = &location;
    route.fsPath = fsPath;
    return handler.handle(request, route);
}

static void testAFileIsDeleted()
{
    const HttpResponse response = remove_(FILE_A);

    CHECK(response.getStatus() == 204);
    CHECK(response.getBody().empty());
    CHECK(!FileUtils::exists(FILE_A));
    CHECK(FileUtils::exists(FILE_B));                          // only the asked file goes
}

static void testDeletingTwiceIsNotFound()
{
    CHECK(remove_(FILE_B).getStatus() == 204);
    CHECK(remove_(FILE_B).getStatus() == 404);
}

static void testAMissingPathIsNotFound()
{
    CHECK(remove_("obj/delete_handler_test_tmp/nothing.txt").getStatus() == 404);
}

static void testDirectoriesAreNeverDeleted()
{
    // std::remove would happily delete an empty directory: we must say no ourselves.
    CHECK(remove_(EMPTY_DIR).getStatus() == 403);
    CHECK(FileUtils::isDirectory(EMPTY_DIR));
    CHECK(remove_(SUB_DIR).getStatus() == 403);
    CHECK(FileUtils::exists(SUB_FILE));
}

static void testAFileInALockedDirectoryIsForbidden()
{
    CHECK(remove_(LOCKED_FILE).getStatus() == 403);
    CHECK(FileUtils::exists(LOCKED_FILE));
}

static void testAMissingLocationIsAnInternalError()
{
    const DeleteHandler handler;
    HttpRequest request;
    RouteResult route;

    route.location = NULL;
    route.fsPath = FILE_B;
    CHECK(handler.handle(request, route).getStatus() == 500);
}

int main()
{
    createTestFiles();
    testAFileIsDeleted();
    testDeletingTwiceIsNotFound();
    testAMissingPathIsNotFound();
    testDirectoriesAreNeverDeleted();
    testAFileInALockedDirectoryIsForbidden();
    testAMissingLocationIsAnInternalError();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
