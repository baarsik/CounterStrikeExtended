// Counter-Strike Extended.app's executable. It checks the app, Steam, the
// player's license and the game data on every launch. Then it becomes the game,
// or the setup window that explains what is missing.

#include "app_environment.h"

#include "../common/game_data_directory.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using namespace cse::macos_app;

constexpr char CounterStrikeAppText[] = "10";
// Finder used to pass a process serial number to opened applications.
constexpr char ProcessSerialPrefix[] = "-psn_";

std::vector<std::string> PlayerArguments(int count, char** values) {
    std::vector<std::string> arguments;
    for (int index = 1; index < count; ++index) {
        if (std::strncmp(values[index], ProcessSerialPrefix, sizeof(ProcessSerialPrefix) - 1) != 0) {
            arguments.push_back(values[index]);
        }
    }
    return arguments;
}

int Execute(const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    std::vector<char*> values;
    std::string name = program.string();
    values.push_back(name.data());
    std::vector<std::string> copies = arguments;
    for (std::string& argument : copies) {
        values.push_back(argument.data());
    }
    values.push_back(nullptr);
    execv(program.c_str(), values.data());
    std::fprintf(stderr, "Unable to start %s: %s\n", program.c_str(), std::strerror(errno));
    return EXIT_FAILURE;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> arguments = PlayerArguments(argc, argv);
    AppPaths paths;
    std::string error;
    if (!ResolveAppPaths(paths, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return EXIT_FAILURE;
    }
    // The game and the app that the setup window reopens run in other working
    // directories, so give both the absolute path.
    setenv(cse::user_data::EnvironmentVariable, paths.userData.c_str(), 1);
    // Steam identifies the game by these when it did not start the app itself.
    setenv("SteamAppId", CounterStrikeAppText, 1);
    setenv("SteamGameId", CounterStrikeAppText, 1);
    if (!arguments.empty() && arguments.front() == SteamStatusOption) {
        LimitSteamCheck();
        return static_cast<int>(QuerySteam(paths.steamLibrary, RequiredApps(SelectedGame(arguments))));
    }

    const bool importAgain = !std::getenv(SkipOptionKeyVariable) && IsOptionKeyDown();
    unsetenv(SkipOptionKeyVariable);
    const LaunchProbes probes{
        [&paths] { return IsAppIntact(paths.bundle); },
        [&paths, &arguments] { return QuerySteamSeparately(paths.entry, arguments); },
        IsSteamInstalled,
        [&paths] { return CheckGameData(paths.gameData); },
    };
    const bool gameDataPreset = cse::game_data::Directory() != nullptr;
    if (importAgain || CheckLaunch(probes, gameDataPreset) != Problem::None) {
        if (importAgain) {
            setenv(ImportAgainVariable, "1", 1);
        }
        return Execute(paths.setup, arguments);
    }

    if (!gameDataPreset) {
        setenv(cse::game_data::EnvironmentVariable, paths.gameData.c_str(), 1);
    }
    if (chdir(paths.runtime.c_str()) != 0) {
        std::perror("Unable to open the game directory");
        return EXIT_FAILURE;
    }
    if (SelectedGame(arguments).empty()) {
        arguments.insert(arguments.begin(), {"-game", "cstrike"});
    }
    return Execute(paths.runtime / "hl", arguments);
}
