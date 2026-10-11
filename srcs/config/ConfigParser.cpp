#include "config/ConfigParser.hpp"

#include <cctype>
#include <fstream>
#include <sstream>

#include "utils/StringUtils.hpp"

// Used as `max` in expectArgs() when a directive takes any number of arguments.
const size_t ANY_COUNT = static_cast<size_t>(-1);
const size_t MAX_PORT = 65535;

// --- File-local helpers -----------------------------------------------------

static std::string quoted(const std::string& text)
{
    return "\"" + text + "\"";
}

// "{", "}" and ";" are always tokens on their own.
static bool isSpecialChar(char c)
{
    return c == '{' || c == '}' || c == ';';
}

static bool isSpecialToken(const std::string& text)
{
    return text.size() == 1 && isSpecialChar(text[0]);
}

static bool isDelimiter(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) || isSpecialChar(c) || c == '#';
}

static bool isKnownDirective(const std::string& name)
{
    static const char* const names[] = {
        "server", "location", "listen", "server_name", "root", "alias", "index", "autoindex",
        "error_page", "client_max_body_size", "allow_methods", "return", "upload_store", "cgi"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        if (name == names[i])
            return true;
    }
    return false;
}

// Directives that may appear more than once in the same block.
static bool isRepeatable(const std::string& name)
{
    return name == "listen" || name == "server_name" || name == "error_page" || name == "cgi";
}

static bool isRedirectCode(size_t code)
{
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

static bool isSupportedMethod(const std::string& method)
{
    return method == "GET" || method == "HEAD" || method == "POST" || method == "DELETE";
}

// "./www/" -> "./www"; a lone "/" stays as it is.
static std::string withoutTrailingSlash(const std::string& path)
{
    std::string result(path);
    while (result.size() > 1 && result[result.size() - 1] == '/')
        result.erase(result.size() - 1);
    return result;
}

static std::string addressToText(const ListenAddress& address)
{
    return address.host + ":" + StringUtils::toString(address.port);
}

// --- Construction -----------------------------------------------------------

ConfigParser::Error::Error(const std::string& message)
    : std::runtime_error(message)
{
}

ConfigParser::ConfigParser(const std::string& path)
    : _path(path), _tokens(), _pos(0)
{
}

ConfigParser::~ConfigParser()
{
}

std::vector<ServerConfig> ConfigParser::parse()
{
    _tokens.clear();
    _pos = 0;
    tokenize(readFile());

    std::vector<ServerBlock> blocks;
    while (_pos < _tokens.size())
        blocks.push_back(parseServerBlock());
    if (blocks.empty())
        throw Error("no \"server\" block in " + _path);

    std::vector<ServerConfig> servers;
    for (size_t i = 0; i < blocks.size(); ++i)
        servers.push_back(buildServer(blocks[i]));
    validateListens(servers, blocks);
    return servers;
}

// --- Syntax step ------------------------------------------------------------

std::string ConfigParser::readFile() const
{
    std::ifstream file(_path.c_str());
    if (!file.is_open())
        throw Error("open() " + quoted(_path) + " failed");
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

void ConfigParser::tokenize(const std::string& content)
{
    int    line = 1;
    size_t i = 0;
    while (i < content.size())
    {
        const char c = content[i];
        if (c == '#')                       // comment: skip to the end of the line
        {
            while (i < content.size() && content[i] != '\n')
                ++i;
        }
        else if (std::isspace(static_cast<unsigned char>(c)))
        {
            if (c == '\n')
                ++line;
            ++i;
        }
        else
        {
            size_t end = i + 1;
            if (!isSpecialChar(c))
            {
                while (end < content.size() && !isDelimiter(content[end]))
                    ++end;
            }
            Token token;
            token.text = content.substr(i, end - i);
            token.line = line;
            _tokens.push_back(token);
            i = end;
        }
    }
}

const ConfigParser::Token& ConfigParser::nextToken(const char* expected)
{
    if (_pos >= _tokens.size())
    {
        const int line = _tokens.empty() ? 1 : _tokens.back().line;
        throw errorAt(std::string("unexpected end of file, expecting ") + expected, line);
    }
    return _tokens[_pos++];
}

void ConfigParser::expectOpeningBrace(const Token& keyword)
{
    const Token& token = nextToken("\"{\"");
    if (token.text != "{")
        throw errorAt("directive " + quoted(keyword.text) + " has no opening \"{\"", token.line);
}

// server { <directive>* <location>* }
ConfigParser::ServerBlock ConfigParser::parseServerBlock()
{
    const Token& keyword = nextToken("\"server\"");
    if (isSpecialToken(keyword.text))
        throw errorAt("unexpected " + quoted(keyword.text), keyword.line);
    if (keyword.text != "server" && isKnownDirective(keyword.text))
        throw errorAt(quoted(keyword.text) + " directive is not allowed here", keyword.line);
    if (keyword.text != "server")
        throw errorAt("unknown directive " + quoted(keyword.text), keyword.line);
    expectOpeningBrace(keyword);

    ServerBlock block;
    block.line = keyword.line;
    while (true)
    {
        const Token& token = nextToken("\"}\"");
        if (token.text == "}")
            return block;
        if (token.text == "server")
            throw errorAt("\"server\" directive is not allowed here", token.line);
        if (token.text == "location")
            block.locations.push_back(parseLocationBlock(token));
        else
            block.directives.push_back(parseDirective(token));
    }
}

// location <path> { <directive>* }   (nested locations are not supported)
ConfigParser::LocationBlock ConfigParser::parseLocationBlock(const Token& keyword)
{
    const Token& path = nextToken("a location path");
    if (isSpecialToken(path.text))
        throw errorAt("invalid number of arguments in \"location\" directive", path.line);
    expectOpeningBrace(keyword);

    LocationBlock block;
    block.path = path.text;
    block.line = keyword.line;
    while (true)
    {
        const Token& token = nextToken("\"}\"");
        if (token.text == "}")
            return block;
        if (token.text == "location" || token.text == "server")
            throw errorAt(quoted(token.text) + " directive is not allowed here", token.line);
        block.directives.push_back(parseDirective(token));
    }
}

// <name> <arg>* ;
ConfigParser::Directive ConfigParser::parseDirective(const Token& name)
{
    if (isSpecialToken(name.text))
        throw errorAt("unexpected " + quoted(name.text), name.line);

    Directive directive;
    directive.name = name.text;
    directive.line = name.line;
    while (true)
    {
        const Token& token = nextToken("\";\" or \"}\"");
        if (token.text == ";")
            return directive;
        if (token.text == "{" || token.text == "}")
            throw errorAt("directive " + quoted(name.text) + " is not terminated by \";\"", token.line);
        directive.args.push_back(token.text);
    }
}

// --- Semantic step ----------------------------------------------------------

ServerConfig ConfigParser::buildServer(const ServerBlock& block) const
{
    ServerConfig          server;
    LocationConfig        defaults;     // server-level values, inherited by every location
    std::set<std::string> seen;
    for (size_t i = 0; i < block.directives.size(); ++i)
    {
        checkDuplicate(block.directives[i], seen);
        applyServerDirective(block.directives[i], server, defaults);
    }
    if (server.getListens().empty())
        throw errorAt("no \"listen\" directive in \"server\" block", block.line);
    addLocations(block, defaults, server);
    return server;
}

// Locations are built after the whole server block was read, so a server
// directive written below a location block is inherited too.
void ConfigParser::addLocations(const ServerBlock& block, const LocationConfig& defaults,
                                ServerConfig& server) const
{
    std::set<std::string> paths;
    for (size_t i = 0; i < block.locations.size(); ++i)
    {
        const LocationBlock& location = block.locations[i];
        const std::string    path = withoutTrailingSlash(location.path);
        if (path[0] != '/')
            throw errorAt("invalid location path " + quoted(location.path), location.line);
        if (!paths.insert(path).second)
            throw errorAt("duplicate location " + quoted(path), location.line);
        server.addLocation(buildLocation(location, path, defaults));
    }
    if (paths.count("/") == 0)
    {
        LocationConfig root(defaults);      // implicit "location /": findLocation() always finds one
        root.setPath("/");
        server.addLocation(root);
    }
}

LocationConfig ConfigParser::buildLocation(const LocationBlock& block, const std::string& path,
                                           const LocationConfig& defaults) const
{
    LocationConfig        location(defaults);
    std::set<std::string> seen;
    location.setPath(path);
    for (size_t i = 0; i < block.directives.size(); ++i)
    {
        checkDuplicate(block.directives[i], seen);
        applyLocationDirective(block.directives[i], location);
    }
    if (seen.count("root") != 0 && seen.count("alias") != 0)
        throw errorAt("\"root\" and \"alias\" can not be used in the same location", block.line);
    return location;
}

void ConfigParser::applyServerDirective(const Directive& directive, ServerConfig& server,
                                        LocationConfig& defaults) const
{
    if (directive.name == "listen")
        addListen(directive, server);
    else if (directive.name == "server_name")
    {
        expectArgs(directive, 1, ANY_COUNT);
        for (size_t i = 0; i < directive.args.size(); ++i)
            server.addServerName(StringUtils::toLower(directive.args[i]));
    }
    else if (directive.name == "alias" || directive.name == "upload_store" || directive.name == "cgi")
        throw notAllowedHere(directive);
    else
        applyCommonDirective(directive, defaults);
}

void ConfigParser::applyLocationDirective(const Directive& directive, LocationConfig& location) const
{
    if (directive.name == "listen" || directive.name == "server_name")
        throw notAllowedHere(directive);
    if (directive.name == "alias")
    {
        expectArgs(directive, 1, 1);
        location.setAlias(withoutTrailingSlash(directive.args[0]));
    }
    else if (directive.name == "upload_store")
    {
        expectArgs(directive, 1, 1);
        location.setUploadStore(withoutTrailingSlash(directive.args[0]));
    }
    else if (directive.name == "cgi")
        parseCgi(directive, location);
    else
        applyCommonDirective(directive, location);
}

// Directives allowed both in a server block and in a location block.
void ConfigParser::applyCommonDirective(const Directive& directive, LocationConfig& location) const
{
    const std::string& name = directive.name;
    if (name == "root")
    {
        expectArgs(directive, 1, 1);
        location.setRoot(withoutTrailingSlash(directive.args[0]));
    }
    else if (name == "index")
    {
        expectArgs(directive, 1, ANY_COUNT);
        location.setIndexFiles(directive.args);
    }
    else if (name == "autoindex")
        parseAutoindex(directive, location);
    else if (name == "error_page")
        parseErrorPage(directive, location);
    else if (name == "client_max_body_size")
        parseBodySize(directive, location);
    else if (name == "allow_methods")
        parseAllowMethods(directive, location);
    else if (name == "return")
        parseReturn(directive, location);
    else
        throw errorAt("unknown directive " + quoted(name), directive.line);
}

// Several servers may share an address (virtual hosts) only with different
// server names, and one port can not mix "0.0.0.0" with a specific IP.
void ConfigParser::validateListens(const std::vector<ServerConfig>& servers,
                                   const std::vector<ServerBlock>& blocks) const
{
    std::set<std::string> usedNames;      // "host:port name"
    HostsByPort           hostsByPort;
    for (size_t i = 0; i < servers.size(); ++i)
    {
        const std::vector<ListenAddress>& listens = servers[i].getListens();
        for (size_t j = 0; j < listens.size(); ++j)
        {
            checkWildcardConflict(listens[j], hostsByPort, blocks[i].line);
            checkNameConflict(servers[i], listens[j], usedNames, blocks[i].line);
        }
    }
}

void ConfigParser::checkNameConflict(const ServerConfig& server, const ListenAddress& listen,
                                     std::set<std::string>& usedNames, int line) const
{
    const std::string        address = addressToText(listen);
    std::vector<std::string> names = server.getServerNames();
    if (names.empty())
        names.push_back("");
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (!usedNames.insert(address + " " + names[i]).second)
            throw errorAt("conflicting server name " + quoted(names[i]) + " on " + address, line);
    }
}

void ConfigParser::checkWildcardConflict(const ListenAddress& listen, HostsByPort& hostsByPort,
                                         int line) const
{
    std::set<std::string>& hosts = hostsByPort[listen.port];
    const bool             isWildcard = (listen.host == "0.0.0.0");
    for (std::set<std::string>::const_iterator it = hosts.begin(); it != hosts.end(); ++it)
    {
        if (*it != listen.host && (isWildcard || *it == "0.0.0.0"))
        {
            throw errorAt("listen " + quoted(addressToText(listen)) + " conflicts with "
                          + quoted(*it + ":" + StringUtils::toString(listen.port)), line);
        }
    }
    hosts.insert(listen.host);
}

// --- Directive parsers ------------------------------------------------------

void ConfigParser::addListen(const Directive& directive, ServerConfig& server) const
{
    const ListenAddress               address = parseListen(directive);
    const std::vector<ListenAddress>& listens = server.getListens();
    for (size_t i = 0; i < listens.size(); ++i)
    {
        if (listens[i].host == address.host && listens[i].port == address.port)
            throw errorAt("duplicate listen " + quoted(addressToText(address)), directive.line);
    }
    server.addListen(address);
}

// listen 8080;  listen 127.0.0.1:8080;  listen localhost:8080;  listen *:8080;
ListenAddress ConfigParser::parseListen(const Directive& directive) const
{
    expectArgs(directive, 1, 1);
    const std::string&           value = directive.args[0];
    const std::string::size_type colon = value.rfind(':');
    std::string                  host = "0.0.0.0";
    std::string                  port = value;
    if (colon != std::string::npos)
    {
        host = value.substr(0, colon);
        port = value.substr(colon + 1);
    }
    if (host == "*")
        host = "0.0.0.0";
    if (host.empty())
        throw errorAt("no host in " + quoted(value) + " of the \"listen\" directive", directive.line);

    size_t number = 0;
    if (!StringUtils::parseNumber(port, number) || number < 1 || number > MAX_PORT)
        throw errorAt("invalid port in " + quoted(value) + " of the \"listen\" directive", directive.line);
    return ListenAddress(host, static_cast<int>(number));
}

void ConfigParser::parseAutoindex(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 1, 1);
    const std::string& value = directive.args[0];
    if (value != "on" && value != "off")
    {
        throw errorAt("invalid value " + quoted(value)
                      + " in \"autoindex\" directive, it must be \"on\" or \"off\"", directive.line);
    }
    location.setAutoindex(value == "on");
}

// error_page 500 502 503 504 /errors/50x.html;
void ConfigParser::parseErrorPage(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 2, ANY_COUNT);
    const std::string& uri = directive.args[directive.args.size() - 1];
    if (uri[0] != '/')
        throw errorAt("error page " + quoted(uri) + " must start with \"/\"", directive.line);
    for (size_t i = 0; i + 1 < directive.args.size(); ++i)
    {
        size_t code = 0;
        if (!StringUtils::parseNumber(directive.args[i], code) || code < 300 || code > 599)
            throw errorAt("value " + quoted(directive.args[i]) + " must be between 300 and 599", directive.line);
        location.setErrorPage(static_cast<int>(code), uri);
    }
}

// client_max_body_size 10m;
void ConfigParser::parseBodySize(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 1, 1);
    size_t size = 0;
    if (!StringUtils::parseSize(directive.args[0], size))
        throw errorAt("\"client_max_body_size\" directive invalid value", directive.line);
    location.setClientMaxBodySize(size);
}

// allow_methods GET POST DELETE;
void ConfigParser::parseAllowMethods(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 1, ANY_COUNT);
    for (size_t i = 0; i < directive.args.size(); ++i)
    {
        if (!isSupportedMethod(directive.args[i]))
            throw errorAt("invalid method " + quoted(directive.args[i]) + " in \"allow_methods\" directive", directive.line);
    }
    location.setAllowedMethods(directive.args);
}

// return 301 /new-page;
void ConfigParser::parseReturn(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 2, 2);
    size_t code = 0;
    if (!StringUtils::parseNumber(directive.args[0], code) || !isRedirectCode(code))
        throw errorAt("invalid return code " + quoted(directive.args[0]), directive.line);
    location.setReturn(static_cast<int>(code), directive.args[1]);
}

// cgi .py /usr/bin/python3;
void ConfigParser::parseCgi(const Directive& directive, LocationConfig& location) const
{
    expectArgs(directive, 2, 2);
    const std::string& extension = directive.args[0];
    const std::string& interpreter = directive.args[1];
    if (extension.size() < 2 || extension[0] != '.')
        throw errorAt("invalid extension " + quoted(extension) + " in \"cgi\" directive", directive.line);
    if (interpreter[0] != '/')
        throw errorAt("interpreter " + quoted(interpreter) + " must be an absolute path", directive.line);
    location.setCgiInterpreter(extension, interpreter);
}

// --- Helpers ----------------------------------------------------------------

void ConfigParser::checkDuplicate(const Directive& directive, std::set<std::string>& seen) const
{
    if (!isRepeatable(directive.name) && !seen.insert(directive.name).second)
        throw errorAt(quoted(directive.name) + " directive is duplicate", directive.line);
}

void ConfigParser::expectArgs(const Directive& directive, size_t min, size_t max) const
{
    const size_t count = directive.args.size();
    if (count < min || count > max)
        throw errorAt("invalid number of arguments in " + quoted(directive.name) + " directive", directive.line);
}

ConfigParser::Error ConfigParser::notAllowedHere(const Directive& directive) const
{
    return errorAt(quoted(directive.name) + " directive is not allowed here", directive.line);
}

ConfigParser::Error ConfigParser::errorAt(const std::string& message, int line) const
{
    return Error(message + " in " + _path + ":" + StringUtils::toString(line));
}
