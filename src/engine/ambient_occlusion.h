#pragma once

// Engine side of ambient occlusion, the soft shade where walls, floors and crates meet: decides which views get it, and
// asks the renderer to shade the world before anything else is drawn over it.

#include "effect_support.h"

// Whether this client uses ambient occlusion on the current map. cse_feature_drawing.cpp answers.
bool AmbientOcclusion_Allowed();

#if defined(CSE_ENABLE_GPU_RENDERER)
namespace cse {
namespace render {
class GpuSession;
class RenderThread;
}
}

// Gives ambient occlusion the renderer that has started. Both must outlive AmbientOcclusion_StopRenderer. Without this
// call ambient occlusion is not available.
void AmbientOcclusion_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread);
// Waits for the shade that is still being drawn and releases everything on the graphics card. Call it before the
// session shuts down.
void AmbientOcclusion_StopRenderer();

// Whether this renderer can draw ambient occlusion on the current map. The first call creates everything that needs,
// which takes a moment, so make it before the player is in the game. After any failure the answer is no until
// AmbientOcclusion_ClearMap.
cse::EffectSupport AmbientOcclusion_Support();
// The same without creating anything, so a later failure is still possible.
bool AmbientOcclusion_MayDraw();

// Before the next map, connection or demo. Releases the memory on the graphics card, which only a map with ambient
// occlusion needs, and forgets a failure.
void AmbientOcclusion_ClearMap();

// Decides whether the view that is set up now gets shade. Call it for each view before its world is drawn, with the fog
// of that world.
void AmbientOcclusion_BeginView();
// The decision, until the next view. The view then draws the world without sky and water, the solid brush models, the
// shade, and after that everything else: only what is in the depth of the scene gives and gets shade.
bool AmbientOcclusion_InView();
// Shades what such a view shows so far.
void AmbientOcclusion_DrawView();
#else
// OpenGL draws no shade.
inline cse::EffectSupport AmbientOcclusion_Support() {
    return cse::EffectSupport::No;
}

inline bool AmbientOcclusion_MayDraw() {
    return false;
}

inline void AmbientOcclusion_ClearMap() {
}

inline void AmbientOcclusion_BeginView() {
}

inline bool AmbientOcclusion_InView() {
    return false;
}

inline void AmbientOcclusion_DrawView() {
}
#endif
