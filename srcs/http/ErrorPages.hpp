#ifndef ERRORPAGES_HPP
#define ERRORPAGES_HPP

#include "http/HttpResponse.hpp"

class LocationConfig;

// The one place that builds the answer to an error (404, 403, 413, ...).
namespace ErrorPages
{
    // The error page the location's `error_page` names for `status`, read from a file; or,
    // when there is none or the file cannot be read, the built-in nginx-style page. The
    // status of the response is always `status`. `location` may be NULL when the error
    // happens before a location was found (for example a 400 from the parser). A 405 also
    // gets an Allow header with the methods of the location (HEAD comes with GET).
    HttpResponse build(int status, const LocationConfig* location);
}

#endif
