#include "http/Multipart.hpp"

#include <cstddef>
#include <cstring>
#include <vector>

#include "utils/StringUtils.hpp"

namespace
{
    const size_t MAX_BOUNDARY_LENGTH = 70;     // RFC 2046
    const size_t MAX_PARTS = 1000;
    const size_t MAX_PART_HEADER_BYTES = 8192;

    // True when `prefix` is what the text has at `pos` (never reads outside the text).
    bool startsWithAt(const std::string& text, size_t pos, const char* prefix)
    {
        return pos <= text.size() && text.compare(pos, std::strlen(prefix), prefix) == 0;
    }

    // What follows the boundary in a delimiter line: "--" closes the body; otherwise only
    // spaces and tabs may come before the CRLF. False for anything else: the text only looked
    // like a delimiter.
    bool readDelimiterEnd(const std::string& body, size_t at, bool& isClose, size_t& lineEnd)
    {
        if (startsWithAt(body, at, "--"))
        {
            isClose = true;
            lineEnd = at + 2;
            return true;
        }
        while (at < body.size() && (body[at] == ' ' || body[at] == '\t'))
            ++at;
        if (!startsWithAt(body, at, "\r\n"))
            return false;
        isClose = false;
        lineEnd = at + 2;
        return true;
    }

    // The position of the next real delimiter line ("--boundary" at the start of a line) at or
    // after `from`, or npos. `isClose` says whether it is the closing one, `lineEnd` where the
    // line ends.
    size_t findDelimiter(const std::string& body, const std::string& marker, size_t from,
                         bool& isClose, size_t& lineEnd)
    {
        const std::string lineStart = "\r\n" + marker;
        size_t pos = from;

        while (pos <= body.size())
        {
            size_t found = 0;
            if (pos != 0 || !startsWithAt(body, 0, marker.c_str()))
            {
                found = body.find(lineStart, pos);
                if (found == std::string::npos)
                    return std::string::npos;
                found += 2;                                  // point at the "--"
            }
            if (readDelimiterEnd(body, found + marker.size(), isClose, lineEnd))
                return found;
            pos = found + 1;                                 // a look-alike: keep searching
        }
        return std::string::npos;
    }

    // The parameters of "form-data; name="file"; filename="a.txt"". A quoted value may hold ';'
    // and \" . Other backslashes stay, so "C:\dir\a.txt" arrives whole.
    //Content-Disposition: form-data; name="file"; filename="photo.jpg"
    //value -> form-data; name="file"; filename="photo.jpg"
    bool parseDisposition(const std::string& value, Multipart::Part& part)
    {
        size_t i = value.find(';');
        bool hasName = false;

        if (StringUtils::toLower(StringUtils::trim(value.substr(0, i))) != "form-data")
            return false;
        while (i != std::string::npos && i < value.size())
        {
            ++i;                                             // past the ';'
            while (i < value.size() && (value[i] == ' ' || value[i] == '\t'))
                ++i;
            const size_t nameStart = i;
            while (i < value.size() && value[i] != '=' && value[i] != ';')
                ++i;
            const std::string name = StringUtils::toLower(
                StringUtils::trim(value.substr(nameStart, i - nameStart)));
            if (i >= value.size() || value[i] == ';')
                continue;                                    // a parameter without a value
            ++i;                                             // past the '='
            while (i < value.size() && (value[i] == ' ' || value[i] == '\t'))
                ++i;

            std::string parameter;
            if (i < value.size() && value[i] == '"')
            {
                bool closed = false;
                for (++i; i < value.size() && !closed; ++i) //pass the opening quote
                {
                    if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == '"')
                        parameter += value[++i];
                    else if (value[i] == '"')
                        closed = true;
                    else
                        parameter += value[i];
                }
                if (!closed)
                    return false;
                while (i < value.size() && value[i] != ';')
                    ++i;                                     // ignore what follows the quote
            }
            else
            {
                const size_t valueStart = i;
                while (i < value.size() && value[i] != ';')
                    ++i;
                parameter = StringUtils::trim(value.substr(valueStart, i - valueStart));
            }
            if (name == "name")
            {
                part.name = parameter;
                hasName = true;
            }
            else if (name == "filename")
            {
                part.fileName = parameter;
                part.hasFileName = true;
            }
        }
        return hasName;
    }

    // This function parses a single multipart section and extracts the name and filename from the Content-Disposition header.
    // One part: header lines, an empty line, then the data. The Content-Disposition decides
    // the name and the file name; the other headers are not needed.
    bool parsePart(const std::string& text, Multipart::Part& part)
    {
        const size_t headerEnd = text.find("\r\n\r\n");
        bool hasDisposition = false;

        if (headerEnd == std::string::npos || headerEnd > MAX_PART_HEADER_BYTES)
            return false;
        part.data = text.substr(headerEnd + 4);
        const std::string headers = text.substr(0, headerEnd + 2);   // every line ends with CRLF
        for (size_t lineStart = 0; lineStart < headers.size();)
        {
            const size_t lineEnd = headers.find("\r\n", lineStart);
            const std::string line = headers.substr(lineStart, lineEnd - lineStart);
            const size_t colonPos = line.find(':');

            lineStart = lineEnd + 2;
            if (colonPos == std::string::npos)
                return false;
            if (StringUtils::toLower(StringUtils::trim(line.substr(0, colonPos)))
                != "content-disposition")
                continue;
            if (hasDisposition || !parseDisposition(StringUtils::trim(line.substr(colonPos + 1)), part))
                return false;
            hasDisposition = true;
        }
        return hasDisposition;
    }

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
            //boundary=abc 123 is invalid, but boundary="abc 123" is valid
            if (!isBoundaryCharacter(value[i]) || (value[i] == ' ' && !wasQuoted))
                return false;
        }
        return true;
    }
}

namespace Multipart
{
    Part::Part()
        : name(), fileName(), hasFileName(false), data()
    {
    }

    bool parse(const std::string& body, const std::string& boundary, std::vector<Part>& parts)
    {
        const std::string marker = "--" + boundary;
        std::vector<Part> found; // temporary storage for the parts, only swapped to `parts` on success
        bool isClose = false;
        size_t lineEnd = 0;

        if (findDelimiter(body, marker, 0, isClose, lineEnd) == std::string::npos)
            return false;                                    // no opening delimiter
        while (!isClose)
        {
            // The CRLF that ends a delimiter line can also start the next delimiter (an empty
            // part), so the search starts two bytes back.
            const size_t partStart = lineEnd;
            const size_t next = findDelimiter(body, marker, partStart - 2, isClose, lineEnd);
            if (next == std::string::npos)
                return false;                                // never closed
            const size_t partEnd = (next >= partStart + 2) ? next - 2 : partStart;
            Part part;
            if (found.size() >= MAX_PARTS
                || !parsePart(body.substr(partStart, partEnd - partStart), part))
                return false;
            found.push_back(part);
        }
        parts.swap(found);
        return true;
    }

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
