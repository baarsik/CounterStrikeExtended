#include "headless.h"

#include "common.h"

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_keyboard.h>

namespace cse {
namespace headless {
namespace {

bool windowShown = false;

}

#if defined(__APPLE__)
// headless_mac.mm
void PreventAppNap();
void StayOutOfDock();
#endif

bool Enabled() {
    // Asked every frame, while the launch parameters never change.
    static const bool enabled = COM_CheckParm("-headless") != 0;
    return enabled;
}

bool IgnoresEvent(const SDL_Event& event) {
    if (!Enabled() || !IsInputEvent(event.type)) {
        return false;
    }
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        // VGUI polls the modifier keys. The key-up events of this reset arrive here too and change nothing more.
        SDL_ResetKeyboard();
        SDL_SetModState(SDL_KMOD_NONE);
    }
    return true;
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
    // Nobody has to see the game, so it must not keep the display awake.
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
#if defined(__APPLE__)
    // Stops SDL from making this a regular app and activating it.
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    StayOutOfDock();
    PreventAppNap();
#endif
}

}
}
