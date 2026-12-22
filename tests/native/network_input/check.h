#pragma once

#include <cstdio>
#include <cstdlib>

inline void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "line %d: %s\n", line, expression);
        std::exit(1);
    }
}
#define CHECK(expression) Require(!!(expression), #expression, __LINE__)
