// Unit tests for RequestDispatcher. Run them from the repository root (one command):
//   make && c++ -Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit
//       tests/unit/request_dispatcher_test.cpp $(ls srcs/*/*.cpp)
//       -o obj/request_dispatcher_test && ./obj/request_dispatcher_test
#include <string>
#include <vector>

#include "check.hpp"
#include "config/LocationConfig.hpp"
#include "http/ErrorPages.hpp"
#include "http/RequestDispatcher.hpp"

// makeError() is only a front door to ErrorPages: both must give the same answer.
static void testMakeErrorUsesErrorPages()
{
    const RequestDispatcher dispatcher;
    LocationConfig location;

    location.setAllowedMethods(std::vector<std::string>(1, "GET"));

    const HttpResponse withoutLocation = dispatcher.makeError(404, NULL);
    CHECK(withoutLocation.getStatus() == 404);
    CHECK(withoutLocation.getBody() == ErrorPages::build(404, NULL).getBody());
    CHECK(withoutLocation.serialize().find("Content-Type: text/html\r\n") != std::string::npos);

    const HttpResponse notAllowed = dispatcher.makeError(405, &location);
    CHECK(notAllowed.getStatus() == 405);
    CHECK(notAllowed.serialize().find("\r\nAllow: GET, HEAD\r\n") != std::string::npos);
    CHECK(notAllowed.getBody() == ErrorPages::build(405, &location).getBody());
}

int main()
{
    testMakeErrorUsesErrorPages();
    std::cout << (g_failures == 0 ? "OK" : "FAILED") << std::endl;
    return g_failures != 0;
}
