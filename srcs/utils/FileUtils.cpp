#include "utils/FileUtils.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <fstream>
#include <set>

#include "utils/StringUtils.hpp"

namespace
{
    // readFile() reads a file in pieces of this size.
    const size_t READ_PIECE_BYTES = 65536;

    // Asks the operating system about `path`. False when it does not exist or cannot be
    // reached; otherwise `info` tells what it is (file, directory, ...).
    bool statPath(const std::string& path, struct stat& info)
    {
        std::memset(&info, 0, sizeof(info));
        return stat(path.c_str(), &info) == 0;
    }
}

namespace FileUtils
{
    std::string getBasename(const std::string& path)
    {
        const std::string::size_type slashPos = path.rfind('/');

        if (slashPos == std::string::npos)
            return path;
        return path.substr(slashPos + 1);
    }

    std::string getDirectory(const std::string& path)
    {
        const std::string::size_type slashPos = path.rfind('/');

        if (slashPos == std::string::npos)
            return ".";
        if (slashPos == 0)
            return "/";
        return path.substr(0, slashPos);
    }

    std::string joinPath(const std::string& directory, const std::string& name)
    {
        if (directory.empty())
            return name;
        if (directory[directory.size() - 1] == '/')
            return directory + name;
        return directory + "/" + name;
    }

    std::string findFreeName(const std::string& directory, const std::string& name,
                             size_t maxAttempts)
    {
        // The names of the directory are read once and compared as names. Asking the system
        // about each candidate would follow a link: a link that leads nowhere would look
        // free, and the file written under its name would appear where the link points to.
        std::vector<std::string> entries;
        if (!listDirectory(directory, entries))
            return "";
        const std::set<std::string> taken(entries.begin(), entries.end());

        if (taken.find(name) == taken.end())
            return name;
        const std::string extension = getExtension(name);
        const std::string stem = name.substr(0, name.size() - extension.size());

        for (size_t attempt = 1; attempt <= maxAttempts; ++attempt)
        {
            const std::string candidate = stem + "_" + StringUtils::toString(attempt) + extension;
            if (taken.find(candidate) == taken.end())
                return candidate;
        }
        return "";
    }

    std::string getExtension(const std::string& path)
    {
        // Look for the dot in the file name only, never in a directory name.
        const std::string name = getBasename(path);
        const std::string::size_type dotPos = name.rfind('.');

        if (dotPos == std::string::npos || dotPos == 0)
            return "";
        return name.substr(dotPos);
    }

    bool exists(const std::string& path)
    {
        struct stat info;

        return statPath(path, info);
    }

    bool isDirectory(const std::string& path)
    {
        struct stat info;

        return statPath(path, info) && S_ISDIR(info.st_mode);
    }

    bool isRegularFile(const std::string& path)
    {
        struct stat info;

        return statPath(path, info) && S_ISREG(info.st_mode);
    }

    bool isReadable(const std::string& path)
    {
        return access(path.c_str(), R_OK) == 0;
    }

    bool isWritable(const std::string& path)
    {
        return access(path.c_str(), W_OK) == 0;
    }

    bool readFile(const std::string& path, std::string& content)
    {
        struct stat info;

        // On Linux a directory opens "fine" and then reads as empty: rule it out first.
        if (!statPath(path, info) || !S_ISREG(info.st_mode))
            return false;
        std::ifstream file(path.c_str(), std::ios::in | std::ios::binary);
        if (!file)
            return false;
        // Read piece by piece into one string that has the size of the file from the start,
        // so that a big file is in memory once. The last piece is shorter than the others: it
        // ends the stream, and what it brought is still added.
        std::string data;
        char        piece[READ_PIECE_BYTES];
        data.reserve(static_cast<size_t>(info.st_size));
        while (file.read(piece, sizeof(piece)) || file.gcount() > 0)
            data.append(piece, static_cast<size_t>(file.gcount()));
        if (file.bad())
            return false;                   // the disk failed in the middle
        content.swap(data);
        return true;
    }

    bool writeFile(const std::string& path, const std::string& content)
    {
        std::ofstream file(path.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);

        if (!file)
            return false;
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        file.close();                       // flushes: a full disk shows up here
        return !file.fail();
    }

    bool listDirectory(const std::string& path, std::vector<std::string>& names)
    {
        DIR* directory = opendir(path.c_str());

        if (directory == NULL)
            return false;
        try
        {   
            names.clear();
            for (struct dirent* entry = readdir(directory); entry != NULL;
                 entry = readdir(directory))
            {
                const std::string name = entry->d_name;
                if (name != "." && name != "..")
                    names.push_back(name);
            }
        }
        catch (...)                         // out of memory: do not leak the open directory
        {
            closedir(directory);
            throw;
        }
        closedir(directory);
        return true;
    }
}
