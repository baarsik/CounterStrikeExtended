#include "steam_status.h"

#include <algorithm>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace cse::game_app {
namespace {

#if defined(_WIN32)
using Module = HMODULE;
#else
using Module = void*;
#endif

template <typename Function>
Function Symbol(Module module, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<Function>(GetProcAddress(module, name));
#else
    return reinterpret_cast<Function>(dlsym(module, name));
#endif
}

} // namespace

SteamStatus QuerySteam(const std::filesystem::path& library, const std::vector<std::uint32_t>& apps) {
    // Steam keeps threads and state in the library, so it stays loaded.
#if defined(_WIN32)
    const Module module = LoadLibraryExW(library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    const Module module = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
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
    void* appsInterface = steamApps();
    SteamStatus status = SteamStatus::NotReady;
    if (appsInterface) {
        const bool owned = std::all_of(apps.begin(), apps.end(), [&](std::uint32_t app) {
            return isSubscribed(appsInterface, app);
        });
        status = owned ? SteamStatus::Ready : SteamStatus::NotOwned;
    }
    shutdown();
    return status;
}

SteamStatus StatusFromExitCode(std::uint32_t code) {
    const auto status = static_cast<SteamStatus>(code);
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

} // namespace cse::game_app
