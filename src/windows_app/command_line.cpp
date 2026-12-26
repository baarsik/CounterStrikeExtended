#include "command_line.h"

#include "../game_app/steam_status.h"
#include "windows_text.h"

#include <windows.h>

#include <shellapi.h>

namespace cse::game_app {
namespace {

bool IsSpace(wchar_t character) {
    return character == L' ' || character == L'\t';
}

const wchar_t* SkipSpaces(const wchar_t* text) {
    while (IsSpace(*text)) {
        ++text;
    }
    return text;
}

// Quotation marks group characters. Windows gives backslashes no meaning in the program
// name, and the app's own options have none.
const wchar_t* SkipArgument(const wchar_t* text) {
    bool quoted = false;
    while (*text != L'\0' && (quoted || !IsSpace(*text))) {
        if (*text == L'"') {
            quoted = !quoted;
        }
        ++text;
    }
    return SkipSpaces(text);
}

} // namespace

CommandLine ReadCommandLine(const wchar_t* text) {
    CommandLine line;
    line.tail = SkipArgument(text);
    int count = 0;
    wchar_t** const values = CommandLineToArgvW(text, &count);
    for (int index = 1; values && index < count; ++index) {
        line.arguments.push_back(Utf8(values[index]));
    }
    LocalFree(values);
    if (!line.arguments.empty()
        && (line.arguments.front() == SteamStatusOption || line.arguments.front() == ImportAgainOption)) {
        line.option = line.arguments.front();
        line.arguments.erase(line.arguments.begin());
        line.tail = SkipArgument(line.tail);
    }
    return line;
}

} // namespace cse::game_app
