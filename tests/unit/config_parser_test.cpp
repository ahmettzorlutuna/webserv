// Unit tests for ConfigParser. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/config_parser_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/config_parser_test && ./obj/config_parser_test
#include <dirent.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "config/ConfigParser.hpp"

// Returns the error message of parsing `path`, or "" when it parses fine.
static std::string parseError(const std::string& path)
{
    try
    {
        ConfigParser parser(path);
        parser.parse();
    }
    catch (const ConfigParser::Error& e)
    {
        return e.what();
    }
    return "";
}

static void writeFile(const std::string& path, const std::string& content)
{
    std::ofstream file(path.c_str(), std::ios::out | std::ios::binary);
    file << content;
}

static const LocationConfig* locationByPath(const ServerConfig& server, const std::string& path)
{
    const std::vector<LocationConfig>& locations = server.getLocations();
    for (size_t i = 0; i < locations.size(); ++i)
    {
        if (locations[i].getPath() == path)
            return &locations[i];
    }
    return NULL;
}

static void testDefaultConfig()
{
    ConfigParser                    parser("config/default.conf");
    const std::vector<ServerConfig> servers = parser.parse();
    CHECK(servers.size() == 3);

    const ServerConfig& site = servers[0];
    CHECK(site.getListens().size() == 1);
    CHECK(site.getListens()[0].host == "0.0.0.0" && site.getListens()[0].port == 8080);
    CHECK(site.getServerNames().size() == 1 && site.getServerNames()[0] == "localhost");
    CHECK(site.getLocations().size() == 6);

    const LocationConfig* root = locationByPath(site, "/");
    CHECK(root != NULL && root->getAllowedMethods().size() == 2);
    CHECK(root->isMethodAllowed("GET") && root->isMethodAllowed("HEAD") && !root->isMethodAllowed("POST"));

    const LocationConfig* uploads = locationByPath(site, "/uploads");
    CHECK(uploads != NULL);
    CHECK(uploads->getRoot() == "./www/main");                      // inherited
    CHECK(uploads->getIndexFiles().size() == 1);                    // inherited
    CHECK(uploads->getErrorPage(404) == "/errors/404.html");        // inherited
    CHECK(uploads->getErrorPage(502) == "/errors/50x.html");
    CHECK(uploads->getClientMaxBodySize() == 10 * 1024 * 1024);     // inherited "10m"
    CHECK(uploads->isMethodAllowed("POST") && uploads->isMethodAllowed("DELETE"));
    CHECK(uploads->getUploadStore() == "./www/main/uploads");
    CHECK(uploads->isAutoindexOn());

    const LocationConfig* docs = locationByPath(site, "/docs");
    CHECK(docs != NULL && docs->isAutoindexOn());
    CHECK(docs->getRoot() == "./www/main");                         // inherited

    const LocationConfig* oldPage = locationByPath(site, "/old-page");
    CHECK(oldPage != NULL && oldPage->getReturnCode() == 301 && oldPage->getReturnTarget() == "/");

    const LocationConfig* kapouet = locationByPath(site, "/kapouet");
    CHECK(kapouet != NULL && kapouet->getAlias() == "./www/subject_root");
    // No allow_methods: the location is read-only, GET and HEAD.
    CHECK(kapouet->getAllowedMethods().size() == 2);
    CHECK(kapouet->isMethodAllowed("GET") && kapouet->isMethodAllowed("HEAD"));
    CHECK(!kapouet->isMethodAllowed("POST") && !kapouet->isMethodAllowed("DELETE"));

    const LocationConfig* cgi = locationByPath(site, "/cgi-bin");
    CHECK(cgi != NULL && cgi->getCgiInterpreter(".py") == "/usr/bin/python3");
    CHECK(cgi->isMethodAllowed("POST") && !cgi->isMethodAllowed("DELETE"));

    const ServerConfig& virtualHost = servers[1];
    CHECK(virtualHost.getServerNames().size() == 1 && virtualHost.getServerNames()[0] == "example.com");
    CHECK(virtualHost.getLocations().size() == 1);                  // implicit "location /"
    CHECK(locationByPath(virtualHost, "/") != NULL);
    CHECK(locationByPath(virtualHost, "/")->getRoot() == "./www/second");

    const ServerConfig& second = servers[2];
    CHECK(second.getListens()[0].host == "127.0.0.1" && second.getListens()[0].port == 8081);
    CHECK(second.getServerNames().empty());
}

// Server directives are inherited even when they are written below a location.
static void testInheritanceOrder()
{
    writeFile("obj/inheritance_test.conf",
              "server {\n"
              "    location /a {\n"
              "        autoindex on;\n"
              "    }\n"
              "    listen *:9090;\n"
              "    root ./late_root/;\n"
              "    server_name Example.COM;\n"
              "    error_page 404 /404.html;\n"
              "    client_max_body_size 0;\n"
              "    location /b/ {\n"
              "        root /b_root;\n"
              "        error_page 404 /b404.html;\n"
              "    }\n"
              "}\n");
    ConfigParser                    parser("obj/inheritance_test.conf");
    const std::vector<ServerConfig> servers = parser.parse();
    CHECK(servers.size() == 1);
    const ServerConfig& server = servers[0];
    CHECK(server.getListens()[0].host == "0.0.0.0" && server.getListens()[0].port == 9090);
    CHECK(server.getServerNames()[0] == "example.com");

    const LocationConfig* a = locationByPath(server, "/a");
    CHECK(a != NULL && a->getRoot() == "./late_root" && a->isAutoindexOn());
    CHECK(a->getErrorPage(404) == "/404.html" && a->getClientMaxBodySize() == 0);

    const LocationConfig* b = locationByPath(server, "/b");             // "/b/" normalized
    CHECK(b != NULL && b->getRoot() == "/b_root" && b->getErrorPage(404) == "/b404.html");

    const LocationConfig* implicitRoot = locationByPath(server, "/");
    CHECK(implicitRoot != NULL && implicitRoot->getRoot() == "./late_root" && !implicitRoot->isAutoindexOn());
}

// allow_methods names every method that is answered: GET alone does not bring HEAD with it.
static void testAllowMethodsIsExact()
{
    writeFile("obj/methods_test.conf",
              "server {\n"
              "    listen 9090;\n"
              "    allow_methods GET;\n"
              "    location /both {\n"
              "        allow_methods HEAD GET;\n"
              "    }\n"
              "    location /post {\n"
              "        allow_methods POST;\n"
              "    }\n"
              "}\n");
    ConfigParser                    parser("obj/methods_test.conf");
    const std::vector<ServerConfig> servers = parser.parse();
    CHECK(servers.size() == 1);

    const LocationConfig* inherited = locationByPath(servers[0], "/");
    CHECK(inherited != NULL && inherited->getAllowedMethods().size() == 1);
    CHECK(inherited->isMethodAllowed("GET") && !inherited->isMethodAllowed("HEAD"));

    const LocationConfig* both = locationByPath(servers[0], "/both");
    CHECK(both != NULL && both->isMethodAllowed("GET") && both->isMethodAllowed("HEAD"));
    CHECK(!both->isMethodAllowed("POST"));

    const LocationConfig* post = locationByPath(servers[0], "/post");
    CHECK(post != NULL && post->isMethodAllowed("POST"));
    CHECK(!post->isMethodAllowed("GET") && !post->isMethodAllowed("HEAD"));
}

// Broken input must end with ConfigParser::Error, never with a crash.
static void testRobustness()
{
    const char* inputs[] = {
        "server {", "}}}}", "{", ";", "server", "server { listen 8080; location",
        "server { listen 8080; } garbage", "server { listen 8080 { } }",
        "server { listen ; }", "server { listen 8080; location { } }",
        "server { listen 8080; error_page 404; }", "server { listen 8080; return 301; }",
        "server { listen 18446744073709551616; }", "server { listen :8080; }"
    };
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i)
    {
        writeFile("obj/robustness_test.conf", inputs[i]);
        CHECK(!parseError("obj/robustness_test.conf").empty());
    }
    writeFile("obj/robustness_test.conf",
              std::string(10000, 'x') + std::string("\n\x01\xff garbage") + std::string(5, '\0'));
    CHECK(!parseError("obj/robustness_test.conf").empty());
    CHECK(parseError("obj/does_not_exist.conf") == "open() \"obj/does_not_exist.conf\" failed");
}

static std::vector<std::string> badConfigFiles()
{
    std::vector<std::string> files;
    DIR*                     dir = opendir("config/bad");
    if (dir == NULL)
        return files;
    for (dirent* entry = readdir(dir); entry != NULL; entry = readdir(dir))
    {
        const std::string name = entry->d_name;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".conf") == 0)
            files.push_back("config/bad/" + name);
    }
    closedir(dir);
    std::sort(files.begin(), files.end());
    return files;
}

// The first line of every config/bad/*.conf is "# Expected: <exact error message>".
static void testBadConfigs()
{
    const std::vector<std::string> files = badConfigFiles();
    CHECK(files.size() >= 20);
    for (size_t i = 0; i < files.size(); ++i)
    {
        std::ifstream file(files[i].c_str());
        std::string   firstLine;
        std::getline(file, firstLine);
        const std::string expected = firstLine.substr(std::string("# Expected: ").size());
        const std::string actual = parseError(files[i]);
        if (actual != expected)
            std::cerr << files[i] << "\n  expected: " << expected << "\n  actual:   " << actual << std::endl;
        CHECK(actual == expected);
    }
}

int main()
{
    testDefaultConfig();
    testInheritanceOrder();
    testAllowMethodsIsExact();
    testRobustness();
    testBadConfigs();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
