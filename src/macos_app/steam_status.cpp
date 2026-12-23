#include "steam_status.h"

#include <algorithm>
#include <cerrno>
#include <crt_externs.h>
#include <csignal>
#include <dlfcn.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace cse::macos_app {
namespace {

constexpr unsigned int SteamCheckSeconds = 10;

template <typename Function>
Function Symbol(void* module, const char* name) {
    return reinterpret_cast<Function>(dlsym(module, name));
}

SteamStatus StatusFromExit(int exitState) {
    if (!WIFEXITED(exitState)) {
        return SteamStatus::NotReady;
    }
    const auto status = static_cast<SteamStatus>(WEXITSTATUS(exitState));
    switch (status) {
        case SteamStatus::Ready:
        case SteamStatus::NotRunning:
        case SteamStatus::NotReady:
        case SteamStatus::NotOwned:
        case SteamStatus::Unavailable:
            return status;
    }
    return SteamStatus::NotReady;
}

} // namespace

SteamStatus QuerySteam(const std::filesystem::path& library, const std::vector<std::uint32_t>& apps) {
    // Steam keeps threads and state in the library, so it stays loaded.
    void* module = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        return SteamStatus::Unavailable;
    }
    const auto isRunning = Symbol<bool (*)()>(module, "SteamAPI_IsSteamRunning");
    const auto initialize = Symbol<bool (*)()>(module, "SteamAPI_Init");
    const auto shutdown = Symbol<void (*)()>(module, "SteamAPI_Shutdown");
    const auto steamApps = Symbol<void* (*)()>(module, "SteamAPI_SteamApps_v008");
    const auto isSubscribed = Symbol<bool (*)(void*, std::uint32_t)>(module, "SteamAPI_ISteamApps_BIsSubscribedApp");
    if (!isRunning || !initialize || !shutdown || !steamApps || !isSubscribed) {
        return SteamStatus::Unavailable;
    }
    if (!isRunning()) {
        return SteamStatus::NotRunning;
    }
    if (!initialize()) {
        return SteamStatus::NotReady;
    }
    void* interface = steamApps();
    SteamStatus status = SteamStatus::NotReady;
    if (interface) {
        const bool owned = std::all_of(apps.begin(), apps.end(), [&](std::uint32_t app) {
            return isSubscribed(interface, app);
        });
        status = owned ? SteamStatus::Ready : SteamStatus::NotOwned;
    }
    shutdown();
    return status;
}

SteamStatus QuerySteamSeparately(const std::filesystem::path& entry, const std::vector<std::string>& arguments) {
    std::vector<std::string> copies{entry.string(), SteamStatusOption};
    copies.insert(copies.end(), arguments.begin(), arguments.end());
    std::vector<char*> values;
    for (std::string& argument : copies) {
        values.push_back(argument.data());
    }
    values.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    for (const int descriptor : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
        posix_spawn_file_actions_addopen(&actions, descriptor, "/dev/null", O_RDWR, 0);
    }
    pid_t process = 0;
    const int failure = posix_spawn(&process, entry.c_str(), &actions, nullptr, values.data(), *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    if (failure != 0) {
        return SteamStatus::Unavailable;
    }
    int exitState = 0;
    while (waitpid(process, &exitState, 0) < 0) {
        if (errno != EINTR) {
            return SteamStatus::NotReady;
        }
    }
    return StatusFromExit(exitState);
}

void LimitSteamCheck() {
    sigset_t alarmSignal;
    sigemptyset(&alarmSignal);
    sigaddset(&alarmSignal, SIGALRM);
    signal(SIGALRM, SIG_DFL);
    sigprocmask(SIG_UNBLOCK, &alarmSignal, nullptr);
    alarm(SteamCheckSeconds);
}

} // namespace cse::macos_app
