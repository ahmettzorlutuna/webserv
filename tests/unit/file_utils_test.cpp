// Unit tests for FileUtils. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/file_utils_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/file_utils_test && ./obj/file_utils_test
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>

#include "check.hpp"
#include "utils/FileUtils.hpp"

// The files below are created in a scratch directory under obj/ (which is not committed).
static const char* const TEST_DIR = "obj/file_utils_test_tmp";

static std::string inTestDir(const std::string& name)
{
    return std::string(TEST_DIR) + "/" + name;
}

static void writeTestFile(const std::string& path, const std::string& content)
{
    std::ofstream file(path.c_str(), std::ios::out | std::ios::binary);

    file << content;
}

static void removeTestFiles()
{
    chmod(inTestDir("secret.txt").c_str(), 0600);
    std::remove(inTestDir("file.txt").c_str());
    std::remove(inTestDir("empty.txt").c_str());
    std::remove(inTestDir("readonly.txt").c_str());
    std::remove(inTestDir("secret.txt").c_str());
    rmdir(inTestDir("sub").c_str());
    rmdir(TEST_DIR);
}

static void createTestFiles()
{
    removeTestFiles();                      // a crashed earlier run may have left files behind
    mkdir("obj", 0755);
    mkdir(TEST_DIR, 0755);
    mkdir(inTestDir("sub").c_str(), 0755);
    writeTestFile(inTestDir("file.txt"), "hi");
    writeTestFile(inTestDir("empty.txt"), "");
    writeTestFile(inTestDir("readonly.txt"), "ro");
    writeTestFile(inTestDir("secret.txt"), "secret");
    chmod(inTestDir("readonly.txt").c_str(), 0444);
    chmod(inTestDir("secret.txt").c_str(), 0000);
}

static void testExists()
{
    CHECK(FileUtils::exists(inTestDir("file.txt")));
    CHECK(FileUtils::exists(inTestDir("empty.txt")));
    CHECK(FileUtils::exists(inTestDir("sub")));
    CHECK(FileUtils::exists(TEST_DIR));
    CHECK(!FileUtils::exists(inTestDir("missing.txt")));
    CHECK(!FileUtils::exists(inTestDir("file.txt") + "/x"));     // a file is not a directory
    CHECK(!FileUtils::exists(""));
}

static void testIsDirectory()
{
    CHECK(FileUtils::isDirectory(TEST_DIR));
    CHECK(FileUtils::isDirectory(inTestDir("sub")));
    CHECK(FileUtils::isDirectory(inTestDir("sub") + "/"));
    CHECK(FileUtils::isDirectory("."));
    CHECK(!FileUtils::isDirectory(inTestDir("file.txt")));
    CHECK(!FileUtils::isDirectory(inTestDir("missing")));
    CHECK(!FileUtils::isDirectory(""));
}

static void testIsRegularFile()
{
    CHECK(FileUtils::isRegularFile(inTestDir("file.txt")));
    CHECK(FileUtils::isRegularFile(inTestDir("empty.txt")));
    CHECK(!FileUtils::isRegularFile(TEST_DIR));
    CHECK(!FileUtils::isRegularFile(inTestDir("sub")));
    CHECK(!FileUtils::isRegularFile(inTestDir("missing.txt")));
    CHECK(!FileUtils::isRegularFile(""));
}

static void testPermissions()
{
    CHECK(FileUtils::isReadable(inTestDir("file.txt")));
    CHECK(FileUtils::isReadable(TEST_DIR));
    CHECK(!FileUtils::isReadable(inTestDir("missing.txt")));
    CHECK(FileUtils::isWritable(inTestDir("file.txt")));
    CHECK(FileUtils::isWritable(TEST_DIR));
    CHECK(!FileUtils::isWritable(inTestDir("missing.txt")));

    // root can read and write everything, so these two only make sense for other users.
    if (geteuid() != 0)
    {
        CHECK(!FileUtils::isReadable(inTestDir("secret.txt")));
        CHECK(FileUtils::isReadable(inTestDir("readonly.txt")));
        CHECK(!FileUtils::isWritable(inTestDir("readonly.txt")));
    }
}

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
    createTestFiles();
    testExists();
    testIsDirectory();
    testIsRegularFile();
    testPermissions();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
