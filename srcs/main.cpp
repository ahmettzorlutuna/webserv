#include <iostream>
#include <string>

// Used when no configuration file is given on the command line.
const char* const DEFAULT_CONFIG_PATH = "config/default.conf";

int main(int argc, char** argv)
{
    if (argc > 2)
    {
        std::cerr << "Usage: " << argv[0] << " [configuration file]" << std::endl;
        return 1;
    }

    const std::string configPath = (argc == 2) ? argv[1] : DEFAULT_CONFIG_PATH;
    std::cout << "webserv: configuration file: " << configPath << std::endl;
    return 0;
}
