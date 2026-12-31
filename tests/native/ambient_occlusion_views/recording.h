#pragma once

// Stand-ins for the backend, the session and the renderers of ambient occlusion and bloom. The recorder of the draws is
// the production one, so the engine reads real state from it.

#include "render/native/ambient_occlusion_renderer.h"
#include "render/native/bloom_renderer.h"

#include <cstddef>
#include <string>
#include <vector>

namespace occlusion_views {

constexpr int kWidth = 640;
constexpr int kHeight = 360;

enum class Threading {
    Inline,
    Threaded,
};

// Whether the shader can read the depth of the scene.
enum class DepthReads {
    Yes,
    OnlyWithoutAntialiasing,
    No,
};

// Connects the graphics API, sets the map up and starts the renderer.
void Start(Threading threading = Threading::Inline, DepthReads depth = DepthReads::Yes, bool hasLamps = false);
void Stop();
// A renderer that restarts, as after a new window.
void Restart(DepthReads depth);
// A scene without a size, as before the first frame.
void SetSceneSize(int width, int height);

// Every call of the graphics API since the last time, with its values, and the events between them.
std::vector<std::string> TakeCalls();
std::string TakeConsoleText();

// How many draws use the grid of volumetric fog, smooth colors and the alpha of the scene.
struct DrawMarks {
    std::size_t draws = 0;
    std::size_t withFogGrid = 0;
    std::size_t withSmoothColor = 0;
    // How many leave the alpha of the scene, and how many take from it what they hide.
    std::size_t keepAlpha = 0;
    std::size_t withSmoke = 0;
    // Where the alpha of the scene becomes 1, as for glScissor.
    std::vector<std::array<int, 4>> alphaClears;
};
// One for the draws before each shade, and one for those since the last. Without shade there is only one.
std::vector<DrawMarks> TakeMarks();

// What the renderer was asked to draw.
std::vector<cse::occlusion::OcclusionFrame> TakeFrames();
// What the renderer of bloom was asked to do in one view.
struct GlowWork {
    cse::bloom::BloomFrame frame;
    cse::bloom::BloomLamps lamps;
    bool isDrawn = false; // And not only looked for.
};
std::vector<GlowWork> TakeGlows();
// Of either renderer.
void FailPreparing(bool fails);
void FailDrawing(bool fails);
// Renderers with resources on the graphics card.
int ReadyRenderers();
// With a render thread, its work waits between the two calls.
void HoldRenderThread();
void ReleaseRenderThread();
void WaitForRenderThread();
// Stops the renderer while the render thread is held, and lets that go on only a moment later. A renderer that is
// released before the work that needs it ends the test.
void StopHeldRenderer();

} // namespace occlusion_views
