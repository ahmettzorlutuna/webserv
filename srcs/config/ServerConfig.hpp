#ifndef SERVERCONFIG_HPP
#define SERVERCONFIG_HPP

#include <string>
#include <vector>

#include "config/LocationConfig.hpp"

// One `listen` address. Without a host the server listens on every interface.
struct ListenAddress
{
    std::string host;   // "0.0.0.0" by default
    int         port;

    ListenAddress();
    ListenAddress(const std::string& listenHost, int listenPort);
};

// Settings of one `server` block. Its locations already contain the values
// they inherit from the server (root, index, error_page, ...).
// Config objects never change after parsing: Router and ListenSocket keep
// pointers to them.
class ServerConfig
{
public:
    ServerConfig();
    ServerConfig(const ServerConfig& other);
    ServerConfig& operator=(const ServerConfig& other);
    ~ServerConfig();

    // --- Filled by ConfigParser ---
    void addListen(const ListenAddress& address);
    void addServerName(const std::string& name);
    void addLocation(const LocationConfig& location);

    // --- Read by the rest of the server ---
    const std::vector<ListenAddress>&  getListens() const;
    const std::vector<std::string>&    getServerNames() const;
    const std::vector<LocationConfig>& getLocations() const;

    // True if the Host header (e.g. "example.com:8080") names this server.
    bool matchesName(const std::string& hostHeader) const;

    // Longest matching location for a URI path. Always finds one, because
    // ConfigParser gives every server a "location /".
    const LocationConfig& findLocation(const std::string& path) const;

private:
    std::vector<ListenAddress>  _listens;
    std::vector<std::string>    _serverNames;
    std::vector<LocationConfig> _locations;
};

#endif
