// Unit tests for HttpResponse. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/http_response_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/http_response_test && ./obj/http_response_test
#include <ctime>
#include <string>

#include "check.hpp"
#include "http/HttpResponse.hpp"

// How many times `needle` appears in `text`.
static size_t countOf(const std::string& text, const std::string& needle)
{
    size_t count = 0;
    std::string::size_type pos = text.find(needle);

    while (pos != std::string::npos)
    {
        ++count;
        pos = text.find(needle, pos + needle.size());
    }
    return count;
}

// The value of the "Date" header of a serialized response, or "" when there is none.
static std::string dateOf(const std::string& response)
{
    const std::string::size_type start = response.find("Date: ");
    if (start == std::string::npos)
        return "";
    const std::string::size_type end = response.find("\r\n", start);
    return response.substr(start + 6, end - start - 6);
}

static void testFormatDate()
{
    CHECK(HttpResponse::formatDate(0) == "Thu, 01 Jan 1970 00:00:00 GMT");
    CHECK(HttpResponse::formatDate(951782400) == "Tue, 29 Feb 2000 00:00:00 GMT");    // leap day
    CHECK(HttpResponse::formatDate(1700000000) == "Tue, 14 Nov 2023 22:13:20 GMT");
    CHECK(HttpResponse::formatDate(1700000000).size() == 29);
}

static void testExactLayout()
{
    HttpResponse response;

    response.setStatus(200);
    response.setBody("hello", "text/plain");
    response.setHeader("Date", "Sun, 01 Jan 2023 00:00:00 GMT");   // fixed, so the text is exact
    response.setKeepAlive(false);

    CHECK(response.serialize() ==
          "HTTP/1.1 200 OK\r\n"
          "Content-Type: text/plain\r\n"
          "Date: Sun, 01 Jan 2023 00:00:00 GMT\r\n"
          "Content-Length: 5\r\n"
          "Server: webserv/1.0\r\n"
          "Connection: close\r\n"
          "\r\n"
          "hello");
}

static void testDefaultHeaders()
{
    HttpResponse response;
    response.setStatus(404);
    response.setBody("nope", "text/html");

    const std::string text = response.serialize();
    const std::string date = dateOf(text);

    CHECK(text.compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
    CHECK(countOf(text, "Content-Length: 4\r\n") == 1);
    CHECK(countOf(text, "Server: webserv/1.0\r\n") == 1);
    CHECK(countOf(text, "Connection: close\r\n") == 1);
    CHECK(countOf(text, "Date: ") == 1);
    CHECK(date.size() == 29 && date[3] == ',' && date.compare(25, 4, " GMT") == 0);
    CHECK(text.find("\r\n\r\nnope") == text.size() - 8);              // the body ends it
}

static void testKeepAlive()
{
    HttpResponse response;

    response.setKeepAlive(true);
    CHECK(countOf(response.serialize(), "Connection: keep-alive\r\n") == 1);
    CHECK(countOf(response.serialize(), "Connection: close\r\n") == 0);
    response.setKeepAlive(false);
    CHECK(countOf(response.serialize(), "Connection: close\r\n") == 1);
}

static void testHeadersFromHandlersAreChecked()
{
    HttpResponse response;

    response.setBody("abc", "text/plain");
    response.setHeader("Content-Length", "999");     // a wrong value from a handler or a script
    response.addHeader("connection", "keep-alive");  // we decide this one ourselves
    response.setKeepAlive(false);

    const std::string text = response.serialize();

    CHECK(countOf(text, "Content-Length: ") == 1);
    CHECK(countOf(text, "Content-Length: 3\r\n") == 1);
    CHECK(countOf(text, "onnection: ") == 1);        // "Connection" or "connection"
    CHECK(countOf(text, "Connection: close\r\n") == 1);
}

static void testHeadersFromHandlersWeKeep()
{
    HttpResponse response;

    response.setHeader("Date", "Mon, 02 Jan 2023 00:00:00 GMT");
    response.setHeader("Server", "my-script/2.0");
    response.addHeader("Set-Cookie", "a=1");
    response.addHeader("Set-Cookie", "b=2");

    const std::string text = response.serialize();

    CHECK(countOf(text, "Date: ") == 1);
    CHECK(countOf(text, "Date: Mon, 02 Jan 2023 00:00:00 GMT\r\n") == 1);
    CHECK(countOf(text, "Server: ") == 1);
    CHECK(countOf(text, "Server: my-script/2.0\r\n") == 1);
    CHECK(countOf(text, "Set-Cookie: a=1\r\n") == 1);
    CHECK(countOf(text, "Set-Cookie: b=2\r\n") == 1);
}

static void testBodies()
{
    HttpResponse empty;
    HttpResponse binary;
    const std::string bytes = std::string("a\0b\r\n", 5) + "\xff";

    CHECK(countOf(empty.serialize(), "Content-Length: 0\r\n") == 1);
    CHECK(empty.serialize().compare(empty.serialize().size() - 4, 4, "\r\n\r\n") == 0);

    binary.setBody(bytes, "application/octet-stream");
    const std::string text = binary.serialize();
    CHECK(countOf(text, "Content-Length: 6\r\n") == 1);
    CHECK(text.compare(text.size() - 6, 6, bytes) == 0);              // the bytes arrive intact
}

static void testReasonPhrases()
{
    HttpResponse response;

    response.setStatus(201);
    CHECK(response.serialize().compare(0, 20, "HTTP/1.1 201 Created") == 0);
    response.setStatus(204);
    CHECK(response.serialize().compare(0, 24, "HTTP/1.1 204 No Content\r") == 0);
    response.setStatus(299);
    CHECK(response.serialize().compare(0, 20, "HTTP/1.1 299 Unknown") == 0);
    // Statuses a CGI script may choose for itself.
    const int codes[] = {202, 401, 409, 410, 415};
    const char* const lines[] = {"HTTP/1.1 202 Accepted\r\n", "HTTP/1.1 401 Unauthorized\r\n",
                                 "HTTP/1.1 409 Conflict\r\n",
                                 "HTTP/1.1 410 Gone\r\n",
                                 "HTTP/1.1 415 Unsupported Media Type\r\n"};
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); ++i)
    {
        response.setStatus(codes[i]);
        CHECK(response.serialize().find(lines[i]) == 0);
    }
}

static void testHeadOnlyResponse()
{
    HttpResponse response;

    response.setStatus(200);
    response.setBody("hello", "text/plain");
    response.setHeader("Date", "Sun, 01 Jan 2023 00:00:00 GMT");   // fixed, so the text is exact
    response.setKeepAlive(false);
    CHECK(!response.isHeadOnly());                                  // a normal answer by default

    response.setHeadOnly(true);
    CHECK(response.isHeadOnly());
    // The answer to a HEAD request: the same headers, Content-Length of the body that would
    // have been sent, and nothing after the empty line.
    CHECK(response.serialize() ==
          "HTTP/1.1 200 OK\r\n"
          "Content-Type: text/plain\r\n"
          "Date: Sun, 01 Jan 2023 00:00:00 GMT\r\n"
          "Content-Length: 5\r\n"
          "Server: webserv/1.0\r\n"
          "Connection: close\r\n"
          "\r\n");
    CHECK(response.getBody() == "hello");                           // the body itself is kept

    response.setHeadOnly(false);
    CHECK(response.serialize().find("\r\n\r\nhello") != std::string::npos);
}

static void testHeadOnlyWithoutBodyOrWithAnErrorPage()
{
    HttpResponse empty;
    HttpResponse notFound;

    empty.setHeadOnly(true);
    CHECK(countOf(empty.serialize(), "Content-Length: 0\r\n") == 1);
    CHECK(empty.serialize().compare(empty.serialize().size() - 4, 4, "\r\n\r\n") == 0);

    notFound.setStatus(404);
    notFound.setBody("<h1>nope</h1>", "text/html");
    notFound.setHeadOnly(true);
    CHECK(notFound.serialize().compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
    CHECK(countOf(notFound.serialize(), "Content-Length: 13\r\n") == 1);
    CHECK(notFound.serialize().find("nope") == std::string::npos);
}

static void testCopiesKeepTheHeadOnlyFlag()
{
    HttpResponse original;
    HttpResponse assigned;

    original.setBody("abc", "text/plain");
    original.setHeadOnly(true);

    const HttpResponse copy(original);
    CHECK(copy.isHeadOnly());
    CHECK(copy.serialize().find("abc") == std::string::npos);

    assigned = original;
    CHECK(assigned.isHeadOnly());
    CHECK(assigned.serialize().find("abc") == std::string::npos);

    assigned = HttpResponse();                      // assigning a normal one clears it again
    CHECK(!assigned.isHeadOnly());
}

// takeBody() is setBody() for a body that may be big: the bytes are not copied, the string
// of the caller gives its memory to the response.
static void testTakeBodyMovesTheBody()
{
    HttpResponse      response;
    std::string       body(100000, 'x');
    const char* const memory = body.data();

    response.takeBody(body, "application/octet-stream");
    CHECK(response.getBody().size() == 100000);
    CHECK(response.getBody().data() == memory);                 // the same memory: no copy
    CHECK(body.empty());                                        // what the response held before
    CHECK(countOf(response.serialize(), "Content-Type: application/octet-stream\r\n") == 1);
    CHECK(countOf(response.serialize(), "Content-Length: 100000\r\n") == 1);

    // A second body replaces the first one, and the caller gets the old one back.
    std::string second = "new";
    response.takeBody(second, "text/plain");
    CHECK(response.getBody() == "new");
    CHECK(second.size() == 100000);
    CHECK(countOf(response.serialize(), "Content-Type: ") == 1);
}

// swap() exchanges two whole responses: status, headers, body and both flags.
static void testSwapExchangesEverything()
{
    HttpResponse first;
    HttpResponse second;

    first.setStatus(404);
    first.setHeader("X-First", "1");
    first.setBody(std::string(100000, 'a'), "text/plain");
    first.setKeepAlive(true);
    first.setHeadOnly(true);
    second.setStatus(201);
    second.setBody("b", "text/html");
    const char* const memory = first.getBody().data();
    const std::string firstBytes = first.serialize();
    const std::string secondBytes = second.serialize();

    first.swap(second);
    CHECK(second.getStatus() == 404 && second.isKeepAlive() && second.isHeadOnly());
    CHECK(second.getBody().data() == memory);                   // moved, not copied
    CHECK(first.getStatus() == 201 && !first.isKeepAlive() && !first.isHeadOnly());
    CHECK(first.getBody() == "b");
    // Only the Date could differ, and not within one test.
    CHECK(second.serialize() == firstBytes);
    CHECK(first.serialize() == secondBytes);
}

static void testNoContentHasNoLengthAndNoBody()
{
    HttpResponse response;

    response.setStatus(204);
    response.setBody("must not be sent", "text/plain");
    const std::string text = response.serialize();

    CHECK(text.find("HTTP/1.1 204 No Content\r\n") == 0);
    CHECK(text.find("Content-Length") == std::string::npos);    // RFC 9110: not in a 204
    CHECK(text.find("must not be sent") == std::string::npos);
    CHECK(text.find("Connection: ") != std::string::npos);
    CHECK(text.substr(text.size() - 4) == "\r\n\r\n");          // headers end the message
}

int main()
{
    testFormatDate();
    testExactLayout();
    testDefaultHeaders();
    testKeepAlive();
    testHeadersFromHandlersAreChecked();
    testHeadersFromHandlersWeKeep();
    testBodies();
    testReasonPhrases();
    testHeadOnlyResponse();
    testHeadOnlyWithoutBodyOrWithAnErrorPage();
    testCopiesKeepTheHeadOnlyFlag();
    testTakeBodyMovesTheBody();
    testSwapExchangesEverything();
    testNoContentHasNoLengthAndNoBody();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
