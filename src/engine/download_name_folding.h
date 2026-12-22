#pragma once

#include <cstddef>
#include <cstring>

// Case-insensitive APFS and HFS+ volumes treat some non-ASCII characters in a file name as ASCII letters: a name with
// KELVIN SIGN opens the same file as the name with "k". HFS+ also ignores invisible formatting characters. A filter
// that looks for ASCII text must search the folded name, or such a spelling passes it.
namespace download_names {

struct Folding {
    const char* utf8;
    const char* ascii;
};

// Every code point an APFS volume was found to resolve to ASCII, then the ones HFS+ ignores (Apple TN1150). No
// replacement is longer than the text it replaces.
constexpr Folding Foldings[] = {
    { "\xC3\x9F", "ss" },      // U+00DF
    { "\xE1\xBA\x9E", "ss" },  // U+1E9E
    { "\xC5\xBF", "s" },       // U+017F
    { "\xCD\xBE", ";" },       // U+037E
    { "\xE1\xBF\xAF", "`" },   // U+1FEF
    { "\xE2\x84\xAA", "k" },   // U+212A
    { "\xEF\xAC\x80", "ff" },  // U+FB00
    { "\xEF\xAC\x81", "fi" },  // U+FB01
    { "\xEF\xAC\x82", "fl" },  // U+FB02
    { "\xEF\xAC\x83", "ffi" }, // U+FB03
    { "\xEF\xAC\x84", "ffl" }, // U+FB04
    { "\xEF\xAC\x85", "st" },  // U+FB05
    { "\xEF\xAC\x86", "st" },  // U+FB06
    { "\xE2\x80\x8C", "" },    // U+200C
    { "\xE2\x80\x8D", "" },    // U+200D
    { "\xE2\x80\x8E", "" },    // U+200E
    { "\xE2\x80\x8F", "" },    // U+200F
    { "\xE2\x80\xAA", "" },    // U+202A
    { "\xE2\x80\xAB", "" },    // U+202B
    { "\xE2\x80\xAC", "" },    // U+202C
    { "\xE2\x80\xAD", "" },    // U+202D
    { "\xE2\x80\xAE", "" },    // U+202E
    { "\xE2\x81\xAA", "" },    // U+206A
    { "\xE2\x81\xAB", "" },    // U+206B
    { "\xE2\x81\xAC", "" },    // U+206C
    { "\xE2\x81\xAD", "" },    // U+206D
    { "\xE2\x81\xAE", "" },    // U+206E
    { "\xE2\x81\xAF", "" },    // U+206F
    { "\xEF\xBB\xBF", "" },    // U+FEFF
};

// Replaces those characters in place. ASCII text is left unchanged.
inline void FoldName(char* name) {
    const char* input = name;
    char* output = name;
    while (*input) {
        const Folding* match = nullptr;
        for (const Folding& folding : Foldings) {
            if (std::strncmp(input, folding.utf8, std::strlen(folding.utf8)) == 0) {
                match = &folding;
                break;
            }
        }
        if (!match) {
            *output++ = *input++;
            continue;
        }

        input += std::strlen(match->utf8);
        const std::size_t length = std::strlen(match->ascii);
        std::memcpy(output, match->ascii, length);
        output += length;
    }
    *output = '\0';
}

// The engine parses this file at every start, and no stock game has it. A server must not be able to install one. Map
// sequence files (sequences/<map>.seq) stay allowed.
inline bool IsStartupSequenceFile(const char* fileName) {
    constexpr char startupFile[] = "sequences/global.seq";
    constexpr std::size_t maxNameBytes = 260;
    char folded[maxNameBytes];
    std::size_t length = 0;
    while (fileName[length] && length < sizeof(folded) - 1) {
        folded[length] = fileName[length];
        ++length;
    }
    folded[length] = '\0';
    FoldName(folded);

    // Repeated separators and "./" do not change which file is opened.
    char path[maxNameBytes];
    length = 0;
    bool segmentStart = true;
    for (const char* name = folded; *name; ++name) {
        const bool slash = *name == '/' || *name == '\\';
        if (segmentStart && (slash || (*name == '.' && (name[1] == '/' || name[1] == '\\')))) {
            continue;
        }

        const bool upperCase = *name >= 'A' && *name <= 'Z';
        path[length++] = slash ? '/' : upperCase ? static_cast<char>(*name - 'A' + 'a') : *name;
        segmentStart = slash;
    }
    path[length] = '\0';
    return std::strcmp(path, startupFile) == 0;
}

} // namespace download_names
