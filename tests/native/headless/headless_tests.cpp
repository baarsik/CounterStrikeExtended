// The start checks and the input filter of -headless. Uses SDL's headers only.
#include "headless.h"

#include <cstdio>
#include <cstdlib>

namespace {
using cse::headless::IsInputEvent;
using cse::headless::StartupProblem;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

void TestStartupProblem() {
    Require(StartupProblem({false, false, true}).empty(), "a normal OpenGL start is allowed");
    Require(StartupProblem({true, true, false}).empty(), "headless with automation is allowed");
    Require(StartupProblem({true, false, false}) == "-headless needs -automation <dir>.", "headless alone is refused");
    Require(StartupProblem({true, true, true}) == "-headless does not support OpenGL. Remove -gl.",
        "OpenGL is refused");
}

void TestInputEvents() {
    for (auto type : {SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP, SDL_EVENT_TEXT_INPUT, SDL_EVENT_MOUSE_MOTION,
             SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_FINGER_DOWN, SDL_EVENT_PEN_DOWN,
             SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_DROP_FILE}) {
        Require(IsInputEvent(type), "real input is ignored");
    }
    for (auto type : {SDL_EVENT_QUIT, SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_CLOSE_REQUESTED,
             SDL_EVENT_DISPLAY_ADDED}) {
        Require(!IsInputEvent(type), "window and quit events still arrive");
    }
}
}

int main() {
    TestStartupProblem();
    TestInputEvents();
    return EXIT_SUCCESS;
}
