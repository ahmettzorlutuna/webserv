// Unit tests for MimeTypes. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/mime_types_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/mime_types_test && ./obj/mime_types_test
#include <string>

#include "check.hpp"
#include "http/MimeTypes.hpp"

static const char* const UNKNOWN = "application/octet-stream";

static void testKnownTypes()
{
    CHECK(MimeTypes::fromPath("index.html") == "text/html");
    CHECK(MimeTypes::fromPath("index.htm") == "text/html");
    CHECK(MimeTypes::fromPath("style.css") == "text/css");
    CHECK(MimeTypes::fromPath("app.js") == "application/javascript");
    CHECK(MimeTypes::fromPath("data.json") == "application/json");
    CHECK(MimeTypes::fromPath("notes.txt") == "text/plain");
    CHECK(MimeTypes::fromPath("logo.png") == "image/png");
    CHECK(MimeTypes::fromPath("photo.jpg") == "image/jpeg");
    CHECK(MimeTypes::fromPath("photo.jpeg") == "image/jpeg");
    CHECK(MimeTypes::fromPath("anim.gif") == "image/gif");
    CHECK(MimeTypes::fromPath("icon.svg") == "image/svg+xml");
    CHECK(MimeTypes::fromPath("favicon.ico") == "image/x-icon");
    CHECK(MimeTypes::fromPath("pic.webp") == "image/webp");
    CHECK(MimeTypes::fromPath("paper.pdf") == "application/pdf");
    CHECK(MimeTypes::fromPath("clip.mp4") == "video/mp4");
    CHECK(MimeTypes::fromPath("font.woff") == "font/woff");
    CHECK(MimeTypes::fromPath("font.woff2") == "font/woff2");      // not confused with .woff
}

static void testPathsAndCase()
{
    CHECK(MimeTypes::fromPath("/www/main/index.html") == "text/html");
    CHECK(MimeTypes::fromPath("./www/main/images/logo.png") == "image/png");
    CHECK(MimeTypes::fromPath("INDEX.HTML") == "text/html");       // the case does not matter
    CHECK(MimeTypes::fromPath("Photo.JpG") == "image/jpeg");
    CHECK(MimeTypes::fromPath("/a/b.tar.html") == "text/html");    // only the last extension
}

static void testUnknownTypes()
{
    CHECK(MimeTypes::fromPath("archive.xyz") == UNKNOWN);
    CHECK(MimeTypes::fromPath("backup.tar.gz") == UNKNOWN);
    CHECK(MimeTypes::fromPath("index.html.bak") == UNKNOWN);       // the last extension decides
    CHECK(MimeTypes::fromPath("README") == UNKNOWN);               // no extension
    CHECK(MimeTypes::fromPath(".html") == UNKNOWN);                // a hidden file, not an extension
    CHECK(MimeTypes::fromPath("/dir.html/file") == UNKNOWN);       // the dot is in a directory name
    CHECK(MimeTypes::fromPath("file.") == UNKNOWN);
    CHECK(MimeTypes::fromPath("") == UNKNOWN);
    CHECK(MimeTypes::fromPath("/") == UNKNOWN);
}

int main()
{
    testKnownTypes();
    testPathsAndCase();
    testUnknownTypes();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
