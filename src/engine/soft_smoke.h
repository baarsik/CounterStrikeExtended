#pragma once

// Engine side of the optional CSESoftSmoke001 service: collects the smoke puffs of a view while the client library
// draws, and hands them to the renderer as one piece of work.

enum class SoftSmokeSupport {
    // The scene has no size yet. The game never sees this, because a renderer starts with a scene and keeps it while
    // the window has no pixels.
    Undecided,
    Yes,
    No,
    // The depth of the scene cannot be read with its number of samples, but with one it could.
    OnlyWithoutAntialiasing,
};

// Whether the server and the player want soft smoke. cse_feature_drawing.cpp answers.
bool SoftSmoke_Allowed();

#if defined(CSE_ENABLE_GPU_RENDERER)
namespace cse {
namespace render {
class GpuSession;
class RenderThread;
}
}

// Gives soft smoke the renderer that has started. Both must outlive SoftSmoke_StopRenderer. Without this call soft
// smoke is not available.
void SoftSmoke_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread);
// Waits for the smoke that is still being drawn and releases everything on the graphics card. Call it before the
// session shuts down.
void SoftSmoke_StopRenderer();

// Whether this renderer can draw soft smoke. The first call creates everything that needs, which takes a moment, so
// make it before the player is in the game. The answer then stays until the renderer stops.
SoftSmokeSupport SoftSmoke_Support();
// The same without creating anything, so a later failure is still possible.
bool SoftSmoke_MayDraw();

// Around the client library's transparent triangles in each view. Between the two calls the service takes puffs.
void SoftSmoke_BeginView();
// Draws the puffs over what the view shows so far. Does nothing without any on the screen, or if the client library has
// already asked for it.
void SoftSmoke_DrawView();
#else
// OpenGL draws the puffs as pictures, and the service does not exist.
inline SoftSmokeSupport SoftSmoke_Support() {
    return SoftSmokeSupport::No;
}

inline bool SoftSmoke_MayDraw() {
    return false;
}

inline void SoftSmoke_BeginView() {
}

inline void SoftSmoke_DrawView() {
}
#endif
