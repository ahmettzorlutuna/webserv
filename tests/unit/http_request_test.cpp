// Unit tests for HttpRequest. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/http_request_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/http_request_test && ./obj/http_request_test
#include <iostream>
#include <string>

#include "check.hpp"
#include "http/HttpRequest.hpp"

// Whether a request of this version, with this Connection header, keeps its connection open.
static bool keepsAlive(const std::string& version, const std::string& connection)
{
    HttpRequest request;

    request.setVersion(version);
    if (!connection.empty())
        request.setHeader("Connection", connection);
    return request.isKeepAlive();
}

static void testHttp11StaysOpenUnlessToldToClose()
{
    CHECK(keepsAlive("HTTP/1.1", ""));
    CHECK(keepsAlive("HTTP/1.1", "keep-alive"));
    CHECK(keepsAlive("HTTP/1.1", "upgrade"));
    CHECK(!keepsAlive("HTTP/1.1", "close"));
    CHECK(!keepsAlive("HTTP/1.1", "Close"));
    CHECK(!keepsAlive("HTTP/1.1", "CLOSE"));
}

static void testHttp10ClosesUnlessAskedToStay()
{
    CHECK(!keepsAlive("HTTP/1.0", ""));
    CHECK(!keepsAlive("HTTP/1.0", "close"));
    CHECK(!keepsAlive("HTTP/1.0", "upgrade"));
    CHECK(keepsAlive("HTTP/1.0", "keep-alive"));
    CHECK(keepsAlive("HTTP/1.0", "Keep-Alive"));
}

// The header is a list of words: "close" counts wherever it stands, and it wins over
// "keep-alive". A word that only contains "close" is another word.
static void testTheConnectionHeaderIsAList()
{
    CHECK(!keepsAlive("HTTP/1.1", "close, TE"));
    CHECK(!keepsAlive("HTTP/1.1", "TE, close"));
    CHECK(!keepsAlive("HTTP/1.1", "TE,close"));
    CHECK(!keepsAlive("HTTP/1.1", " TE ,  Close  "));
    CHECK(!keepsAlive("HTTP/1.1", "keep-alive, close"));
    CHECK(keepsAlive("HTTP/1.1", "closed"));
    CHECK(keepsAlive("HTTP/1.1", "not-close, TE"));
    CHECK(keepsAlive("HTTP/1.1", ","));

    CHECK(keepsAlive("HTTP/1.0", "TE, keep-alive"));
    CHECK(keepsAlive("HTTP/1.0", "keep-alive,TE"));
    CHECK(!keepsAlive("HTTP/1.0", "keep-alive, close"));
    CHECK(!keepsAlive("HTTP/1.0", "keep-alives"));
}

static void testHeaderNamesIgnoreTheLetterCase()
{
    HttpRequest request;

    request.setHeader("Content-TYPE", "text/plain");
    CHECK(request.hasHeader("content-type"));
    CHECK(request.hasHeader("CONTENT-TYPE"));
    CHECK(request.getHeader("Content-Type") == "text/plain");
    CHECK(request.getHeader("Missing") == "");
    CHECK(!request.hasHeader("Missing"));
}

int main()
{
    testHttp11StaysOpenUnlessToldToClose();
    testHttp10ClosesUnlessAskedToStay();
    testTheConnectionHeaderIsAList();
    testHeaderNamesIgnoreTheLetterCase();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
