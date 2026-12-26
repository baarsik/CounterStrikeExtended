#pragma once

#include "game_data_import.h"
#include "launch_checks.h"
#include "setup_text.h"
#include "steam_library.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <utility>

namespace cse::game_app {

struct SetupSnapshot {
    Problem problem = Problem::None;
    SteamCopy copy;
    std::uint64_t importBytes = 0;
};

// The launch checks, for repeated use while a window is open.
class LaunchState {
public:
    // The Steam directory is asked for each time, because Steam can be installed while the window is open.
    LaunchState(LaunchProbes probes, std::function<std::filesystem::path()> steamDirectory, bool gameDataPreset)
        : probes_(std::move(probes)), steamDirectory_(std::move(steamDirectory)), gameDataPreset_(gameDataPreset) {}

    // A full check also asks Steam again when it already confirmed the license.
    Problem FindProblem(bool full) {
        return CheckLaunch({
            [this] { return Intact(); },
            [this, full] { return Steam(full); },
            probes_.steamInstalled,
            probes_.gameData,
        }, gameDataPreset_);
    }

    // Adds what the window needs to know about the Steam copy.
    SetupSnapshot Snapshot(Problem problem) const {
        SetupSnapshot snapshot;
        snapshot.problem = problem;
        snapshot.copy = FindSteamCopy(steamDirectory_());
        if (snapshot.copy.state == CopyState::Installed) {
            snapshot.importBytes = ImportSize(snapshot.copy.root);
        }
        return snapshot;
    }

private:
    bool Intact() {
        if (!intact_) {
            intact_ = probes_.appIntact();
        }
        return intact_;
    }

    // While connected, Steam treats Counter-Strike as running and may hold back
    // its download, so a confirmed license is not asked for again.
    SteamStatus Steam(bool full) {
        if (full || !licensed_) {
            const SteamStatus status = probes_.steam();
            licensed_ = status == SteamStatus::Ready;
            return status;
        }
        return SteamStatus::Ready;
    }

    LaunchProbes probes_;
    std::function<std::filesystem::path()> steamDirectory_;
    bool gameDataPreset_;
    std::atomic<bool> intact_{false};
    std::atomic<bool> licensed_{false};
};

} // namespace cse::game_app
