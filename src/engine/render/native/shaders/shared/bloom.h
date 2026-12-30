// The formulas of bloom: a soft glow around the lamps of the world. bloom_renderer.cpp runs the passes and writes
// BloomConstants. Colors are display values, as in the scene, so the glow never passes white. The small pictures hold
// the view alone, from their upper left corner on. Each level is half as large as the one before.
#ifndef CSE_SHADER_BLOOM_H
#define CSE_SHADER_BLOOM_H

#include "shader_language.h"
#include "smooth_light.h"

struct BloomConstants {
    float4 view;   // Upper left corner and size of the view, as shares of the size of the scene
    float4 bounds; // The first and the last place where a filtered read of the scene stays inside the view
    float4 target; // Upper left corner of what the pass draws, in pixels of its target, and 1 / the size of that
    float4 texels; // 1 / the size of the first texture and of the second one
    float4 values; // Reads of the scene in each direction, weights of the first and the second texture, strength
};

CSE_CONSTANT float3 kBloomBrightness = float3(0.299f, 0.587f, 0.114f);

// The brightness where a color begins to be a lamp, and how much more makes it a full one. Sunlit walls, sand and
// gravel stay below it, except for a few pixels.
CSE_CONSTANT float kBloomLampStart = 0.90f;
CSE_CONSTANT float kBloomLampRange = 0.08f;
// The same for the lamps that things drawn after the world may hide. Lower, because shade in its corner or thin smoke
// leaves a lamp in view.
CSE_CONSTANT float kBloomVisibleStart = 0.60f;
CSE_CONSTANT float kBloomVisibleRange = 0.20f;

CSE_CONSTANT float kBloomSpread = 0.5f; // Texels from a place to each of the reads that make a picture smaller.
CSE_CONSTANT float kBloomGain = 8.0f;
// The share of the smallest level in the glow. bloom_renderer.cpp has those of the others.
CSE_CONSTANT float kBloomWide = 0.45f;
// The glow stays below this share of white. With 0.07, dark figures before dark walls lose more contrast than they may.
CSE_CONSTANT float kBloomMost = 0.06f;
// How fast much light around a place takes its glow away: a third of the neighborhood is enough for none.
CSE_CONSTANT float kBloomCrowd = 3.0f;
CSE_CONSTANT float kBloomLeast = 0.25f / 255.0f; // Less glow leaves a pixel as it is.

// Where a read of the scene lies. The reads divide the part of the view that a texel covers evenly.
float2 BloomScenePlace(float2 position, int2 read, BloomConstants u) {
    const float2 texel = floor(position) + (float2(read) + 0.5f) / u.values.x;
    return clamp(u.view.xy + u.view.zw * texel * u.target.zw, u.bounds.xy, u.bounds.zw);
}

// The place of a pixel of the target in the picture that the pass draws.
float2 BloomPlace(float2 position, BloomConstants u) {
    return (position - u.target.xy) * u.target.zw;
}

// Four filtered reads that enlarge a small picture without corners: a cubic B-spline. With less smoothness the glow of
// a small lamp is a square.
struct BloomReads {
    float2 first;  // Place of the upper left read
    float2 last;   // Place of the lower right one
    float2 weight; // Share of the last column and of the last row
};

// texel is 1 / the size of the picture.
BloomReads BloomSmoothReads(float2 place, float2 texel) {
    const float2 position = place / texel - 0.5f;
    const float2 texelBefore = floor(position);
    const float2 behind = position - texelBefore;
    const float2 ahead = 1.0f - behind;
    // Of the four texels in a row.
    const float2 weight0 = ahead * ahead * ahead / 6.0f;
    const float2 weight1 = (4.0f + behind * behind * (3.0f * behind - 6.0f)) / 6.0f;
    const float2 weight3 = behind * behind * behind / 6.0f;
    BloomReads reads;
    reads.weight = 1.0f - weight0 - weight1;
    reads.first = (texelBefore - 0.5f + weight1 / (weight0 + weight1)) * texel;
    reads.last = (texelBefore + 1.5f + weight3 / reads.weight) * texel;
    return reads;
}

// The light of a lamp, or none.
float3 BloomLamp(float3 color) {
    const float share = saturate((dot(color, kBloomBrightness) - kBloomLampStart) / kBloomLampRange);
    return color * (share * share);
}

// The light of a place that can show a lamp.
float3 BloomVisible(float3 color) {
    return color * saturate((dot(color, kBloomBrightness) - kBloomVisibleStart) / kBloomVisibleRange);
}

// around is the light of the levels 1 to 3 around a place, wide that of the smallest level.
float3 BloomLight(float3 around, float3 wide, float strength) {
    const float alone = saturate(1.0f - kBloomCrowd * max(wide.x, max(wide.y, wide.z)));
    const float3 glow = (around + kBloomWide * wide) * (kBloomGain * alone);
    return glow * (strength / (1.0f + max(glow.x, max(glow.y, glow.z)) / kBloomMost));
}

bool BloomShows(float3 glow) {
    return max(glow.x, max(glow.y, glow.z)) >= kBloomLeast;
}

// Hides the steps between two levels of the scene. The noise ends with the glow, so it draws no border itself.
float3 BloomNoisy(float3 glow, float2 pixel) {
    return glow + min(glow, float3(kColorNoise, kColorNoise, kColorNoise)) * ColorNoise(pixel);
}

#endif
