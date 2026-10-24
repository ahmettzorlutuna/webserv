// Unit tests for the hexadecimal helpers of StringUtils. Run them from the repository root:
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/string_utils_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/string_utils_test && ./obj/string_utils_test
#include <limits>
#include <string>

#include "check.hpp"
#include "utils/StringUtils.hpp"

static bool parse(const std::string& text, size_t& value)
{
    return StringUtils::parseHex(text, value);
}

static void testHexDigitValue()
{
    CHECK(StringUtils::hexDigitValue('0') == 0);
    CHECK(StringUtils::hexDigitValue('9') == 9);
    CHECK(StringUtils::hexDigitValue('a') == 10);
    CHECK(StringUtils::hexDigitValue('f') == 15);
    CHECK(StringUtils::hexDigitValue('A') == 10);
    CHECK(StringUtils::hexDigitValue('F') == 15);

    // The characters right next to each range must be refused.
    CHECK(StringUtils::hexDigitValue('/') == -1);
    CHECK(StringUtils::hexDigitValue(':') == -1);
    CHECK(StringUtils::hexDigitValue('@') == -1);
    CHECK(StringUtils::hexDigitValue('G') == -1);
    CHECK(StringUtils::hexDigitValue('`') == -1);
    CHECK(StringUtils::hexDigitValue('g') == -1);
    CHECK(StringUtils::hexDigitValue(' ') == -1);
    CHECK(StringUtils::hexDigitValue('\0') == -1);
}

static void testParseHexValid()
{
    size_t value = 99;

    CHECK(parse("0", value) && value == 0);
    CHECK(parse("5", value) && value == 5);
    CHECK(parse("a", value) && value == 10);
    CHECK(parse("A", value) && value == 10);
    CHECK(parse("1f", value) && value == 31);
    CHECK(parse("20", value) && value == 32);
    CHECK(parse("ff", value) && value == 255);
    CHECK(parse("FfFf", value) && value == 65535);
    CHECK(parse("00ff", value) && value == 255);          // leading zeros are fine
    CHECK(parse("1000", value) && value == 4096);

    // The biggest value that fits in a size_t: all digits 'f'.
    const std::string biggest(sizeof(size_t) * 2, 'f');
    CHECK(parse(biggest, value) && value == std::numeric_limits<size_t>::max());
}

static void testParseHexInvalid()
{
    size_t value = 99;

    CHECK(!parse("", value));
    CHECK(!parse("g", value));
    CHECK(!parse("1g", value));
    CHECK(!parse("zz", value));
    CHECK(!parse("-1", value));
    CHECK(!parse("+1", value));
    CHECK(!parse(" 1", value));
    CHECK(!parse("1 ", value));
    CHECK(!parse("0x1f", value));
    CHECK(!parse("1;ext", value));
    CHECK(!parse("1\r", value));

    // One digit more than a size_t can hold.
    CHECK(!parse("1" + std::string(sizeof(size_t) * 2, '0'), value));
    CHECK(!parse(std::string(sizeof(size_t) * 2 + 1, 'f'), value));

    // A refused input must leave the output alone.
    CHECK(value == 99);
}

static void testHtmlEscape()
{
    CHECK(StringUtils::htmlEscape("") == "");
    CHECK(StringUtils::htmlEscape("plain text 123") == "plain text 123");
    CHECK(StringUtils::htmlEscape("a&b") == "a&amp;b");
    CHECK(StringUtils::htmlEscape("<b>") == "&lt;b&gt;");
    CHECK(StringUtils::htmlEscape("say \"hi\"") == "say &quot;hi&quot;");
    CHECK(StringUtils::htmlEscape("it's") == "it&#39;s");
    CHECK(StringUtils::htmlEscape("<script>alert(\"x\")</script>")
          == "&lt;script&gt;alert(&quot;x&quot;)&lt;/script&gt;");
    // One pass only: the "&" of an escape is not escaped again.
    CHECK(StringUtils::htmlEscape("&lt;") == "&amp;lt;");
    // UTF-8 bytes are not special in HTML.
    CHECK(StringUtils::htmlEscape("caf\xc3\xa9") == "caf\xc3\xa9");
}

static void testPercentEncode()
{
    CHECK(StringUtils::percentEncode("") == "");
    CHECK(StringUtils::percentEncode("file.txt") == "file.txt");
    CHECK(StringUtils::percentEncode("AZaz09-._~") == "AZaz09-._~");        // never encoded
    CHECK(StringUtils::percentEncode("a b") == "a%20b");
    CHECK(StringUtils::percentEncode("#?&=+/%") == "%23%3F%26%3D%2B%2F%25");
    CHECK(StringUtils::percentEncode("file name (1).txt") == "file%20name%20%281%29.txt");
    CHECK(StringUtils::percentEncode("<\">") == "%3C%22%3E");
    CHECK(StringUtils::percentEncode("caf\xc3\xa9") == "caf%C3%A9");          // every UTF-8 byte
    CHECK(StringUtils::percentEncode(std::string(1, '\0')) == "%00");
    CHECK(StringUtils::percentEncode("a\nb") == "a%0Ab");
    CHECK(StringUtils::percentEncode("\x7f") == "%7F");
}

int main()
{
    testHexDigitValue();
    testParseHexValid();
    testParseHexInvalid();
    testHtmlEscape();
    testPercentEncode();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
