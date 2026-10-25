#include "http/Multipart.hpp"

#include <cstddef>
#include <cstring>
#include <vector>

#include "utils/StringUtils.hpp"

namespace
{
    const size_t MAX_BOUNDARY_LENGTH = 70;     // RFC 2046

    // The characters RFC 2046 allows in a boundary: letters, digits and  '()+_,-./:=?  and
    // the space. Everything else, control characters and quotes included, is refused.
    bool isBoundaryCharacter(char c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return true;
        return c != '\0' && std::strchr("'()+_,-./:=? ", c) != NULL;
    }

    // `value` has its quotes removed already. A space is only legal inside quotes, and a
    // boundary never ends with one.
    bool isValidBoundary(const std::string& value, bool wasQuoted)
    {
        if (value.empty() || value.size() > MAX_BOUNDARY_LENGTH || value[value.size() - 1] == ' ')
            return false;
        for (size_t i = 0; i < value.size(); ++i)
        {
            if (!isBoundaryCharacter(value[i]) || (value[i] == ' ' && !wasQuoted))
                return false;
        }
        return true;
    }
}

namespace Multipart
{
    bool findBoundary(const std::string& contentType, std::string& boundary)
    {
        const std::vector<std::string> pieces = StringUtils::split(contentType, ';');
        bool found = false;
        std::string value;

        // Piece 0 is the media type ("multipart/form-data"); the others are "name=value".
        for (size_t i = 1; i < pieces.size(); ++i)
        {
            const std::string piece = StringUtils::trim(pieces[i]);
            const std::string::size_type equalsPos = piece.find('=');

            if (equalsPos == std::string::npos)
                continue;
            if (StringUtils::toLower(StringUtils::trim(piece.substr(0, equalsPos))) != "boundary")
                continue;
            if (found)
                return false;                       // two boundaries: which one is meant?
            found = true;
            value = StringUtils::trim(piece.substr(equalsPos + 1));
        }
        if (!found)
            return false;

        const bool quoted = !value.empty() && value[0] == '"';
        if (quoted)
        {
            if (value.size() < 2 || value[value.size() - 1] != '"')
                return false;                       // the quote is never closed
            value = value.substr(1, value.size() - 2);
        }
        if (!isValidBoundary(value, quoted))
            return false;
        boundary = value;
        return true;
    }
}
