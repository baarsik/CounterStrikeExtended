#pragma once

// Engine side of bloom, the tight glow around lamps: finds the lamps of a map when it starts, decides which views show
// their glow, and hands the lamps of each view to the renderer.

#include "effect_support.h"

#include <cstdint>

struct model_s;
struct texture_s;

// Whether this client uses bloom on the current map. cse_feature_drawing.cpp answers. Low effect quality turns it off
// unless the server requires it.
bool Bloom_Allowed();

#if defined(CSE_ENABLE_GPU_RENDERER)
namespace cse {
namespace render {
class GpuSession;
class RenderThread;
}
}

// Gives bloom the renderer that has started. Both must outlive Bloom_StopRenderer. Without this call bloom is not
// available.
void Bloom_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread);
// Waits for the glow that is still being drawn and releases everything on the graphics card. Call it before the
// session shuts down, and before volumetric fog loses its renderer, which has the fog of the glow.
void Bloom_StopRenderer();

// Whether this renderer can draw bloom on the current map. The first call creates everything that needs, which takes a
// moment, so make it before the player is in the game. After any failure the answer is no until Bloom_ClearMap.
cse::EffectSupport Bloom_Support();
// The same without creating anything, so a later failure is still possible.
bool Bloom_MayDraw();

// While a model of the client is loaded: the textures that follow belong to the map if isMap says so. The texels are
// gone after that. Costs nothing if this renderer cannot draw bloom.
void Bloom_BeginTextures(bool isMap);
// texels and palette as in the map file.
void Bloom_AddTexture(const texture_s& texture, const std::uint8_t* texels, const std::uint8_t* palette);
// A new map has been loaded and the polygons of its surfaces exist. Finds its lamps if bloom is in use.
void Bloom_NewMap();
// Before the next map, connection or demo. Releases the memory on the graphics card, which only a map with bloom
// needs, and forgets the lamps and a failure.
void Bloom_ClearMap();

// Decides whether the view that is set up now gets glow. Call it for each view before its world is drawn, with the fog
// of that world.
void Bloom_BeginView();
// The decision, until the next view. The view then draws the world without sky and water, the solid brush models, and
// after FindLamps everything else: nothing but a lamp may hide a lamp then.
bool Bloom_InView();
// Reads the light of the lamps that such a view shows.
void Bloom_FindLamps();
// Whether the sprite with these pictures is smoke that the client library draws.
bool Bloom_IsSmoke(const model_s& sprite);
// Around smoke that is drawn over such a view as sprites. A lamp behind it loses its glow long before the smoke hides
// it. Soft smoke needs no mark.
void Bloom_MarkSmoke(bool isSmoke);
// Lays their glow over the finished view, after the player's weapon and before night vision and screen fades.
void Bloom_DrawView();
#else
// OpenGL draws no glow.
inline cse::EffectSupport Bloom_Support() {
    return cse::EffectSupport::No;
}

inline bool Bloom_MayDraw() {
    return false;
}

inline void Bloom_BeginTextures(bool) {
}

inline void Bloom_AddTexture(const texture_s&, const std::uint8_t*, const std::uint8_t*) {
}

inline void Bloom_NewMap() {
}

inline void Bloom_ClearMap() {
}

inline void Bloom_BeginView() {
}

inline bool Bloom_InView() {
    return false;
}

inline void Bloom_FindLamps() {
}

inline bool Bloom_IsSmoke(const model_s&) {
    return false;
}

inline void Bloom_MarkSmoke(bool) {
}

inline void Bloom_DrawView() {
}
#endif
