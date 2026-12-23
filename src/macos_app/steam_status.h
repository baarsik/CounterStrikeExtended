#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cse::macos_app {

// The values are also the exit codes of CSEGameEntry --cse-steam-status.
enum class SteamStatus {
    Ready = 0,
    NotRunning = 10,
    NotReady = 11,
    NotOwned = 12,
    Unavailable = 13,
};

constexpr char SteamStatusOption[] = "--cse-steam-status";

// Connects to Steam as Counter-Strike and checks that the signed-in player may
// use every listed application. Disconnects before returning. NotReady covers
// every failed connection, because Steam does not report the reason.
SteamStatus QuerySteam(const std::filesystem::path& library, const std::vector<std::uint32_t>& apps);

// Runs the entry program with SteamStatusOption and the player's arguments. The
// Steam library can hang or crash while Steam starts, and must not take the
// caller with it. Both count as NotReady.
SteamStatus QuerySteamSeparately(const std::filesystem::path& entry, const std::vector<std::string>& arguments);

// Ends this process if the Steam check takes too long, even when its parent is gone.
void LimitSteamCheck();

} // namespace cse::macos_app
