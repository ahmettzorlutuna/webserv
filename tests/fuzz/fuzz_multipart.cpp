// Fuzz target for Multipart (libFuzzer): tests/tools/run_fuzz.sh builds and runs it.
//
// The first line of the input is the Content-Type header, the rest is the body. Whatever
// they are, reading them must not crash, and the parts can never hold more bytes than the
// body had.
#include <stdint.h>

#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>

#include "http/Multipart.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string            input(reinterpret_cast<const char*>(data), size);
    const std::string::size_type lineEnd = input.find('\n');
    const std::string            contentType = input.substr(0, lineEnd);
    const std::string            body = (lineEnd == std::string::npos) ? "" : input.substr(lineEnd + 1);
    std::string                  boundary;
    std::vector<Multipart::Part> parts;

    if (!Multipart::findBoundary(contentType, boundary))
        return 0;
    if (boundary.empty() || boundary.size() > 70)
        std::abort();                           // findBoundary() promises a usable boundary
    if (!Multipart::parse(body, boundary, parts))
        return 0;
    size_t total = 0;
    for (size_t i = 0; i < parts.size(); ++i)
        total += parts[i].data.size();
    if (total > body.size() || parts.size() > 1000)
        std::abort();
    return 0;
}
