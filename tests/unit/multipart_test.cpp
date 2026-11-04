// Unit tests for the multipart/form-data helpers. Run them from the repository root:
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/multipart_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/multipart_test && ./obj/multipart_test
#include <string>
#include <vector>

#include "check.hpp"
#include "http/Multipart.hpp"

// The boundary found in a Content-Type value, or "<none>" when there is no usable one.
static std::string boundaryOf(const std::string& contentType)
{
    std::string boundary = "stale";

    if (!Multipart::findBoundary(contentType, boundary))
        return "<none>";
    return boundary;
}

static void testPlainBoundaries()
{
    CHECK(boundaryOf("multipart/form-data; boundary=XYZ") == "XYZ");
    CHECK(boundaryOf("multipart/form-data; boundary=----WebKitFormBoundary7MA4YWxk")
          == "----WebKitFormBoundary7MA4YWxk");
    CHECK(boundaryOf("multipart/form-data; boundary=------------------------d74496d66958873e")
          == "------------------------d74496d66958873e");
    CHECK(boundaryOf("multipart/form-data;boundary=abc") == "abc");               // no space
    CHECK(boundaryOf("multipart/form-data  ;   boundary=abc   ") == "abc");       // extra spaces
}

static void testOtherParametersAndLetterCase()
{
    CHECK(boundaryOf("multipart/form-data; charset=utf-8; boundary=abc") == "abc");
    CHECK(boundaryOf("multipart/form-data; boundary=abc; charset=utf-8") == "abc");
    CHECK(boundaryOf("MULTIPART/Form-Data; BOUNDARY=abc") == "abc");
    CHECK(boundaryOf("multipart/form-data; Boundary=AbC") == "AbC");              // the value keeps its case
}

static void testQuotedBoundaries()
{
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc\"") == "abc");
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc def\"") == "abc def");  // a space inside
    CHECK(boundaryOf("multipart/form-data; boundary=\"gc0p4Jq0M:Yt08jU534c0p\"")
          == "gc0p4Jq0M:Yt08jU534c0p");
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc\"; charset=utf-8") == "abc");
}

static void testLengthLimits()
{
    CHECK(boundaryOf("multipart/form-data; boundary=" + std::string(70, 'a')) == std::string(70, 'a'));
    CHECK(boundaryOf("multipart/form-data; boundary=" + std::string(71, 'a')) == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary=a") == "a");
}

static void testMissingOrBrokenBoundaries()
{
    CHECK(boundaryOf("") == "<none>");
    CHECK(boundaryOf("multipart/form-data") == "<none>");
    CHECK(boundaryOf("multipart/form-data; charset=utf-8") == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary") == "<none>");               // no '='
    CHECK(boundaryOf("multipart/form-data; boundary=") == "<none>");              // empty
    CHECK(boundaryOf("multipart/form-data; boundary=\"\"") == "<none>");
    CHECK(boundaryOf("multipart/form-data; xboundary=abc") == "<none>");          // another name
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc") == "<none>");         // never closed
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc\"x") == "<none>");      // garbage after
    CHECK(boundaryOf("multipart/form-data; boundary=\"abc \"") == "<none>");      // ends with a space
    CHECK(boundaryOf("multipart/form-data; boundary=a\"b") == "<none>");          // a quote inside
    CHECK(boundaryOf("multipart/form-data; boundary=a b") == "<none>");           // a space needs quotes
    CHECK(boundaryOf("multipart/form-data; boundary=a=b") == "a=b");              // '=' is allowed
}

static void testControlCharactersAreRefused()
{
    CHECK(boundaryOf("multipart/form-data; boundary=a" + std::string(1, '\0') + "b") == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary=a\r\nb") == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary=\"a\tb\"") == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary=a" + std::string(1, '\x7f')) == "<none>");
}

static void testTwoBoundariesAreAmbiguous()
{
    CHECK(boundaryOf("multipart/form-data; boundary=abc; boundary=def") == "<none>");
    CHECK(boundaryOf("multipart/form-data; boundary=abc; BOUNDARY=abc") == "<none>");
}

static void testTheOutputIsOnlyWrittenOnSuccess()
{
    std::string boundary = "kept";

    CHECK(!Multipart::findBoundary("multipart/form-data", boundary));
    CHECK(boundary == "kept");
    CHECK(Multipart::findBoundary("multipart/form-data; boundary=new", boundary));
    CHECK(boundary == "new");
}

// ---------------------------------------------------------------------------------------
// Multipart::parse
// ---------------------------------------------------------------------------------------

// One part of a body: a plain form field, and a file with its Content-Type line.
static std::string fieldPart(const std::string& name, const std::string& data)
{
    return "--XYZ\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + data + "\r\n";
}

static std::string filePart(const std::string& name, const std::string& fileName,
                            const std::string& data)
{
    return "--XYZ\r\nContent-Disposition: form-data; name=\"" + name + "\"; filename=\""
           + fileName + "\"\r\nContent-Type: application/octet-stream\r\n\r\n" + data + "\r\n";
}

static const char* const CLOSE = "--XYZ--\r\n";

// True when the body is accepted; the parts come back in `parts`.
static bool split(const std::string& body, std::vector<Multipart::Part>& parts)
{
    return Multipart::parse(body, "XYZ", parts);
}

static bool rejected(const std::string& body)
{
    std::vector<Multipart::Part> parts;

    return !split(body, parts);
}

static void testOneFile()
{
    std::vector<Multipart::Part> parts;

    CHECK(split(filePart("file", "a.txt", "hello") + CLOSE, parts));
    CHECK(parts.size() == 1);
    if (parts.size() == 1)
    {
        CHECK(parts[0].name == "file");
        CHECK(parts[0].hasFileName);
        CHECK(parts[0].fileName == "a.txt");
        CHECK(parts[0].data == "hello");
    }
}

static void testFieldsAndSeveralFiles()
{
    std::vector<Multipart::Part> parts;

    CHECK(split(fieldPart("title", "Holiday") + filePart("f1", "one.png", "1")
                + filePart("f2", "two.png", "22") + CLOSE, parts));
    CHECK(parts.size() == 3);
    if (parts.size() == 3)
    {
        CHECK(parts[0].name == "title" && !parts[0].hasFileName && parts[0].data == "Holiday");
        CHECK(parts[1].name == "f1" && parts[1].hasFileName && parts[1].fileName == "one.png");
        CHECK(parts[2].fileName == "two.png" && parts[2].data == "22");
    }
}

static void testBinaryDataSurvives()
{
    std::vector<Multipart::Part> parts;
    std::string bytes;

    for (int byte = 0; byte < 256; ++byte)
        bytes += static_cast<char>(byte);
    bytes += "\r\n\r\n";                                     // a blank line inside the data
    CHECK(split(filePart("file", "blob.bin", bytes) + CLOSE, parts));
    CHECK(parts.size() == 1 && parts[0].data == bytes);

    // Text that only looks like a delimiter is data: not followed by "--" or CRLF.
    const std::string lookalikes = "a\r\n--XYZQ\r\n--XY\r\n--XYZ-x\r\nb\r\n--XYZ x\r\nc";
    CHECK(split(filePart("file", "t.txt", lookalikes) + CLOSE, parts));
    CHECK(parts.size() == 1 && parts[0].data == lookalikes);
}

static void testEmptyAndUnusualLayouts()
{
    std::vector<Multipart::Part> parts;

    CHECK(split(filePart("file", "empty.txt", "") + CLOSE, parts));      // an empty file
    CHECK(parts.size() == 1 && parts[0].data == "" && parts[0].hasFileName);

    // Text before the first delimiter and after the closing one is ignored.
    CHECK(split("a preamble\r\n" + filePart("file", "a.txt", "x") + "--XYZ--\r\nthe epilogue", parts));
    CHECK(parts.size() == 1 && parts[0].data == "x");

    CHECK(split(filePart("file", "a.txt", "x") + "--XYZ--", parts));       // no CRLF after the end
    CHECK(parts.size() == 1);

    // Spaces and tabs after a delimiter ("transport padding") are allowed.
    CHECK(split("--XYZ \t\r\nContent-Disposition: form-data; name=\"f\"\r\n\r\nv\r\n--XYZ--",
                parts));
    CHECK(parts.size() == 1 && parts[0].data == "v");

    CHECK(split("--XYZ--", parts));                                        // no part at all
    CHECK(parts.empty());
}

static void testDispositionParameters()
{
    std::vector<Multipart::Part> parts;

    // Quoted values: spaces, ';', an escaped quote, UTF-8 bytes, an old-style Windows path.
    CHECK(split(filePart("file", "my photo.png", "x") + CLOSE, parts));
    CHECK(parts[0].fileName == "my photo.png");
    CHECK(split(filePart("file", "a;b.txt", "x") + CLOSE, parts));
    CHECK(parts[0].fileName == "a;b.txt");
    CHECK(split(filePart("file", "say \\\"hi\\\".txt", "x") + CLOSE, parts));
    CHECK(parts[0].fileName == "say \"hi\".txt");
    CHECK(split(filePart("file", "caf\xc3\xa9.txt", "x") + CLOSE, parts));
    CHECK(parts[0].fileName == "caf\xc3\xa9.txt");
    CHECK(split(filePart("file", "C:\\fakepath\\a.txt", "x") + CLOSE, parts));
    CHECK(parts[0].fileName == "C:\\fakepath\\a.txt");                    // backslashes stay
    CHECK(split(filePart("file", "", "x") + CLOSE, parts));                // filename=""
    CHECK(parts[0].hasFileName && parts[0].fileName == "");

    // Letter case, order, an unquoted value, other headers around it.
    CHECK(split("--XYZ\r\nX-Other: 1\r\ncontent-disposition: Form-Data; FileName=a.txt; NAME=f\r\n"
                "Content-Type: text/plain\r\n\r\nv\r\n--XYZ--", parts));
    CHECK(parts.size() == 1 && parts[0].name == "f" && parts[0].fileName == "a.txt");
    CHECK(split("--XYZ\r\nContent-Disposition: form-data; filename=\"a.txt\"; name=\"f\"\r\n\r\nv"
                "\r\n--XYZ--", parts));
    CHECK(parts[0].name == "f" && parts[0].fileName == "a.txt");
}

static void testBrokenBodiesAreRefused()
{
    CHECK(rejected(""));
    CHECK(rejected("just some text"));
    CHECK(rejected("--OTHER\r\nContent-Disposition: form-data; name=\"f\"\r\n\r\nv\r\n--OTHER--"));
    CHECK(rejected(filePart("file", "a.txt", "x")));                        // never closed
    CHECK(rejected("--XYZ\r\nContent-Disposition: form-data; name=\"f\"\r\n\r\nv\r\n--XYZ x\r\n"));
    CHECK(rejected("--XYZ\r\nContent-Disposition: form-data; name=\"f\"\r\nno blank line"
                   "\r\n--XYZ--"));                                          // no end of headers
    CHECK(rejected("--XYZ\r\nContent-Type: text/plain\r\n\r\nv\r\n--XYZ--"));   // no disposition
    CHECK(rejected("--XYZ\r\nContent-Disposition: attachment; name=\"f\"\r\n\r\nv\r\n--XYZ--"));
    CHECK(rejected("--XYZ\r\nContent-Disposition: form-data; filename=\"a\"\r\n\r\nv\r\n--XYZ--"));
    CHECK(rejected("--XYZ\r\nContent-Disposition: form-data; name=\"f\r\n\r\nv\r\n--XYZ--"));
    CHECK(rejected("--XYZ\r\nContent-Disposition: form-data; name=\"f\"\r\nBadHeader\r\n\r\nv"
                   "\r\n--XYZ--"));
    CHECK(rejected("--XYZ\r\n\r\ndata\r\n--XYZ--"));                        // a part without headers
    CHECK(rejected("--XYZ\r\n--XYZ--"));                                    // an empty part
    CHECK(rejected("--XYZ\nContent-Disposition: form-data; name=\"f\"\n\nv\n--XYZ--"));   // LF only
}

static void testLimits()
{
    std::vector<Multipart::Part> parts;
    std::string many;

    for (int i = 0; i < 1000; ++i)
        many += fieldPart("f", "x");
    CHECK(split(many + CLOSE, parts));
    CHECK(parts.size() == 1000);
    CHECK(rejected(many + fieldPart("f", "x") + CLOSE));                    // the 1001st part

    const std::string hugeHeader = "--XYZ\r\nContent-Disposition: form-data; name=\"f\"\r\nX-Big: "
                                   + std::string(9000, 'a') + "\r\n\r\nv\r\n--XYZ--";
    CHECK(rejected(hugeHeader));
}

static void testPartsAreOnlyWrittenOnSuccess()
{
    std::vector<Multipart::Part> parts;

    CHECK(split(fieldPart("a", "1") + CLOSE, parts));
    CHECK(parts.size() == 1);
    CHECK(!split(fieldPart("b", "2") + fieldPart("c", "3"), parts));        // not closed
    CHECK(parts.size() == 1 && parts[0].name == "a");                       // the old result stays
    CHECK(split("--XYZ--", parts));
    CHECK(parts.empty());                                                   // replaced, not appended
}

int main()
{
    testOneFile();
    testFieldsAndSeveralFiles();
    testBinaryDataSurvives();
    testEmptyAndUnusualLayouts();
    testDispositionParameters();
    testBrokenBodiesAreRefused();
    testLimits();
    testPartsAreOnlyWrittenOnSuccess();
    testPlainBoundaries();
    testOtherParametersAndLetterCase();
    testQuotedBoundaries();
    testLengthLimits();
    testMissingOrBrokenBoundaries();
    testControlCharactersAreRefused();
    testTwoBoundariesAreAmbiguous();
    testTheOutputIsOnlyWrittenOnSuccess();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
