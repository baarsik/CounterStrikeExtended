// Stands in for steam_api64.dll. CSE_STUB_STEAM selects how it behaves.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <windows.h>

namespace {

bool Is(const char* mode) {
    const char* selected = std::getenv("CSE_STUB_STEAM");
    return selected && std::strcmp(selected, mode) == 0;
}

} // namespace

extern "C" {

__declspec(dllexport) bool SteamAPI_IsSteamRunning() {
    return !Is("closed");
}

__declspec(dllexport) bool SteamAPI_Init() {
    if (Is("hang")) {
        Sleep(INFINITE);
    }
    if (Is("crash")) {
        RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
    }
    return !Is("signed-out");
}

__declspec(dllexport) void SteamAPI_Shutdown() {}

__declspec(dllexport) void* SteamAPI_SteamApps_v008() {
    return reinterpret_cast<void*>(SteamAPI_SteamApps_v008);
}

__declspec(dllexport) bool SteamAPI_ISteamApps_BIsSubscribedApp(void*, std::uint32_t app) {
    constexpr std::uint32_t CounterStrike = 10;
    return Is("owns-both") || (Is("owns-cs") && app == CounterStrike);
}

} // extern "C"
