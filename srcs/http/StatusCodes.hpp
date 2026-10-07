#ifndef STATUSCODES_HPP
#define STATUSCODES_HPP

#include <string>

// Reason phrases of the HTTP status codes webserv sends (RFC 9110).
namespace StatusCodes
{
    // reasonPhrase(404) -> "Not Found"; codes that are not listed give "Unknown".
    std::string reasonPhrase(int code);
}

#endif
