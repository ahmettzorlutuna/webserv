#ifndef CHECK_HPP
#define CHECK_HPP

#include <iostream>

// Tiny assertion helper for the unit test programs in tests/unit.
static int g_failures = 0;

#define CHECK(cond) \
    do { if (!(cond)) { std::cerr << __FILE__ << ":" << __LINE__ << ": FAIL: " #cond << std::endl; ++g_failures; } } while (0)

#endif
