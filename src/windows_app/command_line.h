#pragma once

#include <string>
#include <vector>

namespace cse::game_app {

// As the first argument, opens the window that imports the game data again.
constexpr char ImportAgainOption[] = "--cse-import-again";

struct CommandLine {
    // SteamStatusOption, ImportAgainOption or empty.
    std::string option;
    // The player's arguments.
    std::vector<std::string> arguments;
    // The same arguments as they were typed, for the game to read by its own rules.
    const wchar_t* tail = L"";
};

// The text has to outlive the result.
CommandLine ReadCommandLine(const wchar_t* text);

} // namespace cse::game_app
