#ifndef FILEUTILS_HPP
#define FILEUTILS_HPP

#include <string>

// Small, stateless helpers for file paths and files, shared by the HTTP layer.
namespace FileUtils
{
    // The part after the last '/': "/a/b.py" -> "b.py", "/a/b/" -> "".
    std::string getBasename(const std::string& path);

    // The part before the last '/': "/a/b.py" -> "/a", "/b.py" -> "/", "b.py" -> ".".
    std::string getDirectory(const std::string& path);

    // The last ".xyz" of the file name, with the dot: "/a/b.tar.gz" -> ".gz".
    // Empty when there is none. A dot in a directory name ("/a.b/c") or at the start of the
    // name ("/a/.hidden") does not count. The letter case is kept.
    std::string getExtension(const std::string& path);
}

#endif
