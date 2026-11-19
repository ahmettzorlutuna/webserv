// Fuzz target for ConfigParser (libFuzzer): tests/tools/run_fuzz.sh builds and runs it.
//
// A configuration file may hold anything. The parser either accepts it or refuses it with
// ConfigParser::Error; any other exception, and any crash, is a bug. What it accepts must be
// usable: every server listens somewhere and has a location for "/".
#include <stdint.h>
#include <unistd.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "config/ConfigParser.hpp"
#include "utils/StringUtils.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    // In the directory the fuzzer runs in (obj/fuzz/config): nothing is left in /tmp.
    static const std::string path = "fuzz_input_" + StringUtils::toString(getpid()) + ".conf";

    {
        std::ofstream file(path.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
    try
    {
        ConfigParser                    parser(path);
        const std::vector<ServerConfig> servers = parser.parse();

        if (servers.empty())
            std::abort();
        for (size_t i = 0; i < servers.size(); ++i)
        {
            if (servers[i].getListens().empty() || servers[i].getLocations().empty())
                std::abort();
            servers[i].findLocation("/");
            servers[i].findLocation("/a/b/c");
        }
    }
    catch (const ConfigParser::Error&)
    {
    }
    return 0;
}
