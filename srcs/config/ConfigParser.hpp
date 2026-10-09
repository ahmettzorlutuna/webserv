#ifndef CONFIGPARSER_HPP
#define CONFIGPARSER_HPP

#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "config/ServerConfig.hpp"

// Reads an nginx-like configuration file and turns it into ServerConfig objects.
//
// It works in two steps:
//   1. syntax:    text -> tokens -> server/location blocks of raw directives
//   2. semantics: every directive is checked and copied into the config objects;
//                 locations inherit the values of their server block.
class ConfigParser
{
public:
    // Every configuration error; the message ends with " in <file>:<line>".
    class Error : public std::runtime_error
    {
    public:
        explicit Error(const std::string& message);
    };

    explicit ConfigParser(const std::string& path);
    ~ConfigParser();

    std::vector<ServerConfig> parse();

private:
    struct Token
    {
        std::string text;
        int         line;
    };

    struct Directive
    {
        std::string              name;
        std::vector<std::string> args;
        int                      line;
    };

    struct LocationBlock
    {
        std::string            path;
        int                    line;
        std::vector<Directive> directives;
    };

    struct ServerBlock
    {
        int                        line;
        std::vector<Directive>     directives;
        std::vector<LocationBlock> locations;
    };

    typedef std::map<int, std::set<std::string> > HostsByPort;

    ConfigParser(const ConfigParser& other);              // not copyable
    ConfigParser& operator=(const ConfigParser& other);

    // --- Syntax step ---
    std::string   readFile() const;
    void          tokenize(const std::string& content);
    const Token&  nextToken(const char* expected);
    void          expectOpeningBrace(const Token& keyword);
    ServerBlock   parseServerBlock();
    LocationBlock parseLocationBlock(const Token& keyword);
    Directive     parseDirective(const Token& name);

    // --- Semantic step ---
    ServerConfig   buildServer(const ServerBlock& block) const;
    void           addLocations(const ServerBlock& block, const LocationConfig& defaults,
                                ServerConfig& server) const;
    LocationConfig buildLocation(const LocationBlock& block, const std::string& path,
                                 const LocationConfig& defaults) const;
    void           applyServerDirective(const Directive& directive, ServerConfig& server,
                                        LocationConfig& defaults) const;
    void           applyLocationDirective(const Directive& directive, LocationConfig& location) const;
    void           applyCommonDirective(const Directive& directive, LocationConfig& location) const;
    void           validateListens(const std::vector<ServerConfig>& servers,
                                   const std::vector<ServerBlock>& blocks) const;
    void           checkNameConflict(const ServerConfig& server, const ListenAddress& listen,
                                     std::set<std::string>& usedNames, int line) const;
    void           checkWildcardConflict(const ListenAddress& listen, HostsByPort& hostsByPort,
                                         int line) const;

    // --- One function per directive that needs more than a plain copy ---
    void          addListen(const Directive& directive, ServerConfig& server) const;
    ListenAddress parseListen(const Directive& directive) const;
    void          parseAutoindex(const Directive& directive, LocationConfig& location) const;
    void          parseErrorPage(const Directive& directive, LocationConfig& location) const;
    void          parseBodySize(const Directive& directive, LocationConfig& location) const;
    void          parseAllowMethods(const Directive& directive, LocationConfig& location) const;
    void          parseReturn(const Directive& directive, LocationConfig& location) const;
    void          parseCgi(const Directive& directive, LocationConfig& location) const;

    // --- Helpers ---
    void  checkDuplicate(const Directive& directive, std::set<std::string>& seen) const;
    void  expectArgs(const Directive& directive, size_t min, size_t max) const;
    Error notAllowedHere(const Directive& directive) const;
    Error errorAt(const std::string& message, int line) const;

    std::string        _path;
    std::vector<Token> _tokens;
    size_t             _pos;      // next token to read
};

#endif
