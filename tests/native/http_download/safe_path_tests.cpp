// Compiles the production IsSafeFileToDownload body, extracted from src/engine/sv_main.cpp at configure time,
// against minimal string helpers with the engine's semantics.
#include "test_check.h"

#include <cctype>
#include <cstring>
#include <string>

namespace {

using qboolean = int;
constexpr qboolean FALSE = 0;
constexpr qboolean TRUE = 1;

// The engine's ARRAYSIZE yields size_t; the extracted loop compares it with an int index.
#define ARRAYSIZE(p) static_cast<int>(sizeof(p) / sizeof((p)[0]))

// Mirrors the engine's Q_strncpy: copies at most count characters and leaves a full copy unterminated.
void Q_strncpy(char* destination, const char* source, int count) {
    int remaining = count;
    while (*source != '\0' && remaining > 0) {
        *destination++ = *source++;
        --remaining;
    }
    if (remaining > 0) {
        *destination = '\0';
    }
}

char* Q_strlwr(char* text) {
    for (char* character = text; *character != '\0'; ++character) {
        *character = static_cast<char>(std::tolower(static_cast<unsigned char>(*character)));
    }
    return text;
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

const char* Q_stristr(const char* text, const char* substring) {
    const std::size_t length = std::strlen(substring);
    for (const char* start = text; *start != '\0'; ++start) {
        std::size_t matched = 0;
        while (matched < length && start[matched] != '\0' &&
               std::tolower(static_cast<unsigned char>(start[matched])) ==
                   std::tolower(static_cast<unsigned char>(substring[matched]))) {
            ++matched;
        }
        if (matched == length) {
            return start;
        }
    }
    return nullptr;
}

#include "is_safe_file_to_download.inc"

#undef ARRAYSIZE

bool Safe(const std::string& name) {
    return IsSafeFileToDownload(name.c_str()) != FALSE;
}

void TestOrdinaryNames() {
    CHECK(Safe("maps/de_dust2.bsp"));
    CHECK(Safe("maps/de_dust2.txt"));
    CHECK(Safe("motd.txt"));
    CHECK(Safe("sound/misc/a b.wav"));
    CHECK(Safe("sound\\misc\\my-sound_2.wav"));
    CHECK(Safe("models/player/vip/vip.mdl"));
    CHECK(Safe("gfx/env/de_skyup.tga"));
    CHECK(Safe("sprites/my sprite.spr"));
    CHECK(Safe("overviews/de_dust2.bmp"));
    CHECK(Safe("!MD5ffffffffffffffffffffffffffffffff"));
    CHECK(Safe("sound/\xD0\xBC\xD1\x83\xD0\xB7\xD1\x8B\xD0\xBA\xD0\xB0.wav"));
}

void TestCommandCharacters() {
    CHECK(!Safe("maps/a;bind w kill.txt"));
    CHECK(!Safe("maps/a\";exec x.txt"));
    CHECK(!Safe("maps/a\"b.txt"));
    CHECK(!Safe("maps/a\nexec x.txt"));
    CHECK(!Safe("maps/a\rexec x.txt"));
    CHECK(!Safe("maps/a\tb.txt"));
    CHECK(!Safe(std::string("maps/a") + '\x1b' + "b.txt"));
    CHECK(!Safe("maps/a\x7f" "b.txt"));
    CHECK(!Safe(";"));
    CHECK(!Safe("\""));
}

void TestExistingRules() {
    CHECK(!Safe("../config.txt"));
    CHECK(!Safe("/etc/motd.txt"));
    CHECK(!Safe("\\maps\\x.bsp"));
    CHECK(!Safe("c:x.bsp"));
    CHECK(!Safe("maps/x~1.bsp"));
    CHECK(!Safe("maps/x.bsp.cfg"));
    CHECK(!Safe("autoexec.cfg"));
    CHECK(!Safe("client.DLL"));
    CHECK(!Safe("halflife.wad"));
    CHECK(IsSafeFileToDownload(nullptr) == FALSE);
}

void TestLength() {
    // The engine copies the name into a 260 byte buffer; the longest accepted name leaves room for its terminator.
    constexpr std::size_t LOWERCASE_BUFFER_BYTES = 260;
    const std::string extension = ".wav";
    const std::string longest = std::string(LOWERCASE_BUFFER_BYTES - 1 - extension.size(), 'a') + extension;
    CHECK(Safe(longest));
    CHECK(!Safe("a" + longest));
    CHECK(!Safe(std::string(LOWERCASE_BUFFER_BYTES * 2, 'a') + ";" + extension));
}

} // namespace

int main() {
    TestOrdinaryNames();
    TestCommandCharacters();
    TestExistingRules();
    TestLength();
    return FinishTests("safe_path");
}
