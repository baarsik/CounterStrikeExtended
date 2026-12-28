// Compiles the production IsSafeFileToDownload body, extracted from src/engine/sv_main.cpp at configure time,
// against minimal string helpers with the engine's semantics.
#include "engine/download_name_folding.h"
#include "engine/http_download_partial.h"
#include "test_check.h"

#include <cctype>
#include <cstdio>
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
    CHECK(!Safe("addons/x.dll"));
    CHECK(!Safe("addons/x.asi"));
    CHECK(!Safe("addons/x.msi"));
    CHECK(!Safe("addons/x.MSI "));
    CHECK(!Safe("halflife.wad"));
    CHECK(IsSafeFileToDownload(nullptr) == FALSE);
}

// Scripts that a shell or script host runs when the player opens them.
void TestScripts() {
    for (const char* extension : { ".ps1", ".psm1", ".cmd", ".js", ".jse", ".vbs", ".vbe", ".wsf", ".wsh", ".hta",
             ".sh", ".bash", ".zsh", ".command", ".tool", ".terminal", ".scpt", ".applescript", ".py", ".pyw" }) {
        const std::string name = std::string("maps/readme") + extension;
        if (Safe(name)) {
            std::fprintf(stderr, "accepted script %s\n", name.c_str());
        }
        CHECK(!Safe(name));
    }
    CHECK(!Safe("maps/README.PS1"));
    CHECK(!Safe(".sh"));

    // Windows drops trailing spaces, so this name creates x.ps1.
    CHECK(!Safe("maps/x.ps1 "));
    CHECK(!Safe("maps/x.ps1   "));

    // APFS and HFS+ open these as x.sh.
    CHECK(!Safe("maps/x.\xC5\xBFh"));
    CHECK(!Safe("maps/x.s\xE2\x80\x8Ch"));

    // Only the whole extension counts.
    CHECK(Safe("maps/x.json"));
    CHECK(Safe("maps/x.shader"));
    CHECK(Safe("maps/sh.bsp"));
    CHECK(Safe("maps/sh"));
}

// Spellings that a case-insensitive APFS or HFS+ volume opens as a refused ASCII name.
void TestFoldedNames() {
    CHECK(!Safe("pa\xE2\x84\xAA" "0.pa\xE2\x84\xAA"));
    CHECK(!Safe("PA\xE2\x84\xAA" "0.PAK"));
    CHECK(!Safe("addons/x.\xC5\xBFo"));
    CHECK(!Safe("addons/x.\xC5\xBFys"));
    CHECK(!Safe("addons/x.a\xC5\xBFi"));
    CHECK(!Safe("addons/x.vb\xC5\xBF"));
    CHECK(!Safe("addons/x.l\xEF\xAC\x85"));
    CHECK(!Safe("addons/x.l\xEF\xAC\x86"));
    CHECK(!Safe("addons/x.\xEF\xAC\x82t"));
    CHECK(!Safe("hal\xEF\xAC\x82ife.wad"));
    CHECK(!Safe("half\xE2\x80\x8Dlife.wad"));
    CHECK(!Safe("autoexec.c\xE2\x80\x8C" "fg"));
    CHECK(!Safe("autoexec.\xEF\xBB\xBF" "cfg"));
    CHECK(!Safe("autoexec.cf\xE2\x81\xAFg"));

    // The same characters in names that stay clear of the refused text, and characters that do not fold.
    CHECK(Safe("maps/stra\xC3\x9F" "e.bsp"));
    CHECK(Safe("sound/\xEF\xAC\x81sh.wav"));
    CHECK(Safe("sound/\xE2\x84\xAA.wav"));
    CHECK(Safe("sound/\xD9\x85\xDB\x8C\xE2\x80\x8C\xD8\xB1.wav"));
    CHECK(Safe("pa\xEF\xBD\x8B" "0.wad"));
    CHECK(Safe("maps/x\xE2.bsp"));
    CHECK(Safe("maps/x.bsp\xE2\x80"));

    for (const download_names::Folding& folding : download_names::Foldings) {
        CHECK(std::strlen(folding.ascii) <= std::strlen(folding.utf8));
    }
    std::string ascii;
    for (int character = 1; character < 0x80; ++character) {
        ascii.push_back(static_cast<char>(character));
    }
    std::string folded = ascii;
    download_names::FoldName(folded.data());
    CHECK(folded == ascii);
}

// A server must not name the files of an interrupted download, whatever file they belong to.
void TestPartialFiles() {
    for (const std::string name : { "maps/de_dust2.bsp", "maps/readme", "!MD5ffffffffffffffffffffffffffffffff" }) {
        CHECK(Safe(name));
        for (const std::string_view suffix :
             { http_download::kPartialDataSuffix, http_download::kPartialInfoSuffix,
               http_download::kReplacementSuffix }) {
            CHECK(!Safe(name + std::string(suffix)));
        }
    }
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
    TestScripts();
    TestFoldedNames();
    TestPartialFiles();
    TestLength();
    return FinishTests("safe_path");
}
