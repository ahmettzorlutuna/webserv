#ifndef LOCATIONCONFIG_HPP
#define LOCATIONCONFIG_HPP

#include <cstddef>
#include <map>
#include <string>
#include <vector>

// Settings of one `location` block, after it inherited the values of its server.
// ConfigParser fills it with the setters; the rest of the server only reads it.
class LocationConfig
{
public:
    LocationConfig();
    LocationConfig(const LocationConfig& other);
    LocationConfig& operator=(const LocationConfig& other);
    ~LocationConfig();

    // --- Filled by ConfigParser ---
    void setPath(const std::string& path);
    void setRoot(const std::string& root);
    void setAlias(const std::string& alias);
    void setIndexFiles(const std::vector<std::string>& indexFiles);
    void setAutoindex(bool enabled);
    void setAllowedMethods(const std::vector<std::string>& methods);
    void setReturn(int code, const std::string& target);
    void setUploadStore(const std::string& directory);
    void setCgiInterpreter(const std::string& extension, const std::string& interpreter);
    void setClientMaxBodySize(size_t maxBytes);
    void setErrorPage(int status, const std::string& uri);

    // --- Read by the rest of the server ---
    const std::string&              getPath() const;
    const std::string&              getRoot() const;
    const std::string&              getAlias() const;
    const std::vector<std::string>& getIndexFiles() const;
    bool                            isAutoindexOn() const;
    const std::vector<std::string>& getAllowedMethods() const;      // GET and HEAD when not set
    bool                            isMethodAllowed(const std::string& method) const;
    int                             getReturnCode() const;          // 0 = no `return`
    const std::string&              getReturnTarget() const;
    const std::string&              getUploadStore() const;         // "" = uploads are off
    std::string                     getCgiInterpreter(const std::string& extension) const; // "" = not CGI
    size_t                          getClientMaxBodySize() const;   // 0 = unlimited
    std::string                     getErrorPage(int status) const; // "" = use the default page

    // URI path -> file system path, with `root` (like nginx) or `alias`
    // (like the subject's /kapouet example).
    std::string mapToFilesystem(const std::string& uriPath) const;

private:
    std::string                        _path;
    std::string                        _root;
    std::string                        _alias;
    std::vector<std::string>           _indexFiles;
    bool                               _autoindex;
    std::vector<std::string>           _allowedMethods;
    int                                _returnCode;
    std::string                        _returnTarget;
    std::string                        _uploadStore;
    std::map<std::string, std::string> _cgiInterpreters;   // ".py" -> "/usr/bin/python3"
    size_t                             _clientMaxBodySize;
    std::map<int, std::string>         _errorPages;        // 404 -> "/errors/404.html"
};

#endif
