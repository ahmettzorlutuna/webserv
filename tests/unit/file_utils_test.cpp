// Unit tests for FileUtils. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/file_utils_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/file_utils_test && ./obj/file_utils_test
#include <string>

#include "check.hpp"
#include "utils/FileUtils.hpp"

static void testGetBasename()
{
    CHECK(FileUtils::getBasename("/a/b.py") == "b.py");
    CHECK(FileUtils::getBasename("/a/b.tar.gz") == "b.tar.gz");
    CHECK(FileUtils::getBasename("b.py") == "b.py");
    CHECK(FileUtils::getBasename("/b.py") == "b.py");
    CHECK(FileUtils::getBasename("./www/main/cgi-bin/hello.py") == "hello.py");
    CHECK(FileUtils::getBasename("/a/.hidden") == ".hidden");
    CHECK(FileUtils::getBasename("/a/b/") == "");          // a directory path has no file name
    CHECK(FileUtils::getBasename("/") == "");
    CHECK(FileUtils::getBasename("") == "");
}

static void testGetDirectory()
{
    CHECK(FileUtils::getDirectory("/a/b.py") == "/a");
    CHECK(FileUtils::getDirectory("/a/b/c.py") == "/a/b");
    CHECK(FileUtils::getDirectory("./www/main/cgi-bin/hello.py") == "./www/main/cgi-bin");
    CHECK(FileUtils::getDirectory("b.py") == ".");         // no slash: the current directory
    CHECK(FileUtils::getDirectory("/b.py") == "/");        // directly under the root
    CHECK(FileUtils::getDirectory("/a/b/") == "/a/b");     // trailing slash: the path itself
    CHECK(FileUtils::getDirectory("/") == "/");
    CHECK(FileUtils::getDirectory("") == ".");
}

static void testGetExtension()
{
    CHECK(FileUtils::getExtension("/a/b.py") == ".py");
    CHECK(FileUtils::getExtension("b.html") == ".html");
    CHECK(FileUtils::getExtension("/a/b.tar.gz") == ".gz");        // only the last one
    CHECK(FileUtils::getExtension("/a/b") == "");
    CHECK(FileUtils::getExtension("/a.b/c") == "");                // the dot is in a directory name
    CHECK(FileUtils::getExtension("/a.b/c.txt") == ".txt");
    CHECK(FileUtils::getExtension("/a/.hidden") == "");            // a leading dot is not an extension
    CHECK(FileUtils::getExtension("/a/.hidden.txt") == ".txt");
    CHECK(FileUtils::getExtension("/a/b/") == "");
    CHECK(FileUtils::getExtension("/a/b.") == ".");
    CHECK(FileUtils::getExtension("") == "");
    CHECK(FileUtils::getExtension("/a/B.PY") == ".PY");            // the case is kept
}

int main()
{
    testGetBasename();
    testGetDirectory();
    testGetExtension();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
