// Unit tests for CgiResponseParser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/cgi_response_parser_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/cgi_response_parser_test && ./obj/cgi_response_parser_test
#include <string>

#include "cgi/CgiResponseParser.hpp"
#include "check.hpp"
#include "http/HttpResponse.hpp"

static bool hasHeaderLine(const HttpResponse& response, const std::string& line)
{
    return response.serialize().find("\r\n" + line + "\r\n") != std::string::npos;
}

static size_t countOf(const std::string& text, const std::string& needle)
{
    size_t count = 0;

    for (size_t pos = text.find(needle); pos != std::string::npos;
         pos = text.find(needle, pos + needle.size()))
        ++count;
    return count;
}

// Parses `raw`; `ok` tells whether the output was accepted. (The parser takes the body out
// of the string it is given, so it gets its own one.)
static HttpResponse parse(const std::string& raw, bool& ok)
{
    HttpResponse response;
    std::string  output = raw;

    ok = CgiResponseParser::parse(output, response);
    return response;
}

static bool accepted(const std::string& raw)
{
    bool ok = false;

    parse(raw, ok);
    return ok;
}

static void testAPlainAnswer()
{
    bool ok = false;
    const HttpResponse response = parse("Content-Type: text/plain\r\n\r\nhi", ok);

    CHECK(ok);
    CHECK(response.getStatus() == 200);
    CHECK(response.getBody() == "hi");
    CHECK(hasHeaderLine(response, "Content-Type: text/plain"));
    CHECK(hasHeaderLine(response, "Content-Length: 2"));
}

static void testPythonPrintUsesOnlyLineFeeds()
{
    bool ok = false;
    const HttpResponse response = parse("Content-Type: text/plain\n\nhi\n", ok);

    CHECK(ok);
    CHECK(response.getBody() == "hi\n");
    CHECK(hasHeaderLine(response, "Content-Type: text/plain"));
}

static void testTheStatusHeaderSetsTheCode()
{
    bool ok = false;
    HttpResponse response = parse("Status: 404 Not Found\n\nx", ok);

    CHECK(ok);
    CHECK(response.getStatus() == 404);
    CHECK(response.getBody() == "x");
    CHECK(hasHeaderLine(response, "Content-Type: text/html"));        // none sent: the default
    CHECK(!hasHeaderLine(response, "Status: 404 Not Found"));         // it is not a real header

    response = parse("Status: 201\r\nContent-Type: text/plain\r\n\r\n", ok);
    CHECK(ok);
    CHECK(response.getStatus() == 201);                               // the reason is optional
    CHECK(response.getBody().empty());

    response = parse("status: 500\ncontent-type: text/plain\n\nx", ok);   // names: any case
    CHECK(ok);
    CHECK(response.getStatus() == 500);
    CHECK(hasHeaderLine(response, "Content-Type: text/plain"));
}

static void testAStatusThatIsNotAnAnswerIsABadGateway()
{
    CHECK(!accepted("Status: abc\n\nx"));
    CHECK(!accepted("Status:\n\nx"));
    CHECK(!accepted("Status: 404x\n\nx"));          // digits, then something that is not a space
    CHECK(!accepted("Status: 99\n\nx"));
    CHECK(!accepted("Status: 1000\n\nx"));
    CHECK(!accepted("Status: 600\n\nx"));
    CHECK(!accepted("Status: 100 Continue\n\nx"));  // 1xx is never the final answer
    CHECK(accepted("Status: 200 OK\n\nx"));
    CHECK(accepted("Status: 599\n\nx"));
}

static void testALocationWithoutAStatusIsARedirect()
{
    bool ok = false;
    HttpResponse response = parse("Location: /elsewhere\n\n", ok);

    CHECK(ok);
    CHECK(response.getStatus() == 302);
    CHECK(hasHeaderLine(response, "Location: /elsewhere"));

    response = parse("Status: 301 Moved Permanently\nLocation: /new\n\n", ok);
    CHECK(ok);
    CHECK(response.getStatus() == 301);                               // the script decides
}

static void testSeveralHeadersWithTheSameNameAreKept()
{
    bool ok = false;
    const HttpResponse response =
        parse("Content-Type: text/plain\nSet-Cookie: a=1\nSet-Cookie: b=2\n\nx", ok);

    CHECK(ok);
    CHECK(hasHeaderLine(response, "Set-Cookie: a=1"));
    CHECK(hasHeaderLine(response, "Set-Cookie: b=2"));
}

static void testHeadersThatWouldBreakTheMessageAreDropped()
{
    bool ok = false;
    const HttpResponse response = parse("Content-Type: text/plain\nContent-Length: 999\n"
                                        "Transfer-Encoding: chunked\nX-Mine: yes\n\nhi", ok);
    const std::string text = response.serialize();

    CHECK(ok);
    CHECK(countOf(text, "Content-Length: ") == 1);                    // ours, not the script's
    CHECK(hasHeaderLine(response, "Content-Length: 2"));
    CHECK(text.find("Transfer-Encoding") == std::string::npos);
    CHECK(hasHeaderLine(response, "X-Mine: yes"));                    // the others stay
}

static void testSpacesAroundTheValueAreIgnored()
{
    bool ok = false;
    const HttpResponse response = parse("Content-Type:   text/plain  \nX-A:b\n\nx", ok);

    CHECK(ok);
    CHECK(hasHeaderLine(response, "Content-Type: text/plain"));
    CHECK(hasHeaderLine(response, "X-A: b"));
    CHECK(accepted("X-Empty:\n\nx"));                                 // an empty value is legal
}

static void testTheBodyStartsAfterTheFirstEmptyLine()
{
    bool ok = false;
    HttpResponse response = parse("Content-Type: text/plain\n\na\n\nb\r\n\r\nc", ok);

    CHECK(ok);
    CHECK(response.getBody() == "a\n\nb\r\n\r\nc");                   // later empty lines are body

    // The headers end at the first empty line, whichever kind it is.
    response = parse("Content-Type: text/plain\n\nbody\r\n\r\nmore", ok);
    CHECK(ok);
    CHECK(response.getBody() == "body\r\n\r\nmore");
    response = parse("Content-Type: text/plain\r\n\r\nbody\n\nmore", ok);
    CHECK(ok);
    CHECK(response.getBody() == "body\n\nmore");

    std::string image = "Content-Type: image/png\n\n";
    image += '\0';
    image += '\x01';
    image += '\xff';
    response = parse(image, ok);
    CHECK(ok);
    CHECK(response.getBody().size() == 3);                            // binary bytes are kept
    CHECK(response.getBody()[0] == '\0');
}

static void testOutputThatIsNotAnAnswerIsABadGateway()
{
    CHECK(!accepted(""));                                             // the script printed nothing
    CHECK(!accepted("Content-Type: text/plain"));                     // no empty line at all
    CHECK(!accepted("Content-Type: text/plain\r\n"));
    CHECK(!accepted("hello world"));                                  // a body without headers
    CHECK(!accepted("\n\nbody"));                                     // an empty header block
    CHECK(!accepted("\r\n\r\nbody"));
    CHECK(!accepted("Content-Type: text/plain\nnot a header line\n\nx"));
    CHECK(!accepted("Content-Type: text/plain\n  folded\n\nx"));      // obsolete line folding
    CHECK(!accepted("Bad Name: x\n\nx"));                             // a space inside the name
    CHECK(!accepted(": no name\n\nx"));
    CHECK(!accepted("X-A: a\x01" "b\n\nx"));                          // a control character
    CHECK(!accepted("X-A: a\rb\n\nx"));                               // a lone CR is not allowed
}

static void testAFailureLeavesTheResponseAsItWas()
{
    HttpResponse response;
    std::string  output = "Status: 404\nbogus\n\nx";

    response.setStatus(418);
    CHECK(!CgiResponseParser::parse(output, response));
    CHECK(response.getStatus() == 418);
    CHECK(response.getBody().empty());
    CHECK(output == "Status: 404\nbogus\n\nx");    // and the output too
}

// The body is not copied: the string that held the output gives its memory to the response.
// (A copy would get an address of its own.)
static void testTheBodyIsMovedOutOfTheOutput()
{
    const std::string body(1000000, 'x');
    std::string       output = "Content-Type: text/plain\r\n\r\n" + body;
    const char* const memory = output.data();
    HttpResponse      response;

    CHECK(CgiResponseParser::parse(output, response));
    CHECK(response.getBody() == body);
    CHECK(response.getBody().data() == memory);
    CHECK(output.empty());
}

int main()
{
    testAPlainAnswer();
    testPythonPrintUsesOnlyLineFeeds();
    testTheStatusHeaderSetsTheCode();
    testAStatusThatIsNotAnAnswerIsABadGateway();
    testALocationWithoutAStatusIsARedirect();
    testSeveralHeadersWithTheSameNameAreKept();
    testHeadersThatWouldBreakTheMessageAreDropped();
    testSpacesAroundTheValueAreIgnored();
    testTheBodyStartsAfterTheFirstEmptyLine();
    testOutputThatIsNotAnAnswerIsABadGateway();
    testAFailureLeavesTheResponseAsItWas();
    testTheBodyIsMovedOutOfTheOutput();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
