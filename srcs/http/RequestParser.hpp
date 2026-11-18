#ifndef REQUESTPARSER_HPP
#define REQUESTPARSER_HPP

#include <cstddef>
#include <string>

#include "http/HttpRequest.hpp"

// Incremental HTTP request parser: the bytes of a request may arrive in any
// number of pieces. Each client connection owns one parser.
class RequestParser
{
public:
    enum Status
    {
        NEED_MORE,      // not enough bytes yet
        HEADERS_DONE,   // headers complete: route the request, then call setBodyLimit()
        DONE,           // the whole request is in getRequest()
        FAILED          // invalid request: answer with getErrorStatus()
    };

    RequestParser();
    ~RequestParser();

    void               append(const char* data, size_t length);
    Status             parse();
    void               setBodyLimit(size_t maxBytes);  // 0 = unlimited
    int                getErrorStatus() const;         // 400, 411, 413, 414, 431, 501 or 505
    const HttpRequest& getRequest() const;
    // Moves the body of the finished request into `body` without copying it (it may be
    // 100 MB); the request is left without a body. For a CGI, which gets it on its stdin.
    void               takeBody(std::string& body);
    bool               isIdle() const;                 // no byte of a request has arrived yet
    void               reset();                        // prepare for the next request

private:
    RequestParser(const RequestParser& other);            // one per connection: not copyable
    RequestParser& operator=(const RequestParser& other);

    // Where the parser is in the request; parse() carries on from here.
    enum State
    {
        REQUEST_LINE,   // waiting for the first line of the request
        HEADERS,        // the request line is done, the header lines come next
        BODY,           // the body has a Content-Length: read that many bytes
        CHUNK_SIZE,     // the body is chunked: next comes a chunk size line
        CHUNK_DATA,     // inside a chunk: read its bytes
        CHUNK_DATA_END, // the "\r\n" that closes a chunk
        TRAILERS,       // after the last chunk: skip the trailer lines up to the empty line
        COMPLETE,       // the whole request has been parsed
        ERROR           // invalid request: parse() keeps returning FAILED
    };

    // Remembers the HTTP status to answer with and stops parsing. Always returns false.
    bool fail(int status);

    // The REQUEST_LINE state. Returns true when it made progress (parse() should go on),
    // false when it needs more bytes or the request is invalid.
    bool parseRequestLine();

    // Validates a complete request line and stores its parts in _request.
    bool applyRequestLine(const std::string& line);

    // The HEADERS state: reads one header line and stores it. The empty line that ends the
    // headers makes it call validateHeaders(). It always stops (returns false) at the end of
    // the headers, so that parse() can report HEADERS_DONE before any body byte is read.
    bool parseHeaders();

    // The BODY state: first refuses a body that is announced bigger than the limit set by
    // setBodyLimit() (413), then moves Content-Length bytes from _buffer into the request.
    // Returns true once the whole body is there, false while it waits for more bytes.
    bool parseBody();

    // The chunked states. A chunked body looks like "5\r\nhello\r\n0\r\n\r\n": a hex size
    // line, that many bytes and a "\r\n", repeated, then a chunk of size 0 and an empty line.
    // Like the other state functions they return true when they made progress and false
    // when they need more bytes or failed.
    bool parseChunkSize();      // reads "5" (a ";extension" is dropped), checks the body limit
    bool parseChunkData();      // moves the bytes of the current chunk into the body
    bool parseChunkDataEnd();   // expects the "\r\n" after the bytes of a chunk
    bool parseTrailers();       // skips the lines after the last chunk, up to the empty line

    // Runs the function of the current state; false for states with nothing to read.
    bool parseCurrentState();

    // Splits "Host:  a.com " into name "Host" and value "a.com" (spaces around the value are
    // trimmed). Returns false for a line that cannot be a header: it starts with a space or
    // tab, has no ':', has a name that is not an RFC 9110 token ("Host : a", "A=b", empty),
    // or has a control character other than a tab in the value.
    static bool splitHeaderLine(const std::string& line, std::string& name,
                                std::string& value);

    // Adds one header to _request. A repeated header is joined with ", " ("Accept: a" and
    // "Accept: b" become "a, b"), except Host and Content-Length, which may appear only once:
    // two of them would make the target or the body length ambiguous (answers 400).
    bool storeHeader(const std::string& name, const std::string& value);

    // Called once all headers are stored. Checks them as a whole (Host, the two ways to
    // give the body length) and sets the next state: BODY, CHUNK_SIZE or COMPLETE.
    bool validateHeaders();

    // Moves the first complete line out of _buffer, without its "\r\n" or "\n".
    // Returns false and leaves _buffer untouched while no "\n" has arrived yet.
    bool extractLine(std::string& line);

    // Splits "GET /a?x=1 HTTP/1.1" at single spaces. Returns false unless there are
    // exactly three non-empty parts; the outputs are only meaningful when it returns true.
    static bool splitRequestLine(const std::string& line, std::string& method,
                                 std::string& target, std::string& version);

    // Checks the three parts of a request line. Returns 0 when they are valid, otherwise the
    // HTTP status to answer with: 400 (malformed), 501 (unknown method), 505 (unknown version).
    static int validateRequestLine(const std::string& method, const std::string& target,
                                   const std::string& version);

    // Splits "/a%20b?x=1" at the first '?' into path "/a%20b" and query "x=1".
    // Must run before percentDecode(): a "%3F" in the path is a file name character,
    // not the start of the query. Without a '?' the query is empty.
    static void splitTarget(const std::string& target, std::string& path,
                            std::string& query);

    // Turns "%20"-style escapes into the bytes they stand for ("/a%20b" -> "/a b").
    // Returns false for a broken escape ("%", "%2", "%zz") and for an escape that stands
    // for a control character (%00-%1f, %7f).
    static bool percentDecode(const std::string& encoded, std::string& decoded);

    // Resolves "." and ".." segments and drops empty ones ("//"): "/a/./b/../c/" -> "/a/c/".
    // Returns false when ".." would climb above the root (path traversal). Run it after
    // percentDecode(), so that an encoded "%2e%2e" is caught too.
    static bool normalizePath(const std::string& path, std::string& result);

    std::string _buffer;       // received bytes that are not parsed yet
    HttpRequest _request;
    size_t      _bodyLimit;
    int         _errorStatus;
    State       _state;
    size_t      _contentLength;   // body size announced by Content-Length
    size_t      _headerBytes;     // bytes of header lines read so far (for the 431 limit)
    bool        _headersComplete; // the empty line after the headers was read and accepted
    bool        _headersReported; // parse() already returned HEADERS_DONE for this request
    size_t      _chunkRemaining;  // bytes of the current chunk that have not arrived yet
    size_t      _blankLines;      // blank lines skipped before the request line
    size_t      _headerCount;     // header lines read so far (for the header count limit)
};

#endif
