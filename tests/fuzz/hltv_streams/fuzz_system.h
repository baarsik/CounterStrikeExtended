#pragma once

#include "harness.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

// The memory system of the test suite, without its log and with fatal errors that count as failures.
class FuzzSystem : public TestSystem {
public:
    void Printf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        FormatOnly(format, arguments);
        va_end(arguments);
    }
    void DPrintf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        FormatOnly(format, arguments);
        va_end(arguments);
    }
    // Ends the whole proxy, which no stream may do.
    void Errorf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        std::vfprintf(stderr, format, arguments);
        va_end(arguments);
        std::abort();
    }
    char* CheckParam(char* name) override {
        static char cacheSize[] = "4";
        return std::strcmp(name, "-cachesize") == 0 ? cacheSize : nullptr;
    }

private:
    // Reads every argument; the text itself is not needed.
    static void FormatOnly(const char* format, va_list arguments) {
        char text[4096];
        std::vsnprintf(text, sizeof(text), format, arguments);
    }
};
