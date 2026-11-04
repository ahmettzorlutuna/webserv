#ifndef MULTIPART_HPP
#define MULTIPART_HPP

#include <string>
#include <vector>

// Reading a multipart/form-data body (RFC 7578), the way browsers and `curl -F` send files.
// Pure text work: no sockets, no files.
namespace Multipart
{
    // One part of the body: a form field, or a file when the part has a filename.
    struct Part
    {
        std::string name;          // the form field name: name="file"
        std::string fileName;      // filename="..." exactly as sent; not safe to use as it is
        bool        hasFileName;   // false for a plain form field; filename="" still counts
        std::string data;          // the bytes, '\0' and "\r\n" included

        Part();
    };

    // Takes the boundary out of a Content-Type value:
    //   "multipart/form-data; boundary=XYZ"  -> "XYZ"   (a quoted "..." value works too).
    // Returns false when there is no usable boundary: none, empty, longer than 70 characters,
    // with a control character, a bad quote, or given twice. `boundary` is only written on
    // success.
    bool findBoundary(const std::string& contentType, std::string& boundary);

    // Splits a body into its parts. The text before the first delimiter and after the closing
    // one is ignored. Returns false for a body that is not well formed: no delimiter, never
    // closed, a part without a header end or without Content-Disposition: form-data; name=...,
    // a bad quote, more than 1000 parts, a part header over 8 KB. `parts` is only replaced on
    // success.
    bool parse(const std::string& body, const std::string& boundary, std::vector<Part>& parts);
}

#endif
