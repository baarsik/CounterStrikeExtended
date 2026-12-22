// Complete src/engine/info.cpp with strings that end inside a key.
#include "check.h"

#include "common.h"
#include "conprint.h"
#include "info.h"
#include "unicode_strtools.h"

#include <cstring>
#include <memory>
#include <string>

const char com_empty_string[] = "";

void Con_Printf(const char*, ...) {
}

void Q_memset(void* destination, int fill, int count) {
    std::memset(destination, fill, static_cast<std::size_t>(count));
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, static_cast<std::size_t>(count));
}

int Q_strcasecmp(const char* first, const char* second) {
    return _stricmp(first, second);
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, static_cast<std::size_t>(count));
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

qboolean Q_UnicodeValidate(const char*) {
    return true;
}

namespace {

constexpr int InfoBytes = 256;

// The text fills its allocation, so that a sanitizer reports any read past the terminator.
class Text {
public:
    explicit Text(const std::string& text) : m_text(new char[text.size() + 1]) {
        std::memcpy(m_text.get(), text.c_str(), text.size() + 1);
    }

    char* get() {
        return m_text.get();
    }

private:
    std::unique_ptr<char[]> m_text;
};

void TestEndInsideKey() {
    for (int length = 1; length <= MAX_INFO_KEY + 4; ++length) {
        const std::string key(static_cast<std::size_t>(length), 'k');
        for (const std::string& prefix : {std::string("\\"), std::string("\\name\\player\\")}) {
            Text text(prefix + key);
            CHECK(!*Info_ValueForKey(text.get(), "absent"));
            CHECK(prefix.size() == 1 || !std::strcmp(Info_ValueForKey(text.get(), "name"), "player"));
            Info_RemoveKey(text.get(), "absent");
            CHECK(prefix + key == text.get());
            Info_RemovePrefixedKeys(text.get(), '*');
            CHECK(prefix + key == text.get());
        }
    }
}

void TestOrdinaryStrings() {
    char info[InfoBytes] = "";
    Info_SetValueForKey(info, "name", "player", sizeof(info));
    Info_SetValueForKey(info, "team", "BLUE", sizeof(info));
    Info_SetValueForStarKey(info, "*sid", "42", sizeof(info));
    CHECK(!std::strcmp(info, "\\name\\player\\team\\blue\\*sid\\42"));
    Info_SetValueForKey(info, "name", "other", sizeof(info));
    CHECK(!std::strcmp(info, "\\team\\blue\\*sid\\42\\name\\other"));
    Info_RemovePrefixedKeys(info, '*');
    CHECK(!std::strcmp(info, "\\team\\blue\\name\\other"));
    Info_RemoveKey(info, "team");
    CHECK(!std::strcmp(info, "\\name\\other"));

    const std::string longest(MAX_INFO_KEY - 1, 'k');
    Text text("\\" + longest + "\\v");
    CHECK(!std::strcmp(Info_ValueForKey(text.get(), longest.c_str()), "v"));
}

void TestFullString() {
    // Other keys make room for an important one, largest first.
    char info[InfoBytes] = "\\*sid\\42\\a\\1\\bbbb\\22222222222222222222";
    constexpr int SmallInfo = 48;
    Info_SetValueForKey(info, "name", "player name", SmallInfo);
    CHECK(!std::strcmp(info, "\\*sid\\42\\a\\1\\name\\player name"));

    // Important keys stay when only they are left.
    const std::string important = "\\*sid\\42\\model\\gordon\\rate\\20000";
    std::strcpy(info, important.c_str());
    Info_SetValueForKey(info, "name", "player name", SmallInfo);
    CHECK(info == important);
}

} // namespace

int main() {
    TestOrdinaryStrings();
    TestFullString();
    TestEndInsideKey();
    std::printf("info strings passed\n");
    return 0;
}
