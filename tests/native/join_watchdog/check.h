#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>

inline void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define REQUIRE(expression) Require(static_cast<bool>(expression), #expression, __LINE__)

struct Case {
    const char* name;
    void (*run)();
};

template <std::size_t Count> int RunCases(const Case (&cases)[Count], int argc, char** argv) {
    int ran = 0;
    for (const Case& testCase : cases) {
        if (argc > 1 && std::strcmp(argv[1], testCase.name) != 0) {
            continue;
        }
        testCase.run();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "No such case\n");
        return 1;
    }
    return 0;
}
