#include "http/MimeTypes.hpp"

#include <cstddef>

#include "utils/FileUtils.hpp"
#include "utils/StringUtils.hpp"

namespace
{
    struct MimeEntry
    {
        const char* extension;   // lower case, with the dot
        const char* type;
    };

    const MimeEntry MIME_TABLE[] =
    {
        { ".html",  "text/html" },
        { ".htm",   "text/html" },
        { ".css",   "text/css" },
        { ".js",    "application/javascript" },
        { ".json",  "application/json" },
        { ".txt",   "text/plain" },
        { ".png",   "image/png" },
        { ".jpg",   "image/jpeg" },
        { ".jpeg",  "image/jpeg" },
        { ".gif",   "image/gif" },
        { ".svg",   "image/svg+xml" },
        { ".ico",   "image/x-icon" },
        { ".webp",  "image/webp" },
        { ".pdf",   "application/pdf" },
        { ".mp4",   "video/mp4" },
        { ".woff",  "font/woff" },
        { ".woff2", "font/woff2" }
    };

    const char* const DEFAULT_MIME_TYPE = "application/octet-stream";
}

namespace MimeTypes
{
    std::string fromPath(const std::string& path)
    {
        const std::string extension = StringUtils::toLower(FileUtils::getExtension(path));
        const size_t entryCount = sizeof(MIME_TABLE) / sizeof(MIME_TABLE[0]);

        for (size_t i = 0; i < entryCount; ++i)
        {
            if (extension == MIME_TABLE[i].extension)
                return MIME_TABLE[i].type;
        }
        return DEFAULT_MIME_TYPE;
    }
}
