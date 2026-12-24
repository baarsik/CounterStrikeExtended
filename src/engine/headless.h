#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>
#include <cstdint>
#include <string>

// -headless runs the client without showing its window, so automation can drive it while someone uses the computer.
namespace cse {
namespace headless {

struct Options {
    bool headless;
    bool automation;
    bool openGL;
};

// Empty when the options may start; otherwise the message for Sys_Error.
inline std::string StartupProblem(const Options& options) {
    if (!options.headless) {
        return {};
    }
    if (!options.automation) {
        return "-headless needs -automation <dir>.";
    }
    // OpenGL keeps no image of a hidden window that a screenshot could read.
    if (options.openGL) {
        return "-headless does not support OpenGL. Remove -gl.";
    }
    return {};
}

// Real keyboard, text, mouse, touch, pen, gamepad and drop events. Window, quit and display events are not input.
inline bool IsInputEvent(std::uint32_t sdlEventType) {
    // SDL numbers keyboard, text, mouse, joystick, gamepad and touch events in one run that ends at the clipboard.
    const bool device = sdlEventType >= SDL_EVENT_KEY_DOWN && sdlEventType < SDL_EVENT_CLIPBOARD_UPDATE;
    const bool drop = sdlEventType >= SDL_EVENT_DROP_FILE && sdlEventType <= SDL_EVENT_DROP_POSITION;
    const bool pen = sdlEventType >= SDL_EVENT_PEN_PROXIMITY_IN && sdlEventType <= SDL_EVENT_PEN_AXIS;
    return device || drop || pen;
}

#if defined(CSE_DEDICATED_ENGINE)
// The dedicated engine has no window. It shares sources that ask.
inline bool Enabled() {
    return false;
}

inline bool IgnoresEvent(const SDL_Event&) {
    return false;
}
#else
// -headless was given.
bool Enabled();

// Whether a headless game skips this event. Also forgets real keys, whose state SDL has already changed.
bool IgnoresEvent(const SDL_Event& event);

// The window of a headless game is on screen, so that someone can watch. Real input stays ignored.
bool Shown();
void SetShown(SDL_Window* window, bool shown);

// Keeps the process out of the Dock and running at full speed, and lets the display sleep. Call before the first start
// of SDL's video subsystem.
void PrepareProcess();
#endif

}
}
