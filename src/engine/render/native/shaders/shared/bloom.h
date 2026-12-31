// The formulas of bloom: a tight glow around the lamps of the world. bloom_lamps.cpp turns the lamps into triangles,
// bloom_renderer.cpp runs the passes and writes BloomConstants. Colors are display values, as in the scene, so the glow
// never passes white.
//
// The lamps are drawn into a small picture with square texels. Each following picture is exactly half as large; a place
// x in it is the place 2x in the one before, counted in texels from the upper left corner. Around every picture it is
// black. The rows of the first one are the same for all views, so the glow has the same size in each.
#ifndef CSE_SHADER_BLOOM_H
#define CSE_SHADER_BLOOM_H

#include "shader_language.h"
#include "smooth_light.h"
#include "soft_smoke.h"

struct BloomConstants {
    float4 scene;      // Upper left corner of the view, in pixels of the scene, and 1 / the size of the scene
    float4 bounds;     // The first and the last place where a filtered read of the scene stays inside the view
    float4 depthRange; // Stored depth of the near plane, 1/(far - near stored depth), near plane, far plane
    float4 lamps;      // Pixels of the view along the edge of a texel of the first picture, samples of a pixel
    float4 texels;     // Size of the picture that the pass reads smoothly, and 1 / that
    float4 values;     // Shares of the smaller and of the larger picture, pixels of the view for each texel, strength
};

CSE_CONSTANT float3 kBloomBrightness = float3(0.299f, 0.587f, 0.114f);

// The brightness where a lamp begins to glow, and how much more makes it a full one.
CSE_CONSTANT float kBloomLampStart = 0.55f;
CSE_CONSTANT float kBloomLampRange = 0.25f;

// The share of its brightness that a lamp still has under something see-through, such as glass: here it counts as
// hidden, and with so much more as seen.
CSE_CONSTANT float kBloomCoveredShare = 0.70f;
CSE_CONSTANT float kBloomClearRange = 0.27f;
// Smoke that lets no more light through than this leaves no glow. A lamp glows so strongly that the light of a small
// part of it would already stand out from the smoke, and the color does not tell a dim lamp from the smoke before it.
CSE_CONSTANT float kBloomSmokedShare = 0.90f;

CSE_CONSTANT float kBloomDepthTolerance = 1.0f; // Units that a surface may lie before a lamp and still belong to it.
CSE_CONSTANT float kBloomFarthest = 65536.0f;   // Units
CSE_CONSTANT int kBloomReads = 2;               // Of the scene for each texel, in each direction.
CSE_CONSTANT float kBloomReadSpread = 0.25f;    // Texels from the place to each of them.
CSE_CONSTANT float kBloomDeep = 4.0f;           // Texels from the edge of a lamp to where each read needs one depth.
// A lamp is read a pixel and this share of a texel from its edge, if it is wide enough. bloom_lamps.cpp repeats it.
CSE_CONSTANT float kBloomInsideTexel = 0.5f;
CSE_CONSTANT float kBloomBorder = 4.0f;         // Texels from the edge of the view to where a lamp counts fully.
CSE_CONSTANT float kBloomThickHaze = 0.02f;     // Fog that lets less light through hides a lamp.

// Texels from a place to each of the four reads that make a picture smaller. With less, the glow of a small lamp
// pulses while the view turns.
CSE_CONSTANT float kBloomSpread = 0.85f;
CSE_CONSTANT float kBloomGain = 5.0f;
CSE_CONSTANT float kBloomMost = 0.8f;            // The glow stays below this share of white.
CSE_CONSTANT float kBloomLeast = 0.25f / 255.0f; // Less glow leaves a pixel as it is.

float BloomStrongest(float3 color) {
    return max(color.x, max(color.y, color.z));
}

// Lamps ---------------------------------------------------------------------------------------------------------------

// What a corner of a triangle knows about its lamp. All of it changes evenly over the picture.
struct BloomLamp {
    float4 edge;  // Pixels to the nearest edge of the lamp, direction away from that, and how far inside to read
    float4 plane; // 1 / the depth of the lamp, its change for a pixel in that direction and for one in any, and the
                  // share of the light that counts
    float4 most;  // The lamp's own color and 1 for lamps that the scene shows only at the end, else 0
};

bool BloomIsLate(BloomLamp lamp) {
    return lamp.most.w >= 0.5f;
}

// How much of a texel the lamp covers.
float BloomCoverage(BloomLamp lamp, BloomConstants u) {
    return saturate(lamp.edge.x / u.lamps.x + 0.5f);
}

// What a texel sees of its lamp.
struct BloomSight {
    float4 color; // The mean color of the lamp, and the share of its light that smoke lets through: SceneAlpha
    float shown;  // The share of the lamp that nothing with a depth hides
};

// sum holds the colors of the reads, each times the square of its samples that show the lamp: a pixel at the edge of
// something else also shows that, so it counts less. weight is the sum of these squares, shown the number of all those
// samples and most what it can be.
BloomSight BloomSeen(float4 sum, float weight, float shown, float most) {
    BloomSight sight;
    sight.color = sum / max(weight, 1.0f);
    sight.shown = shown / most;
    return sight;
}

// What the first step keeps of a texel: the color of the lamp times the share of the texel that shows it, and that.
float4 BloomFound(BloomSight sight, float coverage) {
    return float4(sight.color.xyz, 1.0f) * (sight.shown * coverage);
}

// Lamps fade before the edge of the view, so that the glow of one that leaves it goes little by little. position is in
// texels.
float BloomInView(float2 position, BloomConstants u) {
    const float2 size = (u.bounds.zw + 0.5f - u.scene.xy) / u.lamps.x;
    const float2 inside = min(position, size - position);
    return saturate(min(inside.x, inside.y) / kBloomBorder);
}

// Pixels from a texel at the edge of a lamp to where it shows the lamp and nothing beside it.
float BloomInward(BloomLamp lamp) {
    return max(lamp.edge.w - lamp.edge.x, 0.0f);
}

// Where a read of the scene lies, in pixels of the scene. position is the middle of a texel. In a narrow lamp only the
// pixel under the place shows nothing beside it, so there all reads take that one.
float2 BloomScenePlace(float2 position, int2 read, BloomLamp lamp, BloomConstants u) {
    const float evenness = saturate((lamp.edge.w - 1.0f) / (kBloomInsideTexel * u.lamps.x));
    const float2 middle = position * u.lamps.x + lamp.edge.yz * BloomInward(lamp);
    const float2 place = middle + (float2(read) * 2.0f - 1.0f) * (kBloomReadSpread * u.lamps.x);
    const float2 pixel = floor(middle) + 0.5f;
    return clamp(u.scene.xy + lerp(pixel, place, evenness), u.bounds.xy, u.bounds.zw);
}

// 1 / the smallest depth at which a surface does not hide the lamp.
float BloomNearestShown(BloomLamp lamp) {
    const float inverse = lamp.plane.x + lamp.plane.y * BloomInward(lamp);
    return inverse + lamp.plane.z + kBloomDepthTolerance * inverse * inverse;
}

// The samples of a pixel whose depth a read looks at: the first and their number. Deep inside a lamp each read takes
// another one: the depths cost the most, and only something small before the lamp could show the difference.
int2 BloomSamples(int2 read, BloomLamp lamp, BloomConstants u) {
    const int samples = int(u.lamps.y);
    const int own = (read.y * kBloomReads + read.x) & (samples - 1);
    return lamp.edge.x >= kBloomDeep * u.lamps.x ? int2(own, 1) : int2(0, samples);
}

bool BloomIsShown(float depth, float nearestShown, BloomConstants u) {
    return SmokeEyeDepth(depth, u.depthRange) * nearestShown >= 1.0f;
}

float BloomDepth(BloomLamp lamp) {
    return 1.0f / max(lamp.plane.x + lamp.plane.y * BloomInward(lamp), 1.0f / kBloomFarthest);
}

// What hid a lamp in the first step still does. found is what that step saw of the lamps there.
bool BloomCanShow(BloomLamp lamp, float4 found) {
    return BloomIsLate(lamp) || found.w > 0.0f;
}

// How much of a lamp shows through what was drawn over it without a depth. Light on top of a lamp changes nothing.
float BloomClear(float3 early, float3 finished) {
    const float share = BloomStrongest(finished) / max(BloomStrongest(early), kBloomLeast);
    return saturate((share - kBloomCoveredShare) / kBloomClearRange);
}

// The share of the glow that smoke leaves. It ends gently: the glow of a little light is steep.
float BloomThroughSmoke(float through) {
    const float share = saturate((through - kBloomSmokedShare) / (1.0f - kBloomSmokedShare));
    return share * share * share;
}

// The light that a lamp of this color in the scene gives. Its fog does not glow.
float3 BloomLight(float3 color, SmokeHaze haze) {
    const float3 behind = max(color - haze.color / kFogWhite * (1.0f - haze.share), 0.0f);
    const float3 own = min(behind / max(haze.share, kBloomThickHaze), 1.0f);
    const float share = saturate((dot(own, kBloomBrightness) - kBloomLampStart) / kBloomLampRange);
    return haze.share > kBloomThickHaze ? min(behind, 1.0f) * share : float3(0.0f, 0.0f, 0.0f);
}

// Smaller and larger pictures -----------------------------------------------------------------------------------------

// The share of a filtered read at a place, in texels, that lies in the picture. Outside it is black, so a lamp that
// leaves the view takes its glow along evenly.
float BloomInside(float2 place, float2 size) {
    const float2 inside = saturate(place + 0.5f) * saturate(size - place + 0.5f);
    return inside.x * inside.y;
}

// Four filtered reads that enlarge a small picture without corners: a cubic B-spline.
struct BloomReads {
    float2 first;  // Place of the upper left read, in texels
    float2 last;   // Place of the lower right one
    float2 weight; // Share of the last column and of the last row
};

BloomReads BloomSmoothReads(float2 place) {
    const float2 position = place - 0.5f;
    const float2 texelBefore = floor(position);
    const float2 behind = position - texelBefore;
    const float2 ahead = 1.0f - behind;
    // Of the four texels in a row.
    const float2 weight0 = ahead * ahead * ahead / 6.0f;
    const float2 weight1 = (4.0f + behind * behind * (3.0f * behind - 6.0f)) / 6.0f;
    const float2 weight3 = behind * behind * behind / 6.0f;
    BloomReads reads;
    reads.weight = 1.0f - weight0 - weight1;
    reads.first = texelBefore - 0.5f + weight1 / (weight0 + weight1);
    reads.last = texelBefore + 1.5f + weight3 / reads.weight;
    return reads;
}

// Composite -----------------------------------------------------------------------------------------------------------

// light is that of all pictures at a place. The shares of its channels are squared, which keeps the color of the lamp
// as strong as on the lamp itself.
float3 BloomGlow(float3 light, float strength) {
    const float strongest = BloomStrongest(light);
    const float3 shares = light / max(strongest, 1.0e-6f);
    const float glow = kBloomGain * strongest;
    return shares * shares * (strength * glow / (1.0f + glow / kBloomMost));
}

bool BloomShows(float3 glow) {
    return BloomStrongest(glow) >= kBloomLeast;
}

// Hides the steps between two levels of the scene. The noise ends with the glow, so it draws no border itself.
float3 BloomNoisy(float3 glow, float2 pixel) {
    return glow + min(glow, float3(kColorNoise, kColorNoise, kColorNoise)) * ColorNoise(pixel);
}

#endif
