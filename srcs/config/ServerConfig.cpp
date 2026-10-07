#include "config/ServerConfig.hpp"

ListenAddress::ListenAddress()
    : host("0.0.0.0"), port(0)
{
}

ListenAddress::ListenAddress(const std::string& listenHost, int listenPort)
    : host(listenHost), port(listenPort)
{
}

ServerConfig::ServerConfig()
    : _listens(), _serverNames(), _locations()
{
}

ServerConfig::ServerConfig(const ServerConfig& other)
    : _listens(other._listens),
      _serverNames(other._serverNames),
      _locations(other._locations)
{
}

ServerConfig& ServerConfig::operator=(const ServerConfig& other)
{
    if (this != &other)
    {
        _listens = other._listens;
        _serverNames = other._serverNames;
        _locations = other._locations;
    }
    return *this;
}

ServerConfig::~ServerConfig()
{
}

// --- Setters (ConfigParser) -------------------------------------------------

void ServerConfig::addListen(const ListenAddress& address)
{
    _listens.push_back(address);
}

void ServerConfig::addServerName(const std::string& name)
{
    _serverNames.push_back(name);
}

void ServerConfig::addLocation(const LocationConfig& location)
{
    _locations.push_back(location);
}

// --- Getters ----------------------------------------------------------------

const std::vector<ListenAddress>& ServerConfig::getListens() const
{
    return _listens;
}

const std::vector<std::string>& ServerConfig::getServerNames() const
{
    return _serverNames;
}

const std::vector<LocationConfig>& ServerConfig::getLocations() const
{
    return _locations;
}

bool ServerConfig::matchesName(const std::string& hostHeader) const
{
    // TODO(phase 2, core): drop the ":port" part of the Host header and compare
    // the rest with _serverNames, ignoring case.
    (void)hostHeader;
    return false;
}

const LocationConfig& ServerConfig::findLocation(const std::string& path) const
{
    // TODO(phase 2, core): longest prefix match on path segment boundaries:
    // "/kapouet" matches "/kapouet" and "/kapouet/x", but not "/kapouetX".
    (void)path;
    return _locations.at(0);
}
