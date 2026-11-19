#include "cgi/CgiResponseParser.hpp"

#include <cctype>
#include <utility>
#include <vector>

#include "utils/StringUtils.hpp"

namespace
{
    const int  FIRST_FINAL_STATUS = 200;           // 1xx answers are never the final one
    const int  LAST_STATUS = 599;
    const int  STATUS_DIGITS = 3;
    const int  REDIRECT_STATUS = 302;              // a Location without a Status
    const char DEFAULT_CONTENT_TYPE[] = "text/html";

    // Everything the header lines said, read before `response` is touched.
    struct CgiHeaders
    {
        bool        hasStatus;
        int         status;
        bool        hasLocation;
        std::string contentType;
        std::vector<std::pair<std::string, std::string> > others;   // as the script wrote them

        CgiHeaders() : hasStatus(false), status(0), hasLocation(false), contentType(), others() {}
    };

    // The empty line that ends the headers: "\r\n\r\n" or "\n\n", whichever comes first.
    bool findHeaderEnd(const std::string& raw, std::string::size_type& position,
                       std::string::size_type& length)
    {
        const std::string::size_type crlf = raw.find("\r\n\r\n");
        const std::string::size_type lf = raw.find("\n\n");

        if (crlf == std::string::npos && lf == std::string::npos)
            return false;
        if (lf == std::string::npos || (crlf != std::string::npos && crlf < lf))
        {
            position = crlf;
            length = 4;
        }
        else
        {
            position = lf;
            length = 2;
        }
        return true;
    }

    bool hasControlCharacter(const std::string& text)
    {
        for (size_t i = 0; i < text.size(); ++i)
        {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            if ((c < ' ' && c != '\t') || c == 0x7f)
                return true;
        }
        return false;
    }

    // A header name is one word: no space, no control character.
    bool isValidName(const std::string& name)
    {
        return !name.empty() && !hasControlCharacter(name)
            && name.find_first_of(" \t") == std::string::npos;
    }

    // "404 Not Found" or "404": three digits, then the end or a space (the reason is ours).
    bool parseStatus(const std::string& value, int& status)
    {
        if (value.size() < static_cast<size_t>(STATUS_DIGITS))
            return false;
        status = 0;
        for (int i = 0; i < STATUS_DIGITS; ++i)
        {
            if (!std::isdigit(static_cast<unsigned char>(value[i])))
                return false;
            status = status * 10 + (value[i] - '0');
        }
        if (value.size() > static_cast<size_t>(STATUS_DIGITS) && value[STATUS_DIGITS] != ' ')
            return false;
        return status >= FIRST_FINAL_STATUS && status <= LAST_STATUS;
    }

    // Remembers one header. False when its value is not acceptable (a bad Status).
    bool storeHeader(const std::string& name, const std::string& value, CgiHeaders& headers)
    {
        const std::string lowerName = StringUtils::toLower(name);

        if (lowerName == "status")
        {
            headers.hasStatus = true;
            return parseStatus(value, headers.status);
        }
        if (lowerName == "content-type")
            headers.contentType = value;
        else if (lowerName != "content-length" && lowerName != "transfer-encoding"
                 && lowerName != "connection")
        {
            if (lowerName == "location")
                headers.hasLocation = true;
            headers.others.push_back(std::make_pair(name, value));
        }
        return true;
    }

    // One line "Name: value" (its "\r" already removed).
    bool readLine(const std::string& line, CgiHeaders& headers)
    {
        const std::string::size_type colon = line.find(':');

        if (colon == std::string::npos)
            return false;
        const std::string name = line.substr(0, colon);
        const std::string value = StringUtils::trim(line.substr(colon + 1));

        if (!isValidName(name) || hasControlCharacter(value))
            return false;
        return storeHeader(name, value, headers);
    }

    // All the lines of the header block (the text before the empty line).
    bool readHeaders(const std::string& block, CgiHeaders& headers)
    {
        std::string::size_type start = 0;

        while (start <= block.size())
        {
            std::string::size_type newline = block.find('\n', start);
            if (newline == std::string::npos)
                newline = block.size();
            std::string line = block.substr(start, newline - start);
            if (!line.empty() && line[line.size() - 1] == '\r')
                line.erase(line.size() - 1);
            if (!readLine(line, headers))
                return false;
            start = newline + 1;
        }
        return true;
    }
}

bool CgiResponseParser::parse(std::string& raw, HttpResponse& response)
{
    std::string::size_type endPosition = 0;
    std::string::size_type endLength = 0;
    CgiHeaders headers;

    // An empty header block ("\n\nbody") has no Content-Type, Status or Location: not valid.
    if (!findHeaderEnd(raw, endPosition, endLength) || endPosition == 0)
        return false;
    if (!readHeaders(raw.substr(0, endPosition), headers))
        return false;

    // Nothing above can fail any more: from here on `response` is changed.
    if (headers.hasStatus)
        response.setStatus(headers.status);
    else
        response.setStatus(headers.hasLocation ? REDIRECT_STATUS : 200);
    for (size_t i = 0; i < headers.others.size(); ++i)
        response.addHeader(headers.others[i].first, headers.others[i].second);
    // The headers are cut off, and what is left is the body: it stays in its own memory.
    raw.erase(0, endPosition + endLength);
    response.takeBody(raw, headers.contentType.empty() ? DEFAULT_CONTENT_TYPE : headers.contentType);
    return true;
}
