// The start checks, the input filter and the server address rule of -headless. Uses SDL's headers only.
#include "headless.h"
#include "private_address.h"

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

void TestPrivateAddresses() {
    constexpr std::uint8_t privateAddresses[][4] = {
        {10, 0, 0, 1}, {127, 0, 0, 1}, {172, 16, 0, 1}, {172, 31, 255, 255}, {192, 168, 0, 1}};
    for (const auto& address : privateAddresses) {
        Require(cse::IsPrivateIPv4(address), "a private address is local");
    }
    constexpr std::uint8_t publicAddresses[][4] = {{172, 15, 0, 1}, {172, 32, 0, 1}, {192, 167, 1, 1},
        {192, 169, 0, 1}, {192, 255, 0, 1}, {8, 8, 8, 8}, {0, 0, 0, 0}};
    for (const auto& address : publicAddresses) {
        Require(!cse::IsPrivateIPv4(address), "a public address is not local");
    }
}
}

int main() {
    TestStartupProblem();
    TestInputEvents();
    TestPrivateAddresses();
    return EXIT_SUCCESS;
}
