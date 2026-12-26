#pragma once

// The states of the setup window and their texts.

#include "launch_checks.h"
#include "steam_library.h"
#include "translation.h"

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
#if defined(__APPLE__)
    constexpr TextId NotInstalledMessage = TextId::NotInstalledMessageMac;
#else
    constexpr TextId NotInstalledMessage = TextId::NotInstalledMessageWindows;
#endif
    switch (state) {
        case SetupState::Checking:
            return {Translate(TextId::CheckingTitle), Translate(TextId::CheckingMessage),
                "", ""};
        case SetupState::Found:
            return {Translate(TextId::FoundTitle), Translate(TextId::FoundMessage),
                Translate(TextId::ImportAndPlay), Translate(TextId::ChooseFolder)};
        case SetupState::ImportAgain:
            return {Translate(TextId::ImportAgainTitle), Translate(TextId::ImportAgainMessage),
                Translate(TextId::ImportAgain), Translate(TextId::Play)};
        case SetupState::Repair:
            return {Translate(TextId::RepairTitle), Translate(TextId::RepairMessage),
                Translate(TextId::RepairAndPlay), Translate(TextId::ChooseFolder)};
        case SetupState::NotInstalled:
            return {Translate(TextId::NotInstalledTitle), Translate(NotInstalledMessage),
                Translate(TextId::OpenInSteam), Translate(TextId::ChooseFolder)};
        case SetupState::Downloading:
            return {Translate(TextId::DownloadingTitle), Translate(TextId::DownloadingMessage),
                "", Translate(TextId::ChooseFolder)};
        case SetupState::NoSteam:
            return {Translate(TextId::NoSteamTitle), Translate(TextId::NoSteamMessage),
                Translate(TextId::GetSteam), ""};
        case SetupState::SteamNotRunning:
            return {Translate(TextId::SteamNotRunningTitle), Translate(TextId::SteamNotRunningMessage),
                Translate(TextId::OpenSteam), ""};
        case SetupState::SteamNotReady:
            return {Translate(TextId::SteamNotReadyTitle), Translate(TextId::SteamNotReadyMessage),
                Translate(TextId::OpenSteam), Translate(TextId::TryAgain)};
        case SetupState::NotOwned:
            return {Translate(TextId::NotOwnedTitle), Translate(TextId::NotOwnedMessage),
                Translate(TextId::ViewInStore), Translate(TextId::TryAgain)};
        case SetupState::AppDamaged:
            return {Translate(TextId::AppDamagedTitle), Translate(TextId::AppDamagedMessage),
                Translate(TextId::OpenDownloadPage), Translate(TextId::Quit)};
        case SetupState::Importing:
            return {Translate(TextId::ImportingTitle), Translate(TextId::ImportingMessage),
                Translate(TextId::Cancel), ""};
        case SetupState::Failed:
            return {Translate(TextId::FailedTitle), "",
                Translate(TextId::TryAgain), Translate(TextId::ChooseFolder)};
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
