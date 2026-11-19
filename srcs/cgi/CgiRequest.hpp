#ifndef CGIREQUEST_HPP
#define CGIREQUEST_HPP

#include <string>
#include <vector>

// How to run one CGI script. The HTTP layer builds it (CgiEnvironment), the core runs it
// (CgiProcess). The body of the request is not in here: the core hands it to the process
// itself, so that a big body is moved and never copied.
struct CgiRequest
{
    std::string              interpreter;   // absolute path, e.g. "/usr/bin/python3"
    std::string              scriptName;    // file name inside workingDir, e.g. "hello.py"
    std::string              workingDir;    // the script's directory; the CGI runs there
    std::vector<std::string> env;           // "NAME=value" entries (RFC 3875)
};

#endif
