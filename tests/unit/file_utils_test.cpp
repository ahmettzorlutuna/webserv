// Unit tests for FileUtils. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/file_utils_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/file_utils_test && ./obj/file_utils_test
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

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
    std::remove(inTestDir("written.bin").c_str());
    std::remove(inTestDir("overwrite.txt").c_str());
    std::remove(inTestDir("created_empty.txt").c_str());
    std::remove(inTestDir("listing/a.txt").c_str());
    std::remove(inTestDir("listing/b.txt").c_str());
    std::remove(inTestDir("listing/.hidden").c_str());
    rmdir(inTestDir("listing/dir1").c_str());
    rmdir(inTestDir("listing").c_str());
    rmdir(inTestDir("emptydir").c_str());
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

static void testJoinPath()
{
    CHECK(FileUtils::joinPath("docs", "index.html") == "docs/index.html");
    CHECK(FileUtils::joinPath("docs/", "index.html") == "docs/index.html");      // no double slash
    CHECK(FileUtils::joinPath("./www/main", "a.txt") == "./www/main/a.txt");
    CHECK(FileUtils::joinPath("/", "a.txt") == "/a.txt");
    CHECK(FileUtils::joinPath("/a/b", "c") == "/a/b/c");
    CHECK(FileUtils::joinPath("", "a.txt") == "a.txt");                          // nothing to join to
    CHECK(FileUtils::joinPath("docs", "") == "docs/");
}

static void testFindFreeName()
{
    const std::string dir = inTestDir("freenames");
    mkdir(dir.c_str(), 0755);

    // A name nobody uses is returned as it is.
    CHECK(FileUtils::findFreeName(dir, "photo.png", 100) == "photo.png");

    // A taken name gets _1, _2, ... before the extension.
    FileUtils::writeFile(inTestDir("freenames/photo.png"), "1");
    CHECK(FileUtils::findFreeName(dir, "photo.png", 100) == "photo_1.png");
    FileUtils::writeFile(inTestDir("freenames/photo_1.png"), "2");
    CHECK(FileUtils::findFreeName(dir, "photo.png", 100) == "photo_2.png");
    FileUtils::writeFile(inTestDir("freenames/photo_3.png"), "4");        // a gap is filled first
    CHECK(FileUtils::findFreeName(dir, "photo.png", 100) == "photo_2.png");

    // Without an extension, with several dots, hidden names, a trailing dot.
    FileUtils::writeFile(inTestDir("freenames/data"), "x");
    CHECK(FileUtils::findFreeName(dir, "data", 100) == "data_1");
    FileUtils::writeFile(inTestDir("freenames/a.tar.gz"), "x");
    CHECK(FileUtils::findFreeName(dir, "a.tar.gz", 100) == "a.tar_1.gz");
    FileUtils::writeFile(inTestDir("freenames/.env"), "x");
    CHECK(FileUtils::findFreeName(dir, ".env", 100) == ".env_1");
    FileUtils::writeFile(inTestDir("freenames/x."), "x");
    CHECK(FileUtils::findFreeName(dir, "x.", 100) == "x_1.");

    // A directory with that name counts as taken too.
    mkdir(inTestDir("freenames/folder").c_str(), 0755);
    CHECK(FileUtils::findFreeName(dir, "folder", 100) == "folder_1");

    // A link counts as taken, also one that leads nowhere: a file written under its name
    // would be created where the link points to, outside the directory.
    CHECK(symlink("/nonexistent/target", inTestDir("freenames/dangling.txt").c_str()) == 0);
    CHECK(!FileUtils::exists(inTestDir("freenames/dangling.txt")));       // stat() follows it
    CHECK(FileUtils::findFreeName(dir, "dangling.txt", 100) == "dangling_1.txt");
    CHECK(symlink("photo.png", inTestDir("freenames/link.png").c_str()) == 0);
    CHECK(FileUtils::findFreeName(dir, "link.png", 100) == "link_1.png");
    std::remove(inTestDir("freenames/dangling.txt").c_str());
    std::remove(inTestDir("freenames/link.png").c_str());

    // A directory that cannot be read, or does not exist, has no free name to offer.
    CHECK(FileUtils::findFreeName(inTestDir("freenames/missing"), "a.txt", 100) == "");
    CHECK(FileUtils::findFreeName(inTestDir("freenames/photo.png"), "a.txt", 100) == "");
    if (geteuid() != 0)
    {
        chmod(dir.c_str(), 0300);                                          // write, but not read
        CHECK(FileUtils::findFreeName(dir, "new.txt", 100) == "");
        chmod(dir.c_str(), 0755);
    }

    // Not endless: when the attempts run out the answer is "".
    FileUtils::writeFile(inTestDir("freenames/photo_2.png"), "3");
    FileUtils::writeFile(inTestDir("freenames/photo_4.png"), "5");
    CHECK(FileUtils::findFreeName(dir, "photo.png", 4) == "");           // _1 .. _4 are all taken
    CHECK(FileUtils::findFreeName(dir, "photo.png", 5) == "photo_5.png");
    CHECK(FileUtils::findFreeName(dir, "photo.png", 0) == "");           // taken, no attempts left

    std::remove(inTestDir("freenames/photo.png").c_str());
    std::remove(inTestDir("freenames/photo_1.png").c_str());
    std::remove(inTestDir("freenames/photo_2.png").c_str());
    std::remove(inTestDir("freenames/photo_3.png").c_str());
    std::remove(inTestDir("freenames/photo_4.png").c_str());
    std::remove(inTestDir("freenames/data").c_str());
    std::remove(inTestDir("freenames/a.tar.gz").c_str());
    std::remove(inTestDir("freenames/.env").c_str());
    std::remove(inTestDir("freenames/x.").c_str());
    rmdir(inTestDir("freenames/folder").c_str());
    rmdir(dir.c_str());
}

// Every byte value, including '\0', "\r\n" and bytes above 127, twice over.
static std::string binarySample()
{
    std::string sample;

    for (int round = 0; round < 2; ++round)
    {
        for (int byte = 0; byte < 256; ++byte)
            sample += static_cast<char>(byte);
    }
    return sample;
}

static void testReadFile()
{
    std::string content = "stale";

    CHECK(FileUtils::readFile(inTestDir("file.txt"), content));
    CHECK(content == "hi");
    CHECK(FileUtils::readFile(inTestDir("empty.txt"), content));    // an empty file is not an error
    CHECK(content == "");

    content = "untouched";
    CHECK(!FileUtils::readFile(inTestDir("missing.txt"), content));
    CHECK(!FileUtils::readFile(TEST_DIR, content));                 // a directory is not a file
    CHECK(!FileUtils::readFile("", content));
    CHECK(content == "untouched");                                  // failure leaves it alone

    if (geteuid() != 0)
        CHECK(!FileUtils::readFile(inTestDir("secret.txt"), content));
}

static void testWriteFile()
{
    const std::string path = inTestDir("overwrite.txt");
    std::string content;

    CHECK(FileUtils::writeFile(path, "a long first content"));
    CHECK(FileUtils::writeFile(path, "short"));                     // replaces, does not append
    CHECK(FileUtils::readFile(path, content) && content == "short");

    CHECK(FileUtils::writeFile(inTestDir("created_empty.txt"), ""));
    CHECK(FileUtils::isRegularFile(inTestDir("created_empty.txt")));

    CHECK(!FileUtils::writeFile(inTestDir("missing_dir/file.txt"), "x"));
    CHECK(!FileUtils::writeFile(TEST_DIR, "x"));                    // a directory cannot be written
    if (geteuid() != 0)
        CHECK(!FileUtils::writeFile(inTestDir("readonly.txt"), "x"));
}

static void testBinaryRoundTrip()
{
    const std::string path = inTestDir("written.bin");
    const std::string sample = binarySample();
    std::string big;
    std::string content;

    CHECK(FileUtils::writeFile(path, sample));
    CHECK(FileUtils::readFile(path, content));
    CHECK(content.size() == 512);
    CHECK(content == sample);

    for (int i = 0; i < 40000; ++i)                                 // about 1 MB
        big += sample.substr(i % 256, 26);
    CHECK(FileUtils::writeFile(path, big));
    CHECK(FileUtils::readFile(path, content));
    CHECK(content == big);
}

// readFile() reads piece by piece: a file that ends exactly with a piece, one byte before
// its end or one byte after it must all come back whole.
static void testReadFileAroundThePieceSize()
{
    const std::string path = inTestDir("pieces.bin");
    const size_t      piece = 65536;
    const size_t      sizes[] = {1, piece - 1, piece, piece + 1, 2 * piece, 3 * piece + 7};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
    {
        std::string written(sizes[i], 'a');
        std::string content = "stale";

        for (size_t at = 0; at < written.size(); at += 251)        // not the same byte everywhere
            written[at] = static_cast<char>(at % 256);
        CHECK(FileUtils::writeFile(path, written));
        CHECK(FileUtils::readFile(path, content));
        CHECK(content.size() == sizes[i]);
        CHECK(content == written);
    }
    std::remove(path.c_str());
}

static void testListDirectory()
{
    std::vector<std::string> names;

    mkdir(inTestDir("listing").c_str(), 0755);
    mkdir(inTestDir("listing/dir1").c_str(), 0755);
    mkdir(inTestDir("emptydir").c_str(), 0755);
    writeTestFile(inTestDir("listing/b.txt"), "b");
    writeTestFile(inTestDir("listing/a.txt"), "a");
    writeTestFile(inTestDir("listing/.hidden"), "h");

    names.push_back("stale");                                       // the old content must go
    CHECK(FileUtils::listDirectory(inTestDir("listing"), names));
    std::sort(names.begin(), names.end());                          // readdir has no fixed order
    CHECK(names.size() == 4);
    CHECK(names.size() == 4 && names[0] == ".hidden" && names[1] == "a.txt"
          && names[2] == "b.txt" && names[3] == "dir1");            // no "." and no ".."

    CHECK(FileUtils::listDirectory(inTestDir("emptydir"), names));
    CHECK(names.empty());

    names.push_back("stale");
    CHECK(!FileUtils::listDirectory(inTestDir("missing"), names));
    CHECK(!FileUtils::listDirectory(inTestDir("file.txt"), names)); // a file is not a directory
    CHECK(names.size() == 1);                                       // failure leaves it alone
}

int main()
{
    testGetBasename();
    testGetDirectory();
    testGetExtension();
    testJoinPath();
    createTestFiles();
    testExists();
    testIsDirectory();
    testIsRegularFile();
    testPermissions();
    testReadFile();
    testWriteFile();
    testBinaryRoundTrip();
    testReadFileAroundThePieceSize();
    testListDirectory();
    testFindFreeName();
    removeTestFiles();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
