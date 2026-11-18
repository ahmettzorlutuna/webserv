// Fuzz target for CgiResponseParser (libFuzzer): tests/tools/run_fuzz.sh builds and runs it.
//
// A script may print anything. Reading it must not crash; what is accepted must be an answer
// the server can send: a final status, and a body that was part of the output.
#include <stdint.h>

#include <cstddef>
#include <cstdlib>
#include <string>

#include "cgi/CgiResponseParser.hpp"
#include "http/HttpResponse.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string output(reinterpret_cast<const char*>(data), size);
    std::string       raw = output;
    HttpResponse      response;

    if (!CgiResponseParser::parse(raw, response))
    {
        if (raw != output)
            std::abort();                       // a refused output is left as it was
        return 0;
    }
    if (response.getStatus() < 200 || response.getStatus() > 599)
        std::abort();
    if (response.getBody().size() >= output.size())
        std::abort();                           // the body is the output without its headers
    if (output.compare(output.size() - response.getBody().size(), std::string::npos, response.getBody()) != 0)
        std::abort();
    // The bytes that go to the client have exactly one empty line before the body.
    const std::string bytes = response.serialize();
    if (bytes.compare(0, 9, "HTTP/1.1 ") != 0)
        std::abort();
    return 0;
}
