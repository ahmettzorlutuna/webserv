#include "config/ServerConfig.hpp"

#include <algorithm>
#include <cstddef>

#include "utils/StringUtils.hpp"

// "/kapouet" matches "/kapouet", "/kapouet/" and "/kapouet/x", but not "/kapouetX".
static bool matchesPrefix(const std::string& prefix, const std::string& path)
{
    if (prefix.empty() || path.compare(0, prefix.size(), prefix) != 0)
        return false;
    return path.size() == prefix.size()
        || prefix[prefix.size() - 1] == '/'
        || path[prefix.size()] == '/';
}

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
    // "Example.com:8080" -> "example.com". ConfigParser already lowercased _serverNames.
    const std::string name = StringUtils::toLower(hostHeader.substr(0, hostHeader.find(':')));
    return std::find(_serverNames.begin(), _serverNames.end(), name) != _serverNames.end();
}

const LocationConfig& ServerConfig::findLocation(const std::string& path) const
{
    const LocationConfig* best = NULL;
    for (size_t i = 0; i < _locations.size(); ++i)
    {
        const std::string& prefix = _locations[i].getPath();
        if (matchesPrefix(prefix, path) && (best == NULL || prefix.size() > best->getPath().size()))
            best = &_locations[i];
    }
    if (best == NULL)
        return _locations.at(0);
    return *best;
}
