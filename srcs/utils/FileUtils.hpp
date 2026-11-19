#ifndef FILEUTILS_HPP
#define FILEUTILS_HPP

#include <cstddef>
#include <string>
#include <vector>

// Small, stateless helpers for file paths and files, shared by the HTTP layer.
namespace FileUtils
{
    // The part after the last '/': "/a/b.py" -> "b.py", "/a/b/" -> "".
    std::string getBasename(const std::string& path);

    // The part before the last '/': "/a/b.py" -> "/a", "/b.py" -> "/", "b.py" -> ".".
    std::string getDirectory(const std::string& path);

    // Puts a name after a directory with exactly one slash between them:
    // ("docs", "a.txt") and ("docs/", "a.txt") both give "docs/a.txt".
    std::string joinPath(const std::string& directory, const std::string& name);

    // A name for a new file in `directory` that is not taken yet, so that nothing is ever
    // overwritten: "photo.png" if it is free, else "photo_1.png", "photo_2.png", ... (the
    // extension stays last). Returns "" when the first `maxAttempts` numbered names are
    // taken too, or when the directory cannot be read. Anything in the directory counts as
    // taken: a file, a directory, a link, also one that leads nowhere.
    std::string findFreeName(const std::string& directory, const std::string& name,
                             size_t maxAttempts);

    // The last ".xyz" of the file name, with the dot: "/a/b.tar.gz" -> ".gz".
    // Empty when there is none. A dot in a directory name ("/a.b/c") or at the start of the
    // name ("/a/.hidden") does not count. The letter case is kept.
    std::string getExtension(const std::string& path);

    // True when the path leads to anything: a file, a directory, ... (stat() works).
    bool exists(const std::string& path);

    // True for a directory. A missing path is not a directory.
    bool isDirectory(const std::string& path);

    // True for an ordinary file: not a directory, not a device or a socket.
    bool isRegularFile(const std::string& path);

    // True when this process may read / write the path (access() with R_OK / W_OK).
    bool isReadable(const std::string& path);
    bool isWritable(const std::string& path);

    // Reads a whole regular file into `content`, byte for byte (a '\0' stays a '\0').
    // False for a missing, unreadable or non-regular path; `content` is then left alone.
    bool readFile(const std::string& path, std::string& content);

    // Creates the file, or replaces its content, with exactly `content`. False on any failure.
    bool writeFile(const std::string& path, const std::string& content);

    // Puts the names inside a directory into `names` (the old content is dropped), without
    // "." and "..", in no particular order. False when the directory cannot be opened.
    bool listDirectory(const std::string& path, std::vector<std::string>& names);
}

#endif
