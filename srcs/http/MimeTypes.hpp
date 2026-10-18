#ifndef MIMETYPES_HPP
#define MIMETYPES_HPP

#include <string>

// The Content-Type of a file, chosen from its extension.
namespace MimeTypes
{
    // fromPath("/www/logo.PNG") -> "image/png". The letter case of the extension does not
    // matter. Anything we do not know gives "application/octet-stream".
    std::string fromPath(const std::string& path);
}

#endif
