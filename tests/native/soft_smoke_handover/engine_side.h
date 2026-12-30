#pragma once

// The controls and records of the stand-ins behind the service. Apart from scene.h, since only the engine's headers fit
// to the renderer's.

#include "scene.h"
#include "render/native/soft_smoke_renderer.h"
#include "soft_smoke.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace handover {
namespace engine {

// What the stand-in renderer got in one draw.
struct Drawn {
    cse::softsmoke::SoftSmokeFrame frame;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool onOtherThread = false;
};

// Draws a view with four sprites: blended, added, blended as a texture and blended again.
void DrawSpriteEntities();

// Whether servers allow soft smoke, which another part of the engine decides.
void Allow(bool allowed);
// cl_effect_quality.
void ChooseHighQuality(bool high);
// The fog of the views from now on.
struct ViewFog {
    // As R_RenderFinalFog leaves it: whether the game has fog, and how it looks. The world is drawn before, so it does
    // not matter that the engine turns the fog off for the smoke.
    bool on = false;
    std::array<float, 3> color{};
    float density = 0.0f;
    // The server's fog line, or none for fog of the game itself.
    enum class Line { None, Matched, Free };
    Line line = Line::None;
    // Whether the view uses the grid of volumetric fog.
    bool inGrid = false;
    int waterLevel = 0;
};
void SetFog(const ViewFog& fog);
// The scene of a renderer that starts from now on.
void SetSamples(SDL_GPUSampleCount samples);
void ProvideDepth(bool provided);
// Whether the device could read a depth with one sample.
void ProvideSingleSampleDepth(bool provided);
void LetPrepareFail(bool fails);
void LetDrawFail(bool fails);
void ResizeScene(std::uint32_t width, std::uint32_t height);

// Keeps the render thread from working until Release, the longest delay that posted work can see.
void Hold();
void Release();
// Posts work that does nothing. A started render thread numbers its work, so the answers tell how much came between.
std::uint64_t PostWork();
bool ThreadFailed(std::string& reason);

// All of these wait for the render thread first.
std::vector<Drawn> TakeDraws();
// "flush", "prepare 640x480", "draw", "release", in the order in which they happened.
std::vector<std::string> TakeEvents();
std::string TakeConsoleText();
int LiveRenderers();

} // namespace engine
} // namespace handover
