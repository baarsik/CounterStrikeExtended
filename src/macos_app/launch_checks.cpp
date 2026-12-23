#include "launch_checks.h"

#include <algorithm>
#include <strings.h>

namespace cse::macos_app {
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
        if (strcasecmp(arguments[index].c_str(), "-game") == 0) {
            std::string game = arguments[index + 1];
            std::transform(game.begin(), game.end(), game.begin(), [](char character) {
                return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
            });
            return game;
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

} // namespace cse::macos_app
