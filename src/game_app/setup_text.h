#pragma once

// Every text of the setup window, in one place so translations can follow.

#include "launch_checks.h"
#include "steam_library.h"

namespace cse::game_app {

enum class SetupState {
    Checking,
    Found,
    ImportAgain,
    Repair,
    NotInstalled,
    Downloading,
    NoSteam,
    SteamNotRunning,
    SteamNotReady,
    NotOwned,
    AppDamaged,
    Importing,
    Failed,
};

constexpr char InstallAddress[] = "steam://install/10";
constexpr char StoreAddress[] = "steam://store/10";
constexpr char SteamAddress[] = "steam://open/main";
constexpr char SteamDownloadAddress[] = "https://store.steampowered.com/about/";
constexpr char DownloadAddress[] = "https://github.com/baarsik/CounterStrikeExtended/releases";

struct SetupText {
    const char* title;
    const char* message;
    const char* primary;   // Empty: no button.
    const char* secondary; // Empty: no button.
};

inline SetupText TextFor(SetupState state) {
    switch (state) {
        case SetupState::Checking:
            return {"Checking Steam", "This usually takes a moment.", "", ""};
        case SetupState::Found:
            return {"Counter-Strike was found in Steam",
                "Its game files will be copied for this app. Your Steam copy will not change.", "Import and Play",
                "Choose Folder…"};
        case SetupState::ImportAgain:
            return {"Import the game files again?",
                "This replaces the imported game files with the current ones from Steam. Your settings and downloads "
                "stay as they are.", "Import Again", "Play"};
        case SetupState::Repair:
            return {"Some game files are missing or changed",
                "They will be copied from Steam again. Your settings and downloads stay as they are.",
                "Repair and Play", "Choose Folder…"};
        case SetupState::NotInstalled:
#if defined(__APPLE__)
            return {"Install Counter-Strike in Steam",
                "This window continues when it is ready. Steam may warn that the game does not run on this Mac. "
                "Install it anyway: only its game files are needed.", "Open in Steam", "Choose Folder…"};
#else
            return {"Install Counter-Strike in Steam",
                "This window continues when it is ready. You can install it on any drive.", "Open in Steam",
                "Choose Folder…"};
#endif
        case SetupState::Downloading:
            return {"Steam is downloading Counter-Strike", "This window continues when the download is finished.", "",
                "Choose Folder…"};
        case SetupState::NoSteam:
            return {"Steam is not installed", "Counter-Strike Extended needs Steam and a copy of Counter-Strike.",
                "Get Steam", ""};
        case SetupState::SteamNotRunning:
            return {"Steam is not running",
                "Counter-Strike Extended needs Steam to be open and signed in. The game starts when Steam is ready.",
                "Open Steam", ""};
        case SetupState::SteamNotReady:
            return {"Steam is not ready",
                "Sign in to Steam with an account that owns Counter-Strike. The game starts when Steam is ready.",
                "Open Steam", "Try Again"};
        case SetupState::NotOwned:
            return {"This Steam account does not own the game",
                "Counter-Strike Extended needs Counter-Strike in your Steam library. Half-Life is also needed to play "
                "Half-Life.", "View in Steam Store", "Try Again"};
        case SetupState::AppDamaged:
            return {"This copy of Counter-Strike Extended is damaged", "Download it again. Your settings are safe.",
                "Open Download Page", "Quit"};
        case SetupState::Importing:
            return {"Copying game files", "The game starts when this is finished.", "Cancel", ""};
        case SetupState::Failed:
            return {"The game files could not be imported", "", "Try Again", "Choose Folder…"};
    }
    return {"", "", "", ""};
}

// The state for a problem. Problem::None has no window state of its own.
inline SetupState StateFor(Problem problem, CopyState copy) {
    switch (problem) {
        case Problem::None:
            return SetupState::ImportAgain;
        case Problem::AppDamaged:
            return SetupState::AppDamaged;
        case Problem::NoSteam:
            return SetupState::NoSteam;
        case Problem::SteamNotRunning:
            return SetupState::SteamNotRunning;
        case Problem::SteamNotReady:
            return SetupState::SteamNotReady;
        case Problem::NotOwned:
            return SetupState::NotOwned;
        case Problem::GameDataMissing:
        case Problem::GameDataDamaged:
            break;
    }
    if (copy == CopyState::Installed) {
        return problem == Problem::GameDataDamaged ? SetupState::Repair : SetupState::Found;
    }
    return copy == CopyState::Downloading ? SetupState::Downloading : SetupState::NotInstalled;
}

// States that continue by themselves when the player fixes something elsewhere.
inline bool IsWaiting(SetupState state) {
    switch (state) {
        case SetupState::NotInstalled:
        case SetupState::Downloading:
        case SetupState::NoSteam:
        case SetupState::SteamNotRunning:
        case SetupState::SteamNotReady:
        case SetupState::NotOwned:
            return true;
        default:
            return false;
    }
}

// Reports whether everything before the game data is in order, so an import may start.
inline bool ConcernsGameData(Problem problem) {
    return problem == Problem::None || problem == Problem::GameDataMissing || problem == Problem::GameDataDamaged;
}

} // namespace cse::game_app
