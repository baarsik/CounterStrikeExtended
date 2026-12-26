// Changes the SDL modifier state and checks the keys that the engine reports to VGUI1.
#include <SDL3/SDL_keycode.h>

#include "VGUI_KeyCode.h"

#include <cstdio>
#include <cstdlib>
#include <set>

namespace {
SDL_Keymod modifiers = SDL_KMOD_NONE;

void Require(bool condition, const char *message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

SDL_Keymod SDL_GetModState() {
    return modifiers;
}
}

namespace vgui {
class SurfaceBase {};

class App {
public:
    std::set<KeyCode> held;

    void internalKeyPressed(KeyCode code, SurfaceBase *) {
        Require(held.insert(code).second, "a key was pressed twice");
    }
    void internalKeyReleased(KeyCode code, SurfaceBase *) {
        Require(held.erase(code) == 1, "a key was released without a press");
    }
};
}

#include "modifiers.inc"

int main() {
    const struct {
        SDL_Keymod modifier;
        vgui::KeyCode key;
    } keys[] = {
        {SDL_KMOD_LSHIFT, vgui::KEY_LSHIFT}, {SDL_KMOD_RSHIFT, vgui::KEY_RSHIFT},
        {SDL_KMOD_LALT, vgui::KEY_LALT}, {SDL_KMOD_RALT, vgui::KEY_RALT},
        {SDL_KMOD_LCTRL, vgui::KEY_LCONTROL}, {SDL_KMOD_RCTRL, vgui::KEY_RCONTROL},
        {SDL_KMOD_LGUI, vgui::KEY_LWIN}, {SDL_KMOD_RGUI, vgui::KEY_RWIN},
        {SDL_KMOD_CAPS, vgui::KEY_CAPSLOCK},
    };
    vgui::App app;
    vgui::SurfaceBase surface;
    for (const auto &entry : keys) {
        modifiers = entry.modifier;
        CheckModState(&app, &surface);
        Require(app.held == std::set<vgui::KeyCode>{entry.key}, "a modifier pressed another key");
        modifiers = SDL_KMOD_NONE;
        CheckModState(&app, &surface);
        Require(app.held.empty(), "a released modifier stayed down");
    }

    modifiers = SDL_KMOD_SHIFT;
    CheckModState(&app, &surface);
    modifiers = SDL_KMOD_RSHIFT;
    CheckModState(&app, &surface);
    Require(app.held == std::set<vgui::KeyCode>{vgui::KEY_RSHIFT}, "releasing left Shift released the right one");
    return EXIT_SUCCESS;
}
