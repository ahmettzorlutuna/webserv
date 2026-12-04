#ifndef MIMETYPES_HPP
#define MIMETYPES_HPP

#include <string>

// The Content-Type of an answer.
namespace MimeTypes
{
    // Of a page the server writes with file names in it: the directory listing and the
    // answer to an upload. The names are put in as the file system has them, in UTF-8, and
    // the page says so: a browser left to guess shows two wrong letters for each letter
    // outside ASCII.
    const char* const HTML_UTF8 = "text/html; charset=utf-8";

    // Of a file, chosen from its extension: fromPath("/www/logo.PNG") -> "image/png". The
    // letter case of the extension does not matter. Anything we do not know gives
    // "application/octet-stream".
    std::string fromPath(const std::string& path);
}

#endif
