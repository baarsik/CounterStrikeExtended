#pragma once

#include "game_data_receipt.h"
#include "steam_status.h"

#include <functional>
#include <string>
#include <vector>

namespace cse::macos_app {

// What keeps the game from starting, in the order it is checked.
enum class Problem {
    None,
    AppDamaged,
    NoSteam,
    SteamNotRunning,
    SteamNotReady,
    NotOwned,
    GameDataMissing,
    GameDataDamaged,
};

struct LaunchProbes {
    std::function<bool()> appIntact;
    std::function<SteamStatus()> steam;
    std::function<bool()> steamInstalled;
    std::function<GameDataState()> gameData;
};

// Runs the checks in order and stops at the first problem. gameDataPreset
// skips only the game data check, for callers that supply their own directory.
Problem CheckLaunch(const LaunchProbes& probes, bool gameDataPreset);

// The value of the first -game, in lowercase, or an empty string without one.
std::string SelectedGame(const std::vector<std::string>& arguments);

// The Steam applications a player must own to start a game. Counter-Strike is
// the default game.
std::vector<std::uint32_t> RequiredApps(const std::string& game);

} // namespace cse::macos_app
