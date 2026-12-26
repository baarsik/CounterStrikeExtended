#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace cse::game_app {

struct AppPaths {
    std::filesystem::path root;
    std::filesystem::path entry;
    std::filesystem::path runtime;
    std::filesystem::path steamLibrary;
    // The app's own folder holds the game data, so it is on the drive the player chose for the game.
    std::filesystem::path gameData;
    std::filesystem::path userData;
};

bool ResolveAppPaths(AppPaths& paths, std::string& error);

// The version written by the packaging script, or an empty string.
std::string AppVersion(const std::filesystem::path& root);

// Hashes every file the packaging script listed.
bool IsAppIntact(const std::filesystem::path& root);

bool IsSteamInstalled();

// The folder of the Steam client, or an empty path without one.
std::filesystem::path SteamDirectory();

// The player's languages in the order set in the system, such as "pl-PL".
std::vector<std::string> PreferredLocales();

} // namespace cse::game_app
