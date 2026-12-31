#pragma once

// Engine side of volumetric fog: reads the light of a map when it starts, fills the renderer's grid before each view,
// and decides which draws of the view take their fog from it.

// Whether this client uses volumetric fog on the current map. cse_feature_drawing.cpp answers.
bool VolumetricFog_Allowed();

#if defined(CSE_ENABLE_GPU_RENDERER)
namespace cse {
namespace render {
class GpuSession;
class RenderThread;
}
namespace volfog {
class VolumetricFogRenderer;
}
}

// Gives volumetric fog the renderer that has started. Both must outlive VolumetricFog_StopRenderer. Without this call
// volumetric fog is not available.
void VolumetricFog_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread);
// Waits for the fog that is still being drawn and releases everything on the graphics card. Call it before the session
// shuts down.
void VolumetricFog_StopRenderer();

// Whether this renderer can draw volumetric fog on the current map. The first call creates everything that needs,
// which takes a moment, so make it before the player is in the game. After any failure the answer is no until
// VolumetricFog_ClearMap.
bool VolumetricFog_CanDraw();
// The same without creating anything, so a later failure is still possible.
bool VolumetricFog_MayDraw();

// A new map has been loaded. If it has fog and the feature is in use, this copies what the fog needs of it and works
// out its light on other threads.
void VolumetricFog_NewMap();
// Before the memory of the map goes. Ends the work of the other threads.
void VolumetricFog_ClearMap();

// Around the drawing of a view, before anything of it is drawn and before the player's weapon.
void VolumetricFog_BeginView();
void VolumetricFog_EndView();
// Between the two, whether this view takes its fog from the grid.
bool VolumetricFog_InView();
// At any time, whether the views of this map have volumetric fog. Not while its light is still being worked out.
bool VolumetricFog_IsDrawn();
// What fills the grid of each view, or null. Only work on the render thread may use it, and none after
// VolumetricFog_StopRenderer.
const cse::volfog::VolumetricFogRenderer* VolumetricFog_Renderer();
#else
// OpenGL draws flat fog.
inline bool VolumetricFog_CanDraw() {
    return false;
}

inline bool VolumetricFog_MayDraw() {
    return false;
}

inline void VolumetricFog_NewMap() {
}

inline void VolumetricFog_ClearMap() {
}

inline void VolumetricFog_BeginView() {
}

inline void VolumetricFog_EndView() {
}

inline bool VolumetricFog_InView() {
    return false;
}

inline bool VolumetricFog_IsDrawn() {
    return false;
}
#endif
