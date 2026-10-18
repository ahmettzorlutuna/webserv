#include "utils/FileUtils.hpp"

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
}
