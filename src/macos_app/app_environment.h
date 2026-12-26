#pragma once

#include "../game_app/launch_checks.h"
#include "../game_app/steam_library.h"

#include <filesystem>
#include <string>
#include <vector>

namespace cse::game_app {

// Set by the setup window when it reopens the app, so a still held Option key
// does not open the window again.
constexpr char SkipOptionKeyVariable[] = "CSE_SETUP_DONE";
// Set by the entry program when the player held Option while opening the app.
constexpr char ImportAgainVariable[] = "CSE_SETUP_IMPORT_AGAIN";

struct AppPaths {
    std::filesystem::path bundle;
    std::filesystem::path entry;
    std::filesystem::path setup;
    std::filesystem::path runtime;
    std::filesystem::path steamLibrary;
    std::filesystem::path userData;
    std::filesystem::path gameData;
};

bool ResolveAppPaths(AppPaths& paths, std::string& error);

// Validates the signature that seals every file of the app.
bool IsAppIntact(const std::filesystem::path& bundle);

// Reports whether macOS knows an installed Steam application.
bool IsSteamInstalled();

// Steam's data directory of the current user.
std::filesystem::path SteamDirectory();

// Reports whether the Option key is down. Needs no permission.
bool IsOptionKeyDown();

// The player's languages in the order set in the system, such as "pl-PL".
std::vector<std::string> PreferredLocales();

} // namespace cse::game_app
