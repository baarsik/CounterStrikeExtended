#pragma once

// The player's setting for smooth colors and light. While it is on, the light of the map lies in pages with twice the
// size of the lightmaps, and the draws of a view are marked for noise and smooth light. gl_rsurf.cpp calculates the
// light and decides when a page changes.

#include "smooth_light_page.h"

struct model_s;
struct msurface_s;

#if defined(CSE_ENABLE_GPU_RENDERER)
// Registers gl_smooth_light, and gl_smooth_light_supported for the options.
void SmoothLight_Init();

// Around the drawing of a view, before anything of it is drawn and after the player's weapon. The first builds the
// light of the map again if the setting has changed.
void SmoothLight_BeginView();
void SmoothLight_EndView();

// Before all light is built. Creates the shaders if the setting is on, decides whether the light goes into pages, and
// empties the pages.
void SmoothLight_BeginPages();
// Whether the light goes into pages. The lightmaps are not kept up to date then.
bool SmoothLight_HasPages();
// Writes the light of a surface into its page, from one value for each luxel.
void SmoothLight_Store(const msurface_s& surface, const cse::smoothlight::Luxel* luxels);
// Gives the bound texture a whole page, or the rows of a page that have changed, counted in luxels. Returns false, and
// does nothing, without pages.
bool SmoothLight_CreateTexture(int page);
bool SmoothLight_UpdateTexture(int page, int firstRow, int rowCount);

// Before the world or a brush model is drawn, with its lights marked. If the light of the map has changed since the last
// view, or a light moves, this changes the light of all surfaces that the player can see, so that each page is uploaded
// once and not again for each surface.
void SmoothLight_UpdateWorld();
void SmoothLight_UpdateModel(const model_s& model);
// When a surface is drawn whose light has changed. Light that changed while its surface was hidden is found only here:
// the first such surface of the world brings all that the player can see up to date, so that each page is still uploaded
// once. Returns false if this surface is not among them, which leaves its light to the caller.
bool SmoothLight_BringUpToDate(const msurface_s& surface);
#else
// OpenGL has no place for the noise and draws the lightmaps.
inline void SmoothLight_Init() {
}

inline void SmoothLight_BeginView() {
}

inline void SmoothLight_EndView() {
}

inline void SmoothLight_BeginPages() {
}

inline bool SmoothLight_HasPages() {
    return false;
}

inline void SmoothLight_Store(const msurface_s&, const cse::smoothlight::Luxel*) {
}

inline bool SmoothLight_CreateTexture(int) {
    return false;
}

inline bool SmoothLight_UpdateTexture(int, int, int) {
    return false;
}

inline void SmoothLight_UpdateWorld() {
}

inline void SmoothLight_UpdateModel(const model_s&) {
}

inline bool SmoothLight_BringUpToDate(const msurface_s&) {
    return false;
}
#endif
