#ifndef MULTIPART_HPP
#define MULTIPART_HPP

#include <string>

// Reading a multipart/form-data body (RFC 7578), the way browsers and `curl -F` send files.
// Pure text work: no sockets, no files.
namespace Multipart
{
    // Takes the boundary out of a Content-Type value:
    //   "multipart/form-data; boundary=XYZ"  -> "XYZ"   (a quoted "..." value works too).
    // Returns false when there is no usable boundary: none, empty, longer than 70 characters,
    // with a control character, a bad quote, or given twice. `boundary` is only written on
    // success.
    bool findBoundary(const std::string& contentType, std::string& boundary);
}

#endif
