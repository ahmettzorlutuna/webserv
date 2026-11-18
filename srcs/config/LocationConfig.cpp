#include "config/LocationConfig.hpp"

#include <algorithm>

// Values used when the configuration file does not set them (nginx-like).
const char* const DEFAULT_ROOT = "./www";
const char* const DEFAULT_INDEX = "index.html";
const size_t      DEFAULT_CLIENT_MAX_BODY_SIZE = 1024 * 1024; // 1m

// Without `allow_methods` a location is read-only: GET and HEAD.
static std::vector<std::string> defaultMethods()
{
    std::vector<std::string> methods;

    methods.push_back("GET");
    methods.push_back("HEAD");
    return methods;
}

LocationConfig::LocationConfig()
    : _path("/"),
      _root(DEFAULT_ROOT),
      _alias(),
      _indexFiles(1, DEFAULT_INDEX),
      _autoindex(false),
      _allowedMethods(defaultMethods()),
      _returnCode(0),
      _returnTarget(),
      _uploadStore(),
      _cgiInterpreters(),
      _clientMaxBodySize(DEFAULT_CLIENT_MAX_BODY_SIZE),
      _errorPages()
{
}

LocationConfig::LocationConfig(const LocationConfig& other)
    : _path(other._path),
      _root(other._root),
      _alias(other._alias),
      _indexFiles(other._indexFiles),
      _autoindex(other._autoindex),
      _allowedMethods(other._allowedMethods),
      _returnCode(other._returnCode),
      _returnTarget(other._returnTarget),
      _uploadStore(other._uploadStore),
      _cgiInterpreters(other._cgiInterpreters),
      _clientMaxBodySize(other._clientMaxBodySize),
      _errorPages(other._errorPages)
{
}

LocationConfig& LocationConfig::operator=(const LocationConfig& other)
{
    if (this != &other)
    {
        _path = other._path;
        _root = other._root;
        _alias = other._alias;
        _indexFiles = other._indexFiles;
        _autoindex = other._autoindex;
        _allowedMethods = other._allowedMethods;
        _returnCode = other._returnCode;
        _returnTarget = other._returnTarget;
        _uploadStore = other._uploadStore;
        _cgiInterpreters = other._cgiInterpreters;
        _clientMaxBodySize = other._clientMaxBodySize;
        _errorPages = other._errorPages;
    }
    return *this;
}

LocationConfig::~LocationConfig()
{
}

// --- Setters (ConfigParser) -------------------------------------------------

void LocationConfig::setPath(const std::string& path)
{
    _path = path;
}

void LocationConfig::setRoot(const std::string& root)
{
    _root = root;
}

void LocationConfig::setAlias(const std::string& alias)
{
    _alias = alias;
}

void LocationConfig::setIndexFiles(const std::vector<std::string>& indexFiles)
{
    _indexFiles = indexFiles;
}

void LocationConfig::setAutoindex(bool enabled)
{
    _autoindex = enabled;
}

void LocationConfig::setAllowedMethods(const std::vector<std::string>& methods)
{
    _allowedMethods = methods;
}

void LocationConfig::setReturn(int code, const std::string& target)
{
    _returnCode = code;
    _returnTarget = target;
}

void LocationConfig::setUploadStore(const std::string& directory)
{
    _uploadStore = directory;
}

void LocationConfig::setCgiInterpreter(const std::string& extension, const std::string& interpreter)
{
    _cgiInterpreters[extension] = interpreter;
}

void LocationConfig::setClientMaxBodySize(size_t maxBytes)
{
    _clientMaxBodySize = maxBytes;
}

void LocationConfig::setErrorPage(int status, const std::string& uri)
{
    _errorPages[status] = uri;
}

// --- Getters ----------------------------------------------------------------

const std::string& LocationConfig::getPath() const
{
    return _path;
}

const std::string& LocationConfig::getRoot() const
{
    return _root;
}

const std::string& LocationConfig::getAlias() const
{
    return _alias;
}

const std::vector<std::string>& LocationConfig::getIndexFiles() const
{
    return _indexFiles;
}

bool LocationConfig::isAutoindexOn() const
{
    return _autoindex;
}

const std::vector<std::string>& LocationConfig::getAllowedMethods() const
{
    return _allowedMethods;
}

// Exactly the listed methods: `allow_methods GET` refuses HEAD. (nginx lets HEAD in with GET;
// the 42 tester wants a 405 for it.)
bool LocationConfig::isMethodAllowed(const std::string& method) const
{
    return std::find(_allowedMethods.begin(), _allowedMethods.end(), method) != _allowedMethods.end();
}

int LocationConfig::getReturnCode() const
{
    return _returnCode;
}

const std::string& LocationConfig::getReturnTarget() const
{
    return _returnTarget;
}

const std::string& LocationConfig::getUploadStore() const
{
    return _uploadStore;
}

std::string LocationConfig::getCgiInterpreter(const std::string& extension) const
{
    std::map<std::string, std::string>::const_iterator it = _cgiInterpreters.find(extension);
    if (it == _cgiInterpreters.end())
        return "";
    return it->second;
}

size_t LocationConfig::getClientMaxBodySize() const
{
    return _clientMaxBodySize;
}

std::string LocationConfig::getErrorPage(int status) const
{
    std::map<int, std::string>::const_iterator it = _errorPages.find(status);
    if (it == _errorPages.end())
        return "";
    return it->second;
}

std::string LocationConfig::mapToFilesystem(const std::string& uriPath) const
{
    // root (nginx): the whole URI is appended: root "./www", "/a/b" -> "./www/a/b".
    if (_alias.empty())
        return _root + uriPath;
    // alias (subject's /kapouet example): the location prefix is replaced:
    // location "/kapouet", alias "/tmp/www", "/kapouet/pouic" -> "/tmp/www/pouic".
    // A trailing '/' of the prefix stays in the result, so "/" keeps its slash too.
    size_t prefixLength = _path.size();
    if (prefixLength > 0 && _path[prefixLength - 1] == '/')
        --prefixLength;
    std::string rest = uriPath.substr(std::min(prefixLength, uriPath.size()));
    if (!rest.empty() && rest[0] != '/')
        rest = "/" + rest;
    return _alias + rest;
}
