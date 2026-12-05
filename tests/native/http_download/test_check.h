#pragma once

#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>

namespace test_check {

inline int& Failures() {
    static int failures = 0;
    return failures;
}

inline void Fail(const char* file, int line, const std::string& message) {
    ++Failures();
    std::fprintf(stderr, "%s:%d: %s\n", file, line, message.c_str());
}

template <class Actual, class Expected>
void CheckEqual(const Actual& actual, const Expected& expected, const char* text, const char* file, int line) {
    if (!(actual == expected)) {
        std::ostringstream message;
        message << text << ": got " << actual << ", expected " << expected;
        Fail(file, line, message.str());
    }
}

inline void CheckString(std::string_view actual, std::string_view expected, const char* text, const char* file,
                        int line) {
    if (actual != expected) {
        Fail(file, line, std::string(text) + ": got \"" + std::string(actual) + "\", expected \"" +
                             std::string(expected) + "\"");
    }
}

} // namespace test_check

#define CHECK(condition)                                                                                             \
    do {                                                                                                             \
        if (!(condition)) {                                                                                          \
            test_check::Fail(__FILE__, __LINE__, #condition);                                                        \
        }                                                                                                            \
    } while (0)

#define CHECK_EQ(actual, expected) test_check::CheckEqual((actual), (expected), #actual, __FILE__, __LINE__)
#define CHECK_STR(actual, expected) test_check::CheckString((actual), (expected), #actual, __FILE__, __LINE__)

inline int FinishTests(const char* suite) {
    if (test_check::Failures() != 0) {
        std::fprintf(stderr, "%s: %d check(s) failed\n", suite, test_check::Failures());
        return 1;
    }
    std::printf("%s: all checks passed\n", suite);
    return 0;
}
