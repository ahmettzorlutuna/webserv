#ifndef CGIRESPONSEPARSER_HPP
#define CGIRESPONSEPARSER_HPP

#include <string>

#include "http/HttpResponse.hpp"

// Reads what a CGI script wrote to its stdout (RFC 3875): header lines, an empty line, then
// the body. The headers may end their lines with "\r\n" or with a plain "\n" (a Python
// print() writes only "\n").
class CgiResponseParser
{
public:
    // Fills `response` from the raw output and returns true; returns false, and leaves
    // `response` and `raw` untouched, when the output is not a valid CGI answer (empty, no
    // empty line after the headers, a line that is not "Name: value", a bad Status). The
    // caller answers 502 Bad Gateway then.
    // The body is moved out of `raw` into the response, not copied (it may be 100 MB): after
    // a success `raw` holds nothing useful any more.
    //  - "Status: 404 Not Found" sets the code (200..599); no Status means 200, or 302 when
    //    there is a Location header;
    //  - no Content-Type means text/html;
    //  - Content-Length, Transfer-Encoding and Connection from the script are dropped: the
    //    response writes its own;
    //  - other headers are kept, a repeated name (Set-Cookie) as several lines.
    static bool parse(std::string& raw, HttpResponse& response);
};

#endif
