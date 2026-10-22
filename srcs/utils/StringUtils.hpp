#ifndef STRINGUTILS_HPP
#define STRINGUTILS_HPP

#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

// Small, stateless string helpers shared by the whole project.
namespace StringUtils
{
    // Converts any value that supports operator<< (int, size_t, ...) to a string.
    template <typename T>
    std::string toString(const T& value)
    {
        std::ostringstream stream;
        stream << value;
        return stream.str();
    }

    std::string toLower(const std::string& str);

    // Removes spaces, tabs, CR and LF from both ends.
    std::string trim(const std::string& str);

    // Splits on `delimiter` and skips empty parts: split("a,,b", ',') -> {"a", "b"}.
    std::vector<std::string> split(const std::string& str, char delimiter);

    // Writes & < > " ' as the HTML entities &amp; &lt; &gt; &quot; &#39; so that a text from
    // outside can be put in a page (as text or in an attribute) without becoming markup.
    std::string htmlEscape(const std::string& text);

    // Writes every byte except letters, digits and - . _ ~ as %XX (upper-case hex) so that a
    // name can be put in a URL: "a b#1" -> "a%20b%231", a UTF-8 letter -> one %XX per byte.
    std::string percentEncode(const std::string& text);

    // Parses a non-negative decimal number such as "8080".
    // Returns false for empty input, any non-digit character or overflow.
    bool parseNumber(const std::string& str, size_t& result);

    // Value 0-15 of a hex digit in either case, or -1 for any other character.
    int hexDigitValue(char c);

    // Parses a non-negative hexadecimal number such as "1f" or "A" (no "0x" prefix).
    // Returns false for empty input, any non-hex character or overflow; `result` is
    // only written on success.
    bool parseHex(const std::string& str, size_t& result);

    // Parses a size with an optional k/m/g suffix, like nginx: "512", "10k", "1m", "2g".
    // Returns false for invalid input or overflow.
    bool parseSize(const std::string& str, size_t& result);
}

#endif
