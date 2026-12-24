#include "headless.h"

#include "common.h"

#include <SDL3/SDL_hints.h>

namespace cse {
namespace headless {
namespace {

bool windowShown = false;

}

#if defined(__APPLE__)
// headless_mac.mm
void PreventAppNap();
#endif

bool Enabled() {
    // Asked every frame, while the launch parameters never change.
    static const bool enabled = COM_CheckParm("-headless") != 0;
    return enabled;
}

bool Shown() {
    return windowShown;
}

void SetShown(SDL_Window* window, bool shown) {
    windowShown = shown;
    if (shown) {
        SDL_ShowWindow(window);
    } else {
        SDL_HideWindow(window);
    }
}

void PrepareProcess() {
#if defined(__APPLE__)
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    PreventAppNap();
#endif
}

}
}
