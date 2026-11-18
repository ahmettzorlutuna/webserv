// Fuzz target for RequestParser (libFuzzer): tests/tools/run_fuzz.sh builds and runs it.
//
// Whatever bytes arrive, the parser must not crash. And it must not matter how TCP cuts
// them up: the same bytes given at once, one by one, or in pieces of seven must lead to
// exactly the same requests and the same error. A difference ends the run with abort().
#include <stdint.h>

#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

#include "http/RequestParser.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    const size_t BODY_LIMIT = 4096;

    std::string describe(const HttpRequest& request)
    {
        std::string text = "[" + request.getMethod() + "|" + request.getUri() + "|" + request.getPath() + "|"
                         + request.getQuery() + "|" + request.getVersion() + "|"
                         + (request.isKeepAlive() ? "keep" : "close");
        const std::map<std::string, std::string>& headers = request.getHeaders();

        for (std::map<std::string, std::string>::const_iterator it = headers.begin(); it != headers.end(); ++it)
            text += "|" + it->first + "=" + it->second;
        return text + "|" + request.getBody() + "]";
    }

    // Everything the parser reports for `data` when it arrives in pieces of `piece` bytes.
    // The parser is used like Client uses it: the body limit is set when the headers are in,
    // and a finished request is followed by the next one on the same connection.
    std::string report(const uint8_t* data, size_t size, size_t piece)
    {
        RequestParser parser;
        std::string   seen;
        size_t        offset = 0;
        bool          over = false;

        while (offset < size && !over)
        {
            const size_t length = (size - offset < piece) ? size - offset : piece;
            parser.append(reinterpret_cast<const char*>(data) + offset, length);
            offset += length;
            for (;;)
            {
                const RequestParser::Status status = parser.parse();
                if (status == RequestParser::HEADERS_DONE)
                    parser.setBodyLimit(BODY_LIMIT);
                else if (status == RequestParser::DONE)
                {
                    seen += describe(parser.getRequest());
                    parser.reset();
                    if (parser.isIdle())
                        break;
                }
                else if (status == RequestParser::FAILED)
                {
                    seen += "<" + StringUtils::toString(parser.getErrorStatus()) + ">";
                    over = true;   // the connection closes: nothing after an error is read
                    break;
                }
                else
                    break;         // NEED_MORE
            }
        }
        return seen;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string atOnce = report(data, size, size == 0 ? 1 : size);
    const std::string byteByByte = report(data, size, 1);
    const std::string inSevens = report(data, size, 7);

    if (atOnce != byteByByte || atOnce != inSevens)
    {
        std::cerr << "the result depends on how the bytes are cut up:\n  at once:      " << atOnce
                  << "\n  byte by byte: " << byteByByte << "\n  in sevens:    " << inSevens << std::endl;
        std::abort();
    }
    return 0;
}
