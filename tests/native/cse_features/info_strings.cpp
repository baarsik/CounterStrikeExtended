// The parts of common.cpp and unicode_strtools.cpp that the production info strings use.
#include "common.h"
#include "unicode_strtools.h"

#include <cstring>

const char com_empty_string[] = "";

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, count);
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, count);
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, count);
}

int Q_strcasecmp(const char* first, const char* second) {
    return _stricmp(first, second);
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

qboolean Q_UnicodeValidate(const char*) {
    return 1;
}
