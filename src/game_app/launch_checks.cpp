#include "launch_checks.h"

#include "../common/ascii_text.h"

namespace cse::game_app {
namespace {

constexpr std::uint32_t CounterStrikeApp = 10;
constexpr std::uint32_t HalfLifeApp = 70;

} // namespace

Problem CheckLaunch(const LaunchProbes& probes, bool gameDataPreset) {
    if (!probes.appIntact()) {
        return Problem::AppDamaged;
    }
    switch (probes.steam()) {
        case SteamStatus::Ready:
            break;
        case SteamStatus::NotRunning:
            return probes.steamInstalled() ? Problem::SteamNotRunning : Problem::NoSteam;
        case SteamStatus::NotReady:
            return Problem::SteamNotReady;
        case SteamStatus::NotOwned:
            return Problem::NotOwned;
        case SteamStatus::Unavailable:
            return Problem::AppDamaged;
    }
    if (gameDataPreset) {
        return Problem::None;
    }
    switch (probes.gameData()) {
        case GameDataState::Valid:
            return Problem::None;
        case GameDataState::Damaged:
            return Problem::GameDataDamaged;
        case GameDataState::Missing:
            break;
    }
    return Problem::GameDataMissing;
}

std::string SelectedGame(const std::vector<std::string>& arguments) {
    for (std::size_t index = 0; index + 1 < arguments.size(); ++index) {
        if (ascii_text::Lowercase(arguments[index]) == "-game") {
            return ascii_text::Lowercase(arguments[index + 1]);
        }
    }
    return {};
}

std::vector<std::uint32_t> RequiredApps(const std::string& game) {
    if (game == "valve") {
        return {CounterStrikeApp, HalfLifeApp};
    }
    return {CounterStrikeApp};
}

} // namespace cse::game_app
