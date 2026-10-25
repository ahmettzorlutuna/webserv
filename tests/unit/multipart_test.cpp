// Unit tests for the multipart/form-data helpers. Run them from the repository root:
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/multipart_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/multipart_test && ./obj/multipart_test
#include <string>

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

int main()
{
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
