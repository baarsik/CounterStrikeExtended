// The formulas of ambient occlusion: soft shade where walls, floors and crates meet. ambient_occlusion_renderer.cpp
// runs the passes and writes OcclusionConstants. A depth here is the distance along the view direction, in units. Three
// small pictures hold the depth, how much of the half sphere over a surface is open nearby, and the same filtered. One
// texel of them covers several pixels, and all of them hold the viewport from their upper left corner on.
#ifndef CSE_SHADER_AMBIENT_OCCLUSION_H
#define CSE_SHADER_AMBIENT_OCCLUSION_H

#include "shader_language.h"
#include "smooth_light.h"
#include "soft_smoke.h"

struct OcclusionConstants {
    float4 viewport;   // x, y, width, height in pixels of the scene
    float4 depthRange; // As in SmokeConstants
    float4 view;       // tan(half the width), tan(half the height), columns and rows of the small pictures
    float4 texel;      // Pixels along the edge of a texel, texels for each unit at depth 1, the farthest reach of the
                       // search in texels, and 1 / x, which is exact because x is a power of two
    float4 shade;      // Share of the hidden light that a pixel loses, the most that it can lose, and the depths where
                       // the shade begins to fade and where it ends
    float4 search;     // The farthest surface that shades in units, what every horizon loses against rounded depths,
                       // and how many units of depth the filter crosses; w is unused
};

CSE_CONSTANT int kOcclusionDirections = 2;
CSE_CONSTANT int kOcclusionStepsHigh = 6;
CSE_CONSTANT int kOcclusionStepsLow = 4;
CSE_CONSTANT float kOcclusionSmallestReach = 1.5f; // Texels. A nearer end of the search finds nothing.
CSE_CONSTANT float kOcclusionPi = 3.14159265f;
CSE_CONSTANT float kOcclusionSmallestLength = 1.0e-5f;

// The search differs between the texels in a pattern of 4x4, and the filter takes the mean of one whole pattern.
CSE_CONSTANT int kOcclusionPatternSide = 4;
CSE_CONSTANT int kOcclusionPatternSize = 16;

// Where between two steps each place in the pattern begins: 1/32 and then on by the golden ratio, without the whole
// part. Counted in whole numbers, so every graphics card gets the same value.
CSE_CONSTANT int kOcclusionStartCount = 65536;
CSE_CONSTANT int kOcclusionGoldenRatio = 40503;
CSE_CONSTANT int kOcclusionFirstStart = 2048;

// The cosine and the sine of index * pi / 32: the first direction of each place in the pattern, then the second one, a
// quarter turn farther. Graphics cards may round cos() and sin() differently, and a step would then read another texel.
// The reference of the tests takes these rows from here.
CSE_CONSTANT float2 kOcclusionDirectionTable[32] = {
    float2(1.0f, 0.0f), float2(0.995184727f, 0.098017140f),
    float2(0.980785280f, 0.195090322f), float2(0.956940336f, 0.290284677f),
    float2(0.923879533f, 0.382683432f), float2(0.881921264f, 0.471396737f),
    float2(0.831469612f, 0.555570233f), float2(0.773010453f, 0.634393284f),
    float2(0.707106781f, 0.707106781f), float2(0.634393284f, 0.773010453f),
    float2(0.555570233f, 0.831469612f), float2(0.471396737f, 0.881921264f),
    float2(0.382683432f, 0.923879533f), float2(0.290284677f, 0.956940336f),
    float2(0.195090322f, 0.980785280f), float2(0.098017140f, 0.995184727f),
    float2(0.0f, 1.0f), float2(-0.098017140f, 0.995184727f),
    float2(-0.195090322f, 0.980785280f), float2(-0.290284677f, 0.956940336f),
    float2(-0.382683432f, 0.923879533f), float2(-0.471396737f, 0.881921264f),
    float2(-0.555570233f, 0.831469612f), float2(-0.634393284f, 0.773010453f),
    float2(-0.707106781f, 0.707106781f), float2(-0.773010453f, 0.634393284f),
    float2(-0.831469612f, 0.555570233f), float2(-0.881921264f, 0.471396737f),
    float2(-0.923879533f, 0.382683432f), float2(-0.956940336f, 0.290284677f),
    float2(-0.980785280f, 0.195090322f), float2(-0.995184727f, 0.098017140f),
};

CSE_CONSTANT int kOcclusionFilterBefore = 2;
CSE_CONSTANT int kOcclusionFilterAfter = 1;
CSE_CONSTANT float kOcclusionSmallestFilterWeight = 1.0e-4f;

// The neighbor after a texel is only chosen if it is closer than the one before by this factor. Behind a post thinner
// than a texel, both can show the same floor equally far away, and the rounding of depths must not choose there.
CSE_CONSTANT float kOcclusionCloser = 1.0f - 1.0f / 1024.0f;

// How the texels around a pixel share it.
CSE_CONSTANT float kOcclusionSmallestShare = 0.001f;
CSE_CONSTANT float kOcclusionSmallestGap = 0.05f;
CSE_CONSTANT float kOcclusionGapScale = 8.0f;

// The samples of a pixel show one surface if their depths differ by no more: units, and share of the nearest depth.
CSE_CONSTANT float2 kOcclusionTogether = float2(1.0f, 0.02f);
CSE_CONSTANT float kOcclusionUnshaded = 1.0f - 1.0f / 1024.0f; // A pixel with more of its light stays as it is.
CSE_CONSTANT float kOcclusionLevel = 1.0f / 255.0f;

// Surfaces ------------------------------------------------------------------------------------------------------------

// Where the depth of a texel puts its surface, seen from the eye: x to the right, y up, z along the view. The depth
// belongs to a sample up to half a pixel from this place. That moves all places by one linear rule, so planes stay
// planes.
float3 OcclusionPlace(int2 texel, float depth, OcclusionConstants u) {
    const float2 across = (float2(texel) * u.texel.x + 0.5f) / u.viewport.zw * 2.0f - 1.0f;
    return float3(across.x * u.view.x, -across.y * u.view.y, 1.0f) * depth;
}

// Which neighbor of a texel on one axis lies more likely on the same surface: 1 for the one after it, -1 for the one
// before. Along a plane 1/depth changes evenly, and both give the same slope.
int OcclusionSide(float before, float depth, float after, int index, int count) {
    const float inverse = 1.0f / depth;
    const bool closer = abs(1.0f / after - inverse) < kOcclusionCloser * abs(1.0f / before - inverse);
    return index == 0 || (index < count - 1 && closer) ? 1 : -1;
}

struct OcclusionSurface {
    float3 place;
    float3 toEye;
    float3 normal;
    float reach;  // Of the search, in texels
    float radius; // The same in units
};

// around holds the depths to the left, to the right, above and below. At the border of the picture they repeat the
// texel's own.
OcclusionSurface OcclusionSurfaceAt(int2 texel, float depth, float4 around, OcclusionConstants u) {
    OcclusionSurface surface;
    const int2 size = int2(u.view.zw);
    const int sideX = OcclusionSide(around.x, depth, around.y, texel.x, size.x);
    const int sideY = OcclusionSide(around.z, depth, around.w, texel.y, size.y);
    surface.place = OcclusionPlace(texel, depth, u);
    surface.toEye = -normalize(surface.place);
    const float3 across = OcclusionPlace(texel + int2(sideX, 0), sideX > 0 ? around.y : around.x, u) - surface.place;
    const float3 along = OcclusionPlace(texel + int2(0, sideY), sideY > 0 ? around.w : around.z, u) - surface.place;
    const float3 normal = normalize(cross(across, along));
    surface.normal = dot(normal, surface.toEye) < 0.0f ? -normal : normal;
    surface.reach = min(u.search.x * u.texel.y / depth, u.texel.z);
    surface.radius = min(u.search.x, surface.reach * depth / u.texel.y);
    return surface;
}

// Search --------------------------------------------------------------------------------------------------------------

// The usual fit of the arc cosine.
float OcclusionAcos(float value) {
    const float size = min(abs(value), 1.0f);
    const float angle = (-0.156583f * size + 1.5707963f) * sqrt(1.0f - size);
    return value < 0.0f ? kOcclusionPi - angle : angle;
}

// The place of a texel in the pattern, which chooses its directions.
int OcclusionPattern(int2 texel) {
    const int side = kOcclusionPatternSide;
    return ((texel.x + texel.y) & (side - 1)) * side + (texel.x & (side - 1));
}

// Where between two steps the search begins, from 0 to 1.
float OcclusionStart(int pattern) {
    const int count = (pattern * kOcclusionGoldenRatio + kOcclusionFirstStart) & (kOcclusionStartCount - 1);
    return float(count) * (1.0f / float(kOcclusionStartCount));
}

// The plane through the eye and a direction on the screen. The first of each pair of numbers belongs to the side of the
// direction, the second to the opposite one.
struct OcclusionSlice {
    float2 direction; // On the screen, where y points down
    float shareOfNormal; // Length of the part of the normal that lies in the slice
    float cosTilt;       // Of the angle between that part and the line to the eye
    float sinTilt;
    float2 lowest; // Cosines of the horizons that an open surface has
};

OcclusionSlice OcclusionSliceAt(OcclusionSurface surface, int index, int pattern) {
    OcclusionSlice slice;
    slice.direction = kOcclusionDirectionTable[index * kOcclusionPatternSize + pattern];
    const float3 along = float3(slice.direction.x, -slice.direction.y, 0.0f);
    const float3 across = along - surface.toEye * dot(along, surface.toEye);
    const float3 axis = normalize(cross(across, surface.toEye));
    const float3 inSlice = surface.normal - axis * dot(surface.normal, axis);
    slice.shareOfNormal = max(length(inSlice), kOcclusionSmallestLength);
    slice.cosTilt = saturate(dot(inSlice, surface.toEye) / slice.shareOfNormal);
    const float sine = sqrt(1.0f - slice.cosTilt * slice.cosTilt);
    slice.sinTilt = dot(across, inSlice) < 0.0f ? -sine : sine;
    slice.lowest = float2(-slice.sinTilt, slice.sinTilt);
    return slice;
}

// From the texel to the one that a step reads, on the side of the direction. The steps lie closer together near the
// texel, and each is at least one texel farther away than the one before. All texels close to the eye share one reach,
// so a step that lands near half a texel there could look different on another graphics card in a large part of the
// picture. The starts keep such steps away from halves at the usual heights of a view, which the tests check.
int2 OcclusionStep(OcclusionSlice slice, float reach, int index, int steps, float start) {
    const float part = (float(index) + start) * (1.0f / float(steps));
    const float distance = max(reach * part * part, 1.0f + float(index));
    return int2(floor(slice.direction * distance + 0.5f));
}

// The horizon after a sample at a place. A sample is a whole texel and can lie beside the slice, so its height over the
// surface counts, as an angle from the lowest horizon: a sample on the same flat surface hides nothing. Samples in the
// farther half of the radius count less and less.
float OcclusionHorizon(float before, float lowest, float3 place, OcclusionSurface surface, OcclusionSlice slice,
    float bias) {
    const float3 toSample = place - surface.place;
    const float distance = length(toSample);
    const float weight = saturate(2.0f * (1.0f - distance / surface.radius));
    const float rise = saturate(dot(toSample, surface.normal) / (distance * slice.shareOfNormal));
    const float cosine = lowest * sqrt(1.0f - rise * rise) + slice.cosTilt * rise - bias;
    return max(before, lerp(lowest, cosine, weight));
}

// The integral over the open angle up to a horizon, weighted by the cosine to the normal: with the angle a of the
// horizon and the tilt t, 2a * sin(t) - cos(2a - t). side is 1 or -1, the sign of a.
float OcclusionOpen(float horizon, float side, OcclusionSlice slice) {
    const float sine = sqrt(saturate(1.0f - horizon * horizon));
    return 2.0f * side * (OcclusionAcos(horizon) - horizon * sine) * slice.sinTilt -
        (2.0f * horizon * horizon - 1.0f) * slice.cosTilt;
}

// What one side of a slice loses below its horizon. An open one loses exactly nothing.
float OcclusionLostSide(float horizon, float lowest, float side, OcclusionSlice slice) {
    const float lost = OcclusionOpen(lowest, side, slice) - OcclusionOpen(horizon, side, slice);
    return horizon > lowest ? max(lost, 0.0f) : 0.0f;
}

float OcclusionLost(float2 horizons, OcclusionSlice slice) {
    return slice.shareOfNormal * 0.25f * (OcclusionLostSide(horizons.x, slice.lowest.x, 1.0f, slice) +
        OcclusionLostSide(horizons.y, slice.lowest.y, -1.0f, slice));
}

// Filter --------------------------------------------------------------------------------------------------------------

// The change of 1/depth from a texel to the next one on each axis. around is as above.
float2 OcclusionSlope(int2 texel, float depth, float4 around, OcclusionConstants u) {
    const int2 size = int2(u.view.zw);
    const int sideX = OcclusionSide(around.x, depth, around.y, texel.x, size.x);
    const int sideY = OcclusionSide(around.z, depth, around.w, texel.y, size.y);
    const float inverse = 1.0f / depth;
    return float2(float(sideX) * (1.0f / (sideX > 0 ? around.y : around.x) - inverse),
        float(sideY) * (1.0f / (sideY > 0 ? around.w : around.z) - inverse));
}

// A texel counts less the farther its depth is from the plane through the middle one.
float OcclusionFilterWeight(int2 offset, float other, float depth, float2 slope, float tolerance) {
    const float off = abs(1.0f / other - 1.0f / depth - dot(slope, float2(offset)));
    return saturate(1.0f - off * depth * depth / tolerance) + kOcclusionSmallestFilterWeight;
}

// Composite -----------------------------------------------------------------------------------------------------------

// place counts pixels from the corner of the viewport, with the middle of a pixel at 0.5. The four texels around it
// begin at the whole part of the result. A division may round to just below a whole number, the product is exact.
float2 OcclusionTexelPlace(float2 place, OcclusionConstants u) {
    return (place - 0.5f) * u.texel.w;
}

// corner is 0 or 1 on each axis, part the place between the four texels.
float OcclusionCornerWeight(float2 part, int2 corner, float texelDepth, float depth) {
    const float2 shares = lerp(1.0f - part, part, float2(corner));
    return (shares.x * shares.y + kOcclusionSmallestShare) /
        (kOcclusionSmallestGap + abs(texelDepth - depth) * kOcclusionGapScale / depth);
}

// What the shade leaves of a pixel at a depth.
float OcclusionShade(float visibility, float depth, OcclusionConstants u) {
    const float fade = saturate((u.shade.w - depth) / (u.shade.w - u.shade.z));
    return 1.0f - min(u.shade.x * (1.0f - visibility), u.shade.y) * fade;
}

bool OcclusionIsTogether(float4 depths) {
    const float nearest = min(min(depths.x, depths.y), min(depths.z, depths.w));
    const float farthest = max(max(depths.x, depths.y), max(depths.z, depths.w));
    return farthest - nearest <= kOcclusionTogether.x + kOcclusionTogether.y * nearest;
}

// The light of the fog in front of a surface is already in the pixel, and the shade of the surface must not darken it.
// This much of it goes back to where a share of the scene stays. In shares of white.
float3 OcclusionFogLight(float shade, SmokeHaze haze) {
    return haze.color * ((1.0f - shade) * (1.0f - haze.share) / kFogWhite);
}

// Where the samples of a pixel show different surfaces, the mean of their light can be more than the shade takes from
// the mean of their colors. No pixel gets that part, because shade brightens nothing.
float3 OcclusionLightToAdd(float3 light, float shade, float3 scene) {
    return min(light, (1.0f - shade) * scene);
}

// The target rounds the shaded color a second time, which the noise in the color itself does not hide. This noise moves
// the brightest channel of the pixel by less than half a level and never brightens it. pixel is the middle of the pixel
// in the scene.
float OcclusionNoisyShade(float shade, float3 scene, float2 pixel) {
    const float brightest = max(max(scene.x, max(scene.y, scene.z)), kOcclusionLevel);
    return min(shade + kColorNoise * ColorNoise(pixel) / brightest, 1.0f);
}

#endif
