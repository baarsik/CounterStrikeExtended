// Stands in for libsteam_api.dylib. CSE_STUB_STEAM selects how it behaves.
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool Is(const char* mode) {
    const char* selected = getenv("CSE_STUB_STEAM");
    return selected && strcmp(selected, mode) == 0;
}

bool SteamAPI_IsSteamRunning(void) {
    return !Is("closed");
}

bool SteamAPI_Init(void) {
    while (Is("hang")) {
        pause();
    }
    if (Is("crash")) {
        raise(SIGKILL);
    }
    return !Is("signed-out");
}

void SteamAPI_Shutdown(void) {}

void* SteamAPI_SteamApps_v008(void) {
    return (void*)SteamAPI_SteamApps_v008;
}

bool SteamAPI_ISteamApps_BIsSubscribedApp(void* apps, uint32_t app) {
    const uint32_t CounterStrike = 10;
    (void)apps;
    return Is("owns-both") || (Is("owns-cs") && app == CounterStrike);
}
