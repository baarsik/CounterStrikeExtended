// What the engine knows about the night vision of a view while the client library draws its frames.
#include "night_vision.h"
#include "request_sides.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

using namespace night_vision_requests;

constexpr float kClassic = 0.0f;
constexpr float kGreen = 1.0f;
constexpr float kWhite = 2.0f;
constexpr float kStyles[] = {kClassic, kGreen, kWhite};
constexpr int kFrames = 5;

void Require(bool condition, const char* what, float style) {
    if (!condition) {
        std::fprintf(stderr, "FAILED style %g: %s\n", static_cast<double>(style), what);
        std::exit(1);
    }
}

void Start(float style) {
    StartEngine();
    StartClient(EngineFactory);
    SetStyle(style);
}

struct Shown {
    bool isOn;      // While the world is drawn.
    bool byEngine;
    int overlays;
};

// A frame in the engine's order: the messages come first, then the world, the end of the view and the display.
Shown DrawFrame() {
    Shown shown{};
    shown.isOn = cse::nightvision::IsOn();
    shown.byEngine = DrawEndOfView();
    shown.overlays = DrawHud();
    NextFrame();
    return shown;
}

void RequireOff(float style, const char* what) {
    for (int frame = 0; frame < kFrames; ++frame) {
        Require(!DrawFrame().isOn, what, style);
    }
}

void Toggle() {
    for (const float style : kStyles) {
        Start(style);
        RequireOff(style, "off before the first message");
        for (int round = 0; round < 2; ++round) {
            ReceiveToggle(true);
            for (int frame = 0; frame < kFrames; ++frame) {
                const Shown shown = DrawFrame();
                Require(shown.isOn, "on from the first picture", style);
                Require(shown.overlays == (style == kClassic ? 1 : 0), "Classic alone draws the overlay", style);
                Require(shown.byEngine == (style != kClassic && frame > 0), "the engine draws the others", style);
            }
            ReceiveToggle(false);
            DrawFrame();
            RequireOff(style, "off from the second picture after the switch");
        }
    }
}

// Where the renderer cannot draw a phosphor style, the client library draws Classic.
void Fallback() {
    for (const float style : {kGreen, kWhite}) {
        Start(style);
        SetRendererWorks(false);
        ReceiveToggle(true);
        for (int frame = 0; frame < kFrames; ++frame) {
            const Shown shown = DrawFrame();
            Require(shown.isOn && shown.overlays == 1 && !shown.byEngine, "Classic takes its place", style);
        }
    }
}

void Views() {
    for (const float style : kStyles) {
        Start(style);
        ReceiveToggle(true);
        DrawFrame();
        SetMainView(false);
        Require(!cse::nightvision::IsOn(), "a second view of the frame has none", style);
        SetMainView(true);
        Require(cse::nightvision::IsOn(), "the main view has it", style);

        // HLTV shows none, although the message arrives.
        Start(style);
        SetHltv(true);
        ReceiveToggle(true);
        RequireOff(style, "none in HLTV");
    }
}

void ChangeStyle() {
    Start(kClassic);
    ReceiveToggle(true);
    for (const float style : {kClassic, kGreen, kClassic, kWhite, kGreen}) {
        SetStyle(style);
        for (int frame = 0; frame < kFrames; ++frame) {
            Require(DrawFrame().isOn, "on while the style changes", style);
        }
    }
    cse::nightvision::Shutdown();
    Require(!cse::nightvision::IsOn(), "the engine forgets it with its renderer", kGreen);
}

struct Case {
    const char* name;
    void (*run)();
};

constexpr Case kCases[] = {{"toggle", Toggle}, {"fallback", Fallback}, {"views", Views}, {"change-style", ChangeStyle}};

} // namespace

int main(int argumentCount, char** arguments) {
    for (const Case& test : kCases) {
        if (argumentCount == 2 && std::strcmp(arguments[1], test.name) == 0) {
            test.run();
            return 0;
        }
    }
    std::fprintf(stderr, "No such case\n");
    return 1;
}
