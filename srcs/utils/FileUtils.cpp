#include "utils/FileUtils.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>

namespace
{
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
}
