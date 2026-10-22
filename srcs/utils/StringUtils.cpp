#include "utils/StringUtils.hpp"

#include <cctype>
#include <limits>

namespace StringUtils
{
    std::string toLower(const std::string& str)
    {
        std::string result(str);
        for (size_t i = 0; i < result.size(); ++i)
            result[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(result[i])));
        return result;
    }

    std::string trim(const std::string& str)
    {
        const char* whitespace = " \t\r\n";
        const std::string::size_type start = str.find_first_not_of(whitespace);
        if (start == std::string::npos)
            return "";
        const std::string::size_type end = str.find_last_not_of(whitespace);
        return str.substr(start, end - start + 1);
    }

    std::vector<std::string> split(const std::string& str, char delimiter)
    {
        std::vector<std::string> parts;
        std::istringstream stream(str);
        std::string part;
        while (std::getline(stream, part, delimiter))
        {
            if (!part.empty())
                parts.push_back(part);
        }
        return parts;
    }

    bool parseNumber(const std::string& str, size_t& result)
    {
        if (str.empty())
            return false;
        const size_t max = std::numeric_limits<size_t>::max();
        size_t value = 0;
        for (size_t i = 0; i < str.size(); ++i)
        {
            if (!std::isdigit(static_cast<unsigned char>(str[i])))
                return false;
            const size_t digit = static_cast<size_t>(str[i] - '0');
            if (value > (max - digit) / 10)
                return false;
            value = value * 10 + digit;
        }
        result = value;
        return true;
    }

    std::string htmlEscape(const std::string& text)
    {
        std::string result;

        for (size_t i = 0; i < text.size(); ++i)
        {
            switch (text[i])
            {
                case '&':  result += "&amp;";  break;
                case '<':  result += "&lt;";   break;
                case '>':  result += "&gt;";   break;
                case '"':  result += "&quot;"; break;
                case '\'': result += "&#39;";  break;
                default:   result += text[i];
            }
        }
        return result;
    }

    std::string percentEncode(const std::string& text)
    {
        const char* const hexDigits = "0123456789ABCDEF";
        std::string result;

        for (size_t i = 0; i < text.size(); ++i)
        {
            const unsigned char byte = static_cast<unsigned char>(text[i]);
            const bool isPlain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')
                              || (byte >= '0' && byte <= '9')
                              || byte == '-' || byte == '.' || byte == '_' || byte == '~';
            if (isPlain)
            {
                result += text[i];
                continue;
            }
            result += '%';
            result += hexDigits[byte >> 4];
            result += hexDigits[byte & 0x0f];
        }
        return result;
    }

    int hexDigitValue(char c)
    {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }

    bool parseHex(const std::string& str, size_t& result)
    {
        if (str.empty())
            return false;
        const size_t max = std::numeric_limits<size_t>::max();
        size_t value = 0;
        for (size_t i = 0; i < str.size(); ++i)
        {
            const int digit = hexDigitValue(str[i]);
            if (digit < 0)
                return false;
            if (value > (max - static_cast<size_t>(digit)) / 16)
                return false;
            value = value * 16 + static_cast<size_t>(digit);
        }
        result = value;
        return true;
    }

    bool parseSize(const std::string& str, size_t& result)
    {
        if (str.empty())
            return false;
        size_t multiplier = 1;
        const char suffix = static_cast<char>(std::tolower(static_cast<unsigned char>(str[str.size() - 1])));
        if (suffix == 'k')
            multiplier = 1024;
        else if (suffix == 'm')
            multiplier = 1024 * 1024;
        else if (suffix == 'g')
            multiplier = 1024 * 1024 * 1024;

        const std::string digits = (multiplier == 1) ? str : str.substr(0, str.size() - 1);
        size_t value = 0;
        if (!parseNumber(digits, value))
            return false;
        if (value > std::numeric_limits<size_t>::max() / multiplier)
            return false;
        result = value * multiplier;
        return true;
    }
}
