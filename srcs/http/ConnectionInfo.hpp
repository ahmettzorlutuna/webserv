#ifndef CONNECTIONINFO_HPP
#define CONNECTIONINFO_HPP

#include <string>

// Facts about the TCP connection a request came from. The core (Client)
// fills it; the HTTP layer reads it for CGI variables and access logs.
struct ConnectionInfo
{
    std::string remoteAddress;   // client IP, e.g. "127.0.0.1"
    int         serverPort;      // local port the client connected to

    ConnectionInfo();
};

#endif
