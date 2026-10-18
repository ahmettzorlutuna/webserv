#include <csignal>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "config/ConfigParser.hpp"
#include "core/ServerManager.hpp"

// Used when no configuration file is given on the command line.
const char* const DEFAULT_CONFIG_PATH = "config/default.conf";

int main(int argc, char** argv)
{
    if (argc > 2)
    {
        std::cerr << "Usage: " << argv[0] << " [configuration file]" << std::endl;
        return 1;
    }

    // A client that disconnects while we send must not kill the server:
    // send() then returns -1 instead of raising SIGPIPE.
    std::signal(SIGPIPE, SIG_IGN);

    const std::string configPath = (argc == 2) ? argv[1] : DEFAULT_CONFIG_PATH;
    try
    {
        ConfigParser                    parser(configPath);
        const std::vector<ServerConfig> servers = parser.parse();
        ServerManager                   manager(servers);
        manager.run();
    }
    catch (const std::exception& e)
    {
        std::cerr << "webserv: [emerg] " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
