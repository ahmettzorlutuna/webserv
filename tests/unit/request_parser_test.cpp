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
        const unsigned char byte = static_cast<unsigned char>(text[i]);

        if (text[i] == '\r')
            result += "\\r";
        else if (text[i] == '\n')
            result += "\\n";
        else if (byte < 0x20 || byte == 0x7f)
            result += "\\x" + StringUtils::toString(static_cast<int>(byte >> 4))
                    + StringUtils::toString(static_cast<int>(byte & 0x0f));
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

// Feeds the input like Client does. When parse() reports HEADERS_DONE, the caller would
// route the request and set the body limit; then it calls parse() again. `headersDone`
// counts how many times HEADERS_DONE came; `bodyLimit` (0 = none) is set at that moment.
static RequestParser::Status feed(RequestParser& parser, const std::string& input,
                                  bool bytewise, int* headersDone = NULL,
                                  size_t bodyLimit = 0)
{
    RequestParser::Status status = RequestParser::NEED_MORE;
    const size_t step = bytewise ? 1 : input.size();

    for (size_t pos = 0; pos < input.size(); pos += step)
    {
        parser.append(&input[pos], step);
        status = parser.parse();
        if (status == RequestParser::HEADERS_DONE)
        {
            if (headersDone)
                ++*headersDone;
            parser.setBodyLimit(bodyLimit);
            status = parser.parse();
        }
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

static void expectRejected(const std::string& input, int errorStatus, size_t bodyLimit = 0)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        const RequestParser::Status status = feed(parser, input, bytewise, NULL, bodyLimit);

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

// Not enough bytes yet for the whole request, but nothing wrong so far.
static void expectIncomplete(const std::string& input)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        const RequestParser::Status status = feed(parser, input, bytewise);

        if (status != RequestParser::NEED_MORE || parser.getErrorStatus() != 0)
            report("expected NEED_MORE without an error", input, bytewise);
    }
}

// A complete request: HEADERS_DONE comes exactly once, then DONE. `name` and `value` are
// one header the request must hold (pass "" as name to skip); `body` is the body it must hold.
static void expectDone(const std::string& input, const std::string& name,
                       const std::string& value, const std::string& body = "",
                       size_t bodyLimit = 0)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool bytewise = (mode == 1);
        RequestParser parser;
        int headersDone = 0;
        const RequestParser::Status status = feed(parser, input, bytewise, &headersDone, bodyLimit);
        const std::string actual = parser.getRequest().getHeader(name);

        if (status != RequestParser::DONE || parser.getErrorStatus() != 0)
            report("expected DONE without an error", input, bytewise);
        if (headersDone != 1)
            report("HEADERS_DONE came " + StringUtils::toString(headersDone) + " times",
                   input, bytewise);
        if (!name.empty() && actual != value)
            report("header " + name + " is '" + actual + "'", input, bytewise);
        if (parser.getRequest().getBody() != body)
            report("body is '" + printable(parser.getRequest().getBody()) + "'", input, bytewise);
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

static void testControlCharactersInTarget()
{
    // Raw control bytes: a NUL would cut the path short for every C function that
    // reads it later, and a tab or DEL has no place in a URL.
    expectRejected("GET /a" + std::string(1, '\0') + "b HTTP/1.1\r\n", 400);
    expectRejected("GET /a" + std::string(1, '\x01') + "b HTTP/1.1\r\n", 400);
    expectRejected("GET /a" + std::string(1, '\x7f') + "b HTTP/1.1\r\n", 400);
    expectRejected("GET /a\tb HTTP/1.1\r\n", 400);

    // Escapes that stand for a control character, "%0d%0a" being the header-injection one.
    expectRejected("GET /a%00b HTTP/1.1\r\n", 400);
    expectRejected("GET /a%0d%0aSet-Cookie:x HTTP/1.1\r\n", 400);
    expectRejected("GET /a%0Ab HTTP/1.1\r\n", 400);
    expectRejected("GET /a%09b HTTP/1.1\r\n", 400);
    expectRejected("GET /a%1fb HTTP/1.1\r\n", 400);
    expectRejected("GET /a%7Fb HTTP/1.1\r\n", 400);

    // These are fine: a space, '~' and bytes above 127.
    expectRequestLine("GET /a%20b HTTP/1.1\r\n", "GET", "/a%20b", "/a b", "", "HTTP/1.1");
    expectRequestLine("GET /a%7eb HTTP/1.1\r\n", "GET", "/a%7eb", "/a~b", "", "HTTP/1.1");
    expectRequestLine("GET /a%80" "b HTTP/1.1\r\n", "GET", "/a%80" "b", "/a\x80" "b", "", "HTTP/1.1");
}

static void testLeadingBlankLines()
{
    std::string eight;

    for (int i = 0; i < 8; ++i)
        eight += "\r\n";
    expectRequestLine(eight + "GET / HTTP/1.1\r\n", "GET", "/", "/", "", "HTTP/1.1");
    expectRejected(eight + "\r\n" + "GET / HTTP/1.1\r\n", 400);             // the 9th one is too many
    expectRejected(std::string(9, '\n') + "GET / HTTP/1.1\r\n", 400);
    expectRejected(std::string(100000, '\n'), 400);                         // endless blank lines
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

static void testHeaders()
{
    expectDone("GET / HTTP/1.1\r\nHost: a\r\n\r\n", "Host", "a");
    expectDone("GET / HTTP/1.1\r\nHost:   a.com:8080  \r\nUser-Agent: curl\r\n\r\n",
               "Host", "a.com:8080");
    expectDone("GET / HTTP/1.1\r\nHost: a\r\nAccept: x\r\nACCEPT: y\r\n\r\n", "accept", "x, y");
    expectDone("GET / HTTP/1.1\nHost: a\n\n", "host", "a");        // lone "\n" line ends
    expectDone("GET / HTTP/1.0\r\n\r\n", "", "");                  // 1.0 needs no Host
    expectDone("DELETE /x HTTP/1.1\r\nHost: a\r\n\r\n", "", "");
    expectDone("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 0\r\n\r\n", "content-length", "0");

    expectIncomplete("GET / HTTP/1.1\r\nHos");
    expectIncomplete("GET / HTTP/1.1\r\nHost: a\r\n");
    expectIncomplete("GET / HTTP/1.1\r\nHost: a\r\n\r");
}

static void testBadHeaders()
{
    expectRejected("GET / HTTP/1.1\r\n\r\n", 400);                              // no Host
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400);
    expectRejected("GET / HTTP/1.1\r\nhost: a\r\nHOST: a\r\n\r\n", 400);        // letter case
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\nBadHeader\r\n\r\n", 400);      // no colon
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\n Folded: x\r\n\r\n", 400);     // starts with space
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\nHo st: x\r\n\r\n", 400);
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\nHost : x\r\n\r\n", 400);       // space before ':'
    expectRejected("GET / HTTP/1.1\r\nHost: a\r\n: x\r\n\r\n", 400);            // empty name
}

static void testHeaderNames()
{
    const std::string host = "GET / HTTP/1.1\r\nHost: a\r\n";

    // A name is a "token": letters, digits and !#$%&'*+-.^_`|~ . An underscore is allowed
    // here; the CGI layer has to be careful with it (X_Foo and X-Foo become the same variable).
    expectDone(host + "X_Foo: v\r\n\r\n", "x_foo", "v");
    expectDone(host + "X-Real-IP: 1\r\n\r\n", "x-real-ip", "1");
    expectDone(host + "!#$%&'*+-.^_`|~: v\r\n\r\n", "!#$%&'*+-.^_`|~", "v");

    expectRejected(host + "A=b: v\r\n\r\n", 400);
    expectRejected(host + "X(Y): v\r\n\r\n", 400);
    expectRejected(host + "X,Y: v\r\n\r\n", 400);
    expectRejected(host + "X/Y: v\r\n\r\n", 400);
    expectRejected(host + "X;Y: v\r\n\r\n", 400);
    expectRejected(host + "X<Y>: v\r\n\r\n", 400);
    expectRejected(host + "X?Y: v\r\n\r\n", 400);
    expectRejected(host + "X@Y: v\r\n\r\n", 400);
    expectRejected(host + "X[Y]: v\r\n\r\n", 400);
    expectRejected(host + "X{Y}: v\r\n\r\n", 400);
    expectRejected(host + "X\\Y: v\r\n\r\n", 400);
    expectRejected(host + "X\"Y: v\r\n\r\n", 400);
    expectRejected(host + "X" + std::string(1, '\0') + "Y: v\r\n\r\n", 400);
    expectRejected(host + "X" + std::string(1, '\x01') + "Y: v\r\n\r\n", 400);
    expectRejected(host + "X" + std::string(1, '\x80') + "Y: v\r\n\r\n", 400);
}

static void testHeaderValues()
{
    const std::string host = "GET / HTTP/1.1\r\nHost: a\r\n";

    // A tab inside a value is fine, and so are bytes above 127; the value can be empty.
    expectDone(host + "X: a\tb\r\n\r\n", "x", "a\tb");
    expectDone(host + "X: caf\xc3\xa9\r\n\r\n", "x", "caf\xc3\xa9");
    expectDone(host + "X:\r\n\r\n", "x", "");

    expectRejected(host + "X: a" + std::string(1, '\0') + "b\r\n\r\n", 400);
    expectRejected(host + "X: a" + std::string(1, '\x01') + "b\r\n\r\n", 400);
    expectRejected(host + "X: a" + std::string(1, '\x7f') + "b\r\n\r\n", 400);
    expectRejected(host + "X: a\rb\r\n\r\n", 400);                     // a lone CR inside
    expectRejected("GET / HTTP/1.1\r\nHost: a" + std::string(1, '\0') + "b\r\n\r\n", 400);
}

static void testHeaderCount()
{
    std::string hundred = "GET / HTTP/1.1\r\nHost: a\r\n";       // Host is the first of 100

    for (int i = 0; i < 99; ++i)
        hundred += "X-" + StringUtils::toString(i) + ": v\r\n";
    expectDone(hundred + "\r\n", "", "");
    expectRejected(hundred + "X-last: v\r\n\r\n", 431);          // the 101st header
}

static void testHttp10Chunked()
{
    expectRejected("POST /x HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 400);
    expectRejected("POST /x HTTP/1.0\r\nTransfer-Encoding: gzip\r\n\r\n", 400);
    expectDone("POST /x HTTP/1.0\r\nContent-Length: 2\r\n\r\nhi", "", "", "hi");   // 1.0 is fine
}

static void testBodyRules()
{
    // Neither a length nor a coding: a request without a body, also for POST (nginx answers
    // such a POST like any other; a 411 would hide the 405 of a location without POST).
    expectDone("POST /x HTTP/1.1\r\nHost: a\r\n\r\n", "Host", "a");
    expectDone("POST /x HTTP/1.0\r\n\r\n", "", "");
    expectRejected("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: abc\r\n\r\n", 400);
    expectRejected("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\n", 400);
    expectRejected("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n"
                   "Transfer-Encoding: chunked\r\n\r\n", 400);
    expectRejected("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n"
                   "Transfer-Encoding: gzip\r\n\r\n", 400);                     // both: 400, not 501
    expectRejected("POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501);

    // The headers are fine; now the parser waits for a body that has not come yet.
    expectIncomplete("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\n");
    expectIncomplete("POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n");
}

static void testHeaderLimits()
{
    // The header block counts every header line and the final blank line:
    // "Host: a\r\n" (9) + "X: " + n + "\r\n" + "\r\n" (2) = n + 16 bytes; the limit is 32768.
    const std::string prefix = "GET / HTTP/1.1\r\nHost: a\r\nX: ";

    expectDone(prefix + std::string(32752, 'a') + "\r\n\r\n", "", "");
    expectRejected(prefix + std::string(32753, 'a') + "\r\n\r\n", 431);
    expectRejected(prefix + std::string(40000, 'a'), 431);        // no line end in sight
    expectIncomplete(prefix + std::string(30000, 'a'));
}

static void testContentLengthBody()
{
    const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: ";

    expectDone(head + "5\r\n\r\nhello", "", "", "hello");
    expectDone("GET /x HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nabc", "", "", "abc");
    // The body is binary: a '\0' byte must not cut it short.
    expectDone(head + "3\r\n\r\n" + std::string("a\0b", 3), "", "", std::string("a\0b", 3));
    // The body may look like HTTP; it is still only the body.
    expectDone(head + "18\r\n\r\nGET / HTTP/1.1\r\n\r\n", "", "", "GET / HTTP/1.1\r\n\r\n");
    expectIncomplete(head + "5\r\n\r\nhel");
    expectIncomplete(head + "5\r\n\r\n");
}

static void testBodyLimit()
{
    const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: ";

    expectDone(head + "5\r\n\r\nhello", "", "", "hello", 5);          // exactly at the limit
    expectDone(head + "5\r\n\r\nhello", "", "", "hello", 1000);
    expectDone(head + "5\r\n\r\nhello", "", "", "hello", 0);          // 0 = no limit
    expectRejected(head + "5\r\n\r\nhello", 413, 4);
    // The announced length alone is enough: no body byte has to arrive first.
    expectRejected(head + "5\r\n\r\n", 413, 4);
    expectRejected(head + "50000000\r\n\r\n", 413, 1048576);
}

static void testChunkedBody()
{
    const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";

    expectDone(head + "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n", "", "", "hello world");
    expectDone(head + "0\r\n\r\n", "", "", "");
    expectDone(head + "5;name=value\r\nhello\r\n0\r\n\r\n", "", "", "hello");   // extension ignored
    expectDone(head + "a\r\n0123456789\r\n0\r\n\r\n", "", "", "0123456789");   // sizes are hex
    expectDone(head + "A\r\n0123456789\r\n0\r\n\r\n", "", "", "0123456789");
    expectDone(head + "1F\r\n" + std::string(31, 'x') + "\r\n0\r\n\r\n", "", "", std::string(31, 'x'));
    expectDone(head + "3\r\nabc\r\n0\r\nX-Trailer: 1\r\nY: 2\r\n\r\n", "", "", "abc");   // trailers ignored
    expectDone(head + "3\r\n" + std::string("a\0b", 3) + "\r\n0\r\n\r\n", "", "", std::string("a\0b", 3));
    // The size decides where a chunk ends, not what the data looks like.
    expectDone(head + "5\r\n\r\n0\r\n\r\n0\r\n\r\n", "", "", "\r\n0\r\n");

    expectIncomplete(head);
    expectIncomplete(head + "5");
    expectIncomplete(head + "5\r\nhel");
    expectIncomplete(head + "5\r\nhello");
    expectIncomplete(head + "5\r\nhello\r\n");
    expectIncomplete(head + "5\r\nhello\r\n0\r\n");
    expectIncomplete(head + "5\r\nhello\r\n0\r\n\r");
}

static void testBrokenChunkedBody()
{
    const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";

    expectRejected(head + "zz\r\nhello\r\n0\r\n\r\n", 400);              // size is not hex
    expectRejected(head + "\r\n", 400);                                   // empty size line
    expectRejected(head + "-1\r\n", 400);
    expectRejected(head + "5 5\r\nhello\r\n0\r\n\r\n", 400);
    expectRejected(head + "ffffffffffffffffffff\r\nx", 400);             // too big for a number
    expectRejected(head + "5\r\nhelloXX0\r\n\r\n", 400);                  // no CRLF after the data
    expectRejected(head + "5\r\nhello\n0\r\n\r\n", 400);                  // a lone "\n" is not enough
    expectRejected(head + "5;" + std::string(2000, 'a') + "\r\n", 400);   // size line too long
    expectRejected(head + "5;" + std::string(2000, 'a'), 400);            // ... and never ends
    expectRejected(head + "0\r\nX: " + std::string(40000, 'a') + "\r\n\r\n", 431);   // huge trailer
}

static void testChunkedBodyLimit()
{
    const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
    const std::string two = head + "3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n";

    expectDone(two, "", "", "abcdef", 6);                                // exactly at the limit
    expectRejected(two, 413, 5);                                         // the 2nd chunk crosses it
    expectRejected(head + "5\r\nhello\r\n0\r\n\r\n", 413, 4);
    expectRejected(head + "ffff\r\n", 413, 100);                         // announced size alone
    expectDone(head + "ffff\r\n" + std::string(65535, 'z') + "\r\n0\r\n\r\n", "", "",
               std::string(65535, 'z'), 0);                              // 0 = no limit
}

static void testChunkedPipelining()
{
    const std::string both = "POST /a HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
                             "2\r\nhi\r\n0\r\n\r\n"
                             "GET /b HTTP/1.1\r\nHost: x\r\n\r\n";
    RequestParser parser;

    parser.append(both.data(), both.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getBody() == "hi");

    parser.reset();
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getPath() == "/b");
}

// Two requests in one recv(): the bytes after the first body belong to the next request.
static void testPipelining()
{
    const std::string both = "POST /a HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\n\r\nhi"
                             "GET /b HTTP/1.1\r\nHost: x\r\n\r\n";
    RequestParser parser;

    parser.append(both.data(), both.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getPath() == "/a");
    CHECK(parser.getRequest().getBody() == "hi");

    parser.reset();
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getMethod() == "GET");
    CHECK(parser.getRequest().getPath() == "/b");
    CHECK(parser.getRequest().getBody().empty());
}

static void testDirectoryPaths()
{
    // A path whose last segment is "." or ".." names a directory, so it keeps a slash.
    expectRequestLine("GET /a/b/.. HTTP/1.1\r\n", "GET", "/a/b/..", "/a/", "", "HTTP/1.1");
    expectRequestLine("GET /a/. HTTP/1.1\r\n", "GET", "/a/.", "/a/", "", "HTTP/1.1");
    expectRequestLine("GET /a/./b/. HTTP/1.1\r\n", "GET", "/a/./b/.", "/a/b/", "", "HTTP/1.1");
    expectRequestLine("GET /a/b/../c HTTP/1.1\r\n", "GET", "/a/b/../c", "/a/c", "", "HTTP/1.1");
    expectRequestLine("GET /a/.. HTTP/1.1\r\n", "GET", "/a/..", "/", "", "HTTP/1.1");
    expectRequestLine("GET /a/... HTTP/1.1\r\n", "GET", "/a/...", "/a/...", "", "HTTP/1.1");
}

static void testTransferEncodingAndLength()
{
    const std::string post = "POST /x HTTP/1.1\r\nHost: a\r\n";

    expectDone(post + "Transfer-Encoding: Chunked\r\n\r\n0\r\n\r\n", "", "", "");     // letter case
    expectRejected(post + "Transfer-Encoding: gzip, chunked\r\n\r\n", 501);
    expectRejected(post + "Transfer-Encoding:\r\n\r\n", 501);                         // empty
    expectRejected(post + "Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n", 501);

    expectDone(post + "Content-Length: 05\r\n\r\nhello", "", "", "hello");            // leading zero
    expectRejected(post + "Content-Length: +5\r\n\r\nhello", 400);
    expectRejected(post + "Content-Length: -0\r\n\r\n", 400);
    expectRejected(post + "Content-Length: 5 5\r\n\r\nhello", 400);
    expectRejected(post + "Content-Length: 0x5\r\n\r\nhello", 400);
    expectRejected(post + "Content-Length:\r\n\r\n", 400);                            // empty
    expectRejected(post + "Content-Length: 99999999999999999999999999\r\n\r\n", 400);  // overflow
}

static void testLimitBoundaries()
{
    const std::string chunked = "POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";

    // The chunk size line may be 1024 bytes long, not 1025.
    expectDone(chunked + "5;" + std::string(1022, 'a') + "\r\nhello\r\n0\r\n\r\n", "", "", "hello");
    expectRejected(chunked + "5;" + std::string(1023, 'a') + "\r\nhello\r\n0\r\n\r\n", 400);

    // The request line limit with lone "\n" line ends: 8192 fits, 8193 does not.
    expectRequestLine("GET /" + std::string(8178, 'a') + " HTTP/1.1\n", "GET",
                      "/" + std::string(8178, 'a'), "/" + std::string(8178, 'a'), "", "HTTP/1.1");
    expectRejected("GET /" + std::string(8179, 'a') + " HTTP/1.1\n", 414);

    // The header block limit with lone "\n" line ends: "Host: a\n" (8) + "X: " + n + "\n"
    // + the blank "\n" = n + 13 bytes.
    const std::string lf = "GET / HTTP/1.1\nHost: a\nX: ";
    expectDone(lf + std::string(32755, 'a') + "\n\n", "", "");
    expectRejected(lf + std::string(32756, 'a') + "\n\n", 431);

    // Many headers that are small one by one but too big together: 431 by size.
    std::string many = "GET / HTTP/1.1\r\nHost: a\r\n";
    for (int i = 0; i < 90; ++i)
        many += "X-" + StringUtils::toString(i) + ": " + std::string(400, 'v') + "\r\n";
    expectRejected(many + "\r\n", 431);

    // Trailers share the budget of the header block: the head of this request takes 39
    // bytes, and "X: " + n + "\r\n" + the blank "\r\n" take n + 7 more.
    expectDone(chunked + "0\r\nX: " + std::string(32722, 'a') + "\r\n\r\n", "", "", "");
    expectRejected(chunked + "0\r\nX: " + std::string(32723, 'a') + "\r\n\r\n", 431);
}

static void testResetAfterDone()
{
    const std::string part1 = "POST /a HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\n\r\nhi"
                              "POST /b HTTP/1.1\r\nHost: x\r\nContent-Le";     // half of the next
    const std::string part2 = "ngth: 20\r\n\r\n" + std::string(20, 'z');
    RequestParser parser;

    parser.append(part1.data(), part1.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    parser.setBodyLimit(10);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.parse() == RequestParser::DONE);                // DONE stays DONE
    CHECK(parser.getRequest().getBody() == "hi");

    parser.reset();
    CHECK(parser.parse() == RequestParser::NEED_MORE);           // the half request waits
    parser.append(part2.data(), part2.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    // No setBodyLimit() this time: reset() must have forgotten the old limit of 10.
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getPath() == "/b");
    CHECK(parser.getRequest().getBody() == std::string(20, 'z'));
}

// Feeds the input in pieces of 1 to 7 bytes; a small seeded generator picks the sizes.
static RequestParser::Status feedInRandomPieces(RequestParser& parser, const std::string& input,
                                                unsigned int seed)
{
    RequestParser::Status status = RequestParser::NEED_MORE;
    size_t pos = 0;

    while (pos < input.size())
    {
        seed = seed * 1103515245u + 12345u;
        size_t piece = 1 + (seed >> 16) % 7;
        if (piece > input.size() - pos)
            piece = input.size() - pos;
        parser.append(&input[pos], piece);
        pos += piece;
        status = parser.parse();
        if (status == RequestParser::HEADERS_DONE)
            status = parser.parse();
    }
    return status;
}

// Cutting the input anywhere must not change the outcome.
static void expectSameInRandomPieces(const std::string& input)
{
    RequestParser whole;
    const RequestParser::Status expected = feed(whole, input, false);

    for (unsigned int seed = 1; seed <= 40; ++seed)
    {
        RequestParser pieces;
        const RequestParser::Status status = feedInRandomPieces(pieces, input, seed);

        if (status != expected || pieces.getErrorStatus() != whole.getErrorStatus()
            || pieces.getRequest().getPath() != whole.getRequest().getPath()
            || pieces.getRequest().getBody() != whole.getRequest().getBody())
            report("split " + StringUtils::toString(seed) + " gives another result", input, false);
    }
}

static void testRandomSplits()
{
    const std::string chunked = "POST /x HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";

    expectSameInRandomPieces("GET /a%20b?x=1 HTTP/1.1\r\nHost: a\r\nAccept: x\r\nAccept: y\r\n\r\n");
    expectSameInRandomPieces("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 11\r\n\r\nhello world");
    expectSameInRandomPieces(chunked + "5\r\nhello\r\n6\r\n world\r\n0\r\nX: 1\r\n\r\n");
    expectSameInRandomPieces(chunked + "zz\r\n");
    expectSameInRandomPieces("GET /../x HTTP/1.1\r\n\r\n");
    expectSameInRandomPieces("\r\n\r\nGET / HTTP/1.0\r\n\r\n");
    expectSameInRandomPieces("GET / HTTP/1.1\r\nHost: a\r\nBad Header: x\r\n\r\n");
    expectSameInRandomPieces("POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhel");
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

// Tells an idle connection (nothing to answer) from a half-received request (408).
static void testIsIdle()
{
    RequestParser parser;
    const std::string rest = "T / HTTP/1.1\r\n";
    const std::string end = "Host: a\r\n\r\nGET /next";

    CHECK(parser.isIdle());
    parser.append("\r\n", 2);                 // a blank line does not start a request
    CHECK(parser.parse() == RequestParser::NEED_MORE);
    CHECK(parser.isIdle());
    parser.append("GE", 2);
    CHECK(parser.parse() == RequestParser::NEED_MORE);
    CHECK(!parser.isIdle());
    parser.append(rest.data(), rest.size());   // no bytes left in the buffer, but not complete
    CHECK(parser.parse() == RequestParser::NEED_MORE);
    CHECK(!parser.isIdle());
    parser.append(end.data(), end.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    parser.reset();
    CHECK(!parser.isIdle());                   // the start of the next request is kept

    RequestParser single;
    const std::string request = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
    single.append(request.data(), request.size());
    CHECK(single.parse() == RequestParser::HEADERS_DONE);
    CHECK(single.parse() == RequestParser::DONE);
    single.reset();
    CHECK(single.isIdle());
}

// A complete request with a body of `size` bytes, in a new parser.
static void feedBody(RequestParser& parser, size_t size)
{
    const std::string request = "POST /cgi HTTP/1.1\r\nHost: a\r\nContent-Length: "
                              + StringUtils::toString(size) + "\r\n\r\n" + std::string(size, 'b');

    parser.append(request.data(), request.size());
    CHECK(parser.parse() == RequestParser::HEADERS_DONE);
    CHECK(parser.parse() == RequestParser::DONE);
    CHECK(parser.getRequest().getBody().size() == size);
}

// takeBody() hands the body over without copying it: the string of the caller gets the
// memory the request used, and the request is left without a body. The rest of the request
// stays as it was.
static void testTakeBodyMovesTheBody()
{
    RequestParser parser;
    feedBody(parser, 100000);
    const char* const memory = parser.getRequest().getBody().data();

    std::string body = "what the string held before";
    parser.takeBody(body);
    CHECK(body == std::string(100000, 'b'));
    CHECK(body.data() == memory);                           // the same memory: no copy
    CHECK(parser.getRequest().getBody().empty());
    CHECK(parser.getRequest().getMethod() == "POST");
    CHECK(parser.getRequest().getPath() == "/cgi");
    CHECK(parser.getRequest().getHeader("Content-Length") == "100000");

    // The parser goes on with the next request as usual.
    parser.reset();
    CHECK(parser.isIdle());
    feedBody(parser, 3);
    CHECK(parser.getRequest().getBody() == "bbb");
}

// reset() gives the memory of a big body back at once. A connection that stays open after
// an upload must not keep it until it closes.
static void testResetFreesTheBody()
{
    RequestParser parser;
    feedBody(parser, 100000);
    CHECK(parser.getRequest().getBody().capacity() >= 100000);

    parser.reset();
    CHECK(parser.getRequest().getBody().empty());
    CHECK(parser.getRequest().getBody().capacity() < 1000);
}

int main()
{
    testValidRequestLines();
    testBrokenRequestLines();
    testBrokenTargets();
    testControlCharactersInTarget();
    testLeadingBlankLines();
    testPathCleaning();
    testHeaders();
    testBadHeaders();
    testHeaderNames();
    testHeaderValues();
    testHeaderCount();
    testHttp10Chunked();
    testBodyRules();
    testHeaderLimits();
    testContentLengthBody();
    testBodyLimit();
    testChunkedBody();
    testBrokenChunkedBody();
    testChunkedBodyLimit();
    testChunkedPipelining();
    testPipelining();
    testDirectoryPaths();
    testTransferEncodingAndLength();
    testLimitBoundaries();
    testResetAfterDone();
    testRandomSplits();
    testRequestLineLimits();
    testPartialInput();
    testFailureIsSticky();
    testReset();
    testIsIdle();
    testTakeBodyMovesTheBody();
    testResetFreesTheBody();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
