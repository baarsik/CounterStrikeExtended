#pragma once

#include <filesystem>
#include <string>

namespace cse::macos_app {

enum class CopyState {
    SteamMissing,
    NotInstalled,
    Downloading,
    Installed,
};

struct SteamCopy {
    CopyState state = CopyState::SteamMissing;
    std::filesystem::path root;
    std::string buildId;
};

// Finds the player's Counter-Strike in every library of a Steam directory.
// Steam's files are untrusted input and are only read.
SteamCopy FindSteamCopy(const std::filesystem::path& steamRoot);

// Reports whether a folder holds the files the game cannot start without.
bool IsGameFolder(const std::filesystem::path& root);

} // namespace cse::macos_app
