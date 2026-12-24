#pragma once

// Optional replacement for the player's preferences folder.
//
// Some client state lives where SDL_GetPrefPath("CounterStrikeExtended", ...) says, not in the user data directory,
// and on macOS the settings that Windows keeps in the registry live in the player's preferences. CSE_PREFERENCES_DIR
// moves both, so that a test session neither reads nor writes the player's. It is not derived from CSE_USER_DATA_DIR:
// the macOS launcher always sets that one, and existing players' settings would move with it.

#include "user_data_directory.h"

#include <cstdlib>
#include <string>

namespace cse {
namespace preference_directory {

constexpr char EnvironmentVariable[] = "CSE_PREFERENCES_DIR";

// The replacement folder, or nullptr. Relative paths are ignored because the launcher changes the working directory.
inline const char* Replacement() {
    const char* directory = std::getenv(EnvironmentVariable);
    return user_data::IsAbsolute(directory) ? directory : nullptr;
}

// Reports whether there is a replacement, and if so creates it when missing, as SDL_GetPrefPath does. directory then
// receives it, or becomes empty when it cannot be created; the caller must not use the player's folder instead.
inline bool UseReplacement(std::string& directory) {
    const char* replacement = Replacement();
    if (!replacement) {
        return false;
    }
    directory = user_data::EnsureDirectory(replacement) ? replacement : "";
    return true;
}

} // namespace preference_directory
} // namespace cse
