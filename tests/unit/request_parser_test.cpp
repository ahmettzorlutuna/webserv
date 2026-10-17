// Unit tests for RequestParser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/request_parser_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/request_parser_test && ./obj/request_parser_test
//
// Every input is fed twice: all at once, and one byte at a time with a parse()
// call after each byte. A socket may split a request anywhere, so both must
// give the same result.
#include <string>

#include "check.hpp"
#include "http/RequestParser.hpp"
#include "utils/StringUtils.hpp"

static const size_t MAX_PRINTED_CHARS = 60;

// Makes "\r" and "\n" visible and cuts long inputs, for failure messages.
static std::string printable(const std::string& text)
{
    std::string result;

    for (size_t i = 0; i < text.size() && i < MAX_PRINTED_CHARS; ++i)
    {
        if (text[i] == '\r')
            result += "\\r";
        else if (text[i] == '\n')
            result += "\\n";
        else
            result += text[i];
    }
    if (text.size() > MAX_PRINTED_CHARS)
        result += "...";
    return result;
}

static void report(const std::string& what, const std::string& input, bool bytewise)
{
    std::cerr << "FAIL: " << what << " | input: " << printable(input)
              << (bytewise ? " (byte by byte)" : " (all at once)") << std::endl;
    ++g_failures;
}

static RequestParser::Status feed(RequestParser& parser, const std::string& input, bool bytewise)
{
    RequestParser::Status status = RequestParser::NEED_MORE;

    if (!bytewise)
    {
        parser.append(input.data(), input.size());
        return parser.parse();
    }
    for (size_t i = 0; i < input.size(); ++i)
    {
        parser.append(&input[i], 1);
        status = parser.parse();
    }
    return status;
}

// A valid request line: parse() keeps asking for more (the headers are missing)
// and the request holds the parts of the line.
static void expectRequestLine(const std::string& input, const std::string& method,
                              const std::string& uri, const std::string& path,
                              const std::string& query, const std::string& version)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        const RequestParser::Status status = feed(parser, input, bytewise);
        const HttpRequest& request = parser.getRequest();

        if (status != RequestParser::NEED_MORE || parser.getErrorStatus() != 0)
            report("expected NEED_MORE without an error", input, bytewise);
        if (request.getMethod() != method)
            report("method is '" + request.getMethod() + "'", input, bytewise);
        if (request.getUri() != uri)
            report("uri is '" + request.getUri() + "'", input, bytewise);
        if (request.getPath() != path)
            report("path is '" + request.getPath() + "'", input, bytewise);
        if (request.getQuery() != query)
            report("query is '" + request.getQuery() + "'", input, bytewise);
        if (request.getVersion() != version)
            report("version is '" + request.getVersion() + "'", input, bytewise);
    }
}

static void expectRejected(const std::string& input, int errorStatus)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        const RequestParser::Status status = feed(parser, input, bytewise);

        if (status != RequestParser::FAILED)
            report("expected FAILED", input, bytewise);
        else if (parser.getErrorStatus() != errorStatus)
            report("expected status " + StringUtils::toString(errorStatus)
                   + ", got " + StringUtils::toString(parser.getErrorStatus()),
                   input, bytewise);
    }
}

// Not enough bytes yet: no error, and nothing stored in the request.
static void expectNeedMore(const std::string& input)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        const RequestParser::Status status = feed(parser, input, bytewise);

        if (status != RequestParser::NEED_MORE || parser.getErrorStatus() != 0)
            report("expected NEED_MORE without an error", input, bytewise);
        if (!parser.getRequest().getMethod().empty())
            report("request must still be empty", input, bytewise);
    }
}

static void testValidRequestLines()
{
    expectRequestLine("GET /a%20b?x=1 HTTP/1.1\r\n", "GET", "/a%20b?x=1", "/a b", "x=1", "HTTP/1.1");
    expectRequestLine("GET /a/./b/../c HTTP/1.1\r\n", "GET", "/a/./b/../c", "/a/c", "", "HTTP/1.1");
    expectRequestLine("GET /dir/ HTTP/1.1\r\n", "GET", "/dir/", "/dir/", "", "HTTP/1.1");
    expectRequestLine("GET / HTTP/1.0\r\n", "GET", "/", "/", "", "HTTP/1.0");
    expectRequestLine("DELETE /uploads/a.txt HTTP/1.1\r\n", "DELETE", "/uploads/a.txt",
                      "/uploads/a.txt", "", "HTTP/1.1");
    // An encoded '?' belongs to the path; only a real '?' starts the query.
    expectRequestLine("GET /what%3F.txt HTTP/1.1\r\n", "GET", "/what%3F.txt", "/what?.txt", "", "HTTP/1.1");
    expectRequestLine("GET /a%3Fb?x=1 HTTP/1.1\r\n", "GET", "/a%3Fb?x=1", "/a?b", "x=1", "HTTP/1.1");
    // A lone "\n" ends a line too, and blank lines before the request line are skipped.
    expectRequestLine("GET / HTTP/1.1\n", "GET", "/", "/", "", "HTTP/1.1");
    expectRequestLine("\r\n\r\nGET / HTTP/1.1\r\n", "GET", "/", "/", "", "HTTP/1.1");
}

static void testBrokenRequestLines()
{
    expectRejected("get / HTTP/1.1\r\n", 400);
    expectRejected("GET\r\n", 400);
    expectRejected("GET /\r\n", 400);
    expectRejected("GET  / HTTP/1.1\r\n", 400);
    expectRejected("GET /a HTTP/1.1 extra\r\n", 400);
    expectRejected("GET a HTTP/1.1\r\n", 400);
    expectRejected("GET / FOO\r\n", 400);
    expectRejected("PATCH / HTTP/1.1\r\n", 501);
    expectRejected("FOO / HTTP/1.1\r\n", 501);
    expectRejected("GET / HTTP/2.0\r\n", 505);
}

static void testBrokenTargets()
{
    expectRejected("GET /../etc/passwd HTTP/1.1\r\n", 400);
    expectRejected("GET /a/b/../../.. HTTP/1.1\r\n", 400);
    expectRejected("GET /%2e%2e/etc HTTP/1.1\r\n", 400);
    expectRejected("GET /%zz HTTP/1.1\r\n", 400);
    expectRejected("GET /a%00b HTTP/1.1\r\n", 400);
    expectRejected("GET /a% HTTP/1.1\r\n", 400);
}

static void testPathCleaning()
{
    expectRequestLine("GET //a//b HTTP/1.1\r\n", "GET", "//a//b", "/a/b", "", "HTTP/1.1");
    expectRequestLine("GET /a/.. HTTP/1.1\r\n", "GET", "/a/..", "/", "", "HTTP/1.1");
    expectRequestLine("GET /a/b/../../c/ HTTP/1.1\r\n", "GET", "/a/b/../../c/", "/c/", "", "HTTP/1.1");
    // Names that only contain dots are ordinary names.
    expectRequestLine("GET /.../x HTTP/1.1\r\n", "GET", "/.../x", "/.../x", "", "HTTP/1.1");
    // '+' is not a space in a path, and a '%' is decoded only once.
    expectRequestLine("GET /a+b HTTP/1.1\r\n", "GET", "/a+b", "/a+b", "", "HTTP/1.1");
    expectRequestLine("GET /%2541 HTTP/1.1\r\n", "GET", "/%2541", "/%41", "", "HTTP/1.1");
    // Bytes above 127 (UTF-8) pass through untouched.
    expectRequestLine("GET /%C3%B6 HTTP/1.1\r\n", "GET", "/%C3%B6", "/\xC3\xB6", "", "HTTP/1.1");
    // A decoded "/" separates segments, so an encoded traversal is still caught.
    expectRequestLine("GET /a%2F..%2Fb HTTP/1.1\r\n", "GET", "/a%2F..%2Fb", "/b", "", "HTTP/1.1");
    expectRejected("GET /%2e%2e%2f%2e%2e%2fetc HTTP/1.1\r\n", 400);
}

static void testRequestLineLimits()
{
    // A line is "GET /" + name + " HTTP/1.1" = name + 14 characters; 8192 is the limit.
    const std::string fits = "GET /" + std::string(8178, 'a') + " HTTP/1.1\r\n";
    const std::string tooLong = "GET /" + std::string(8179, 'a') + " HTTP/1.1\r\n";

    expectRequestLine(fits, "GET", fits.substr(4, 8178 + 1), fits.substr(4, 8178 + 1), "", "HTTP/1.1");
    expectRejected(tooLong, 414);
    expectRejected("GET /" + std::string(9000, 'a') + " HTTP/1.1\r\n", 414);
    // No line end in sight and the buffer is already too big: do not wait forever.
    expectRejected("GET /" + std::string(9000, 'a'), 414);
    expectNeedMore("GET /" + std::string(8000, 'a'));
}

static void testPartialInput()
{
    expectNeedMore("");
    expectNeedMore("G");
    expectNeedMore("GET / HT");
    expectNeedMore("GET / HTTP/1.1");
    expectNeedMore("GET / HTTP/1.1\r");
    expectNeedMore("\r\n");
}

static void testFailureIsSticky()
{
    RequestParser parser;
    const std::string bad = "get / HTTP/1.1\r\n";
    const std::string good = "GET / HTTP/1.1\r\n";

    parser.append(bad.data(), bad.size());
    CHECK(parser.parse() == RequestParser::FAILED);
    parser.append(good.data(), good.size());
    CHECK(parser.parse() == RequestParser::FAILED);
    CHECK(parser.getErrorStatus() == 400);
}

static void testReset()
{
    RequestParser parser;
    const std::string bad = "get / HTTP/1.1\r\n";
    const std::string good = "POST /x HTTP/1.1\r\n";

    parser.append(bad.data(), bad.size());
    CHECK(parser.parse() == RequestParser::FAILED);
    parser.reset();
    CHECK(parser.getErrorStatus() == 0);
    parser.append(good.data(), good.size());
    CHECK(parser.parse() == RequestParser::NEED_MORE);
    CHECK(parser.getRequest().getMethod() == "POST");
    CHECK(parser.getRequest().getPath() == "/x");
}

int main()
{
    testValidRequestLines();
    testBrokenRequestLines();
    testBrokenTargets();
    testPathCleaning();
    testRequestLineLimits();
    testPartialInput();
    testFailureIsSticky();
    testReset();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
