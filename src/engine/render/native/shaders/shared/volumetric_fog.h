// The formulas of volumetric fog. The passes of volumetric_fog.{hlsl,metal} fill a grid that follows the view. The fog
// variants of legacy_fragment, soft_smoke, ambient_occlusion and bloom read it, all of them through
// fog_grid.{hlsli,h}. gpu_session.h mirrors the uniform blocks. A depth is the distance along the view direction, in
// units. Colours run from 0 to 255, light grids and percentages from 0 to 1.
#ifndef CSE_SHADER_VOLUMETRIC_FOG_H
#define CSE_SHADER_VOLUMETRIC_FOG_H

#include "shader_language.h"
#include "legacy_shading.h"

// The second uniform block of the fog variants, the same for a whole view.
struct FogSurfaceConstants {
    float4 viewport; // Left, top in pixels from the upper left corner of the scene, 1/width, 1/height
    float4 sky;      // 1 for free fog and 0 for matched, 1 - exp(-(3000*density)^2), sky_color, sky_brightness
    float4 rise;     // z of the view direction, z of right*tan(half width), z of up*tan(half height), unused
    float4 spread;   // Tangent of half the width and of half the height, unused, unused
};

// The uniform block of all passes that fill the grid, and the third one of everything that reads it at a depth.
struct FogFillConstants {
    float4 eye;       // w = 1 for free fog and 0 for matched
    float4 forward;   // w = q, how far matched fog follows the light: min(light, 255/max(r, g, b) - 1), at least 0
    float4 right;     // Times the tangent of half the width; w = tint of matched fog
    float4 up;        // Times the tangent of half the height; w = M, the soft limit of free fog
    float4 toSun;     // Has length 1; w = strength of the sun in free fog
    float4 color;     // The server's colour; w = density
    float4 warm;      // Colour of the sun side, as bright as the server's colour
    float4 cool;      // Colour of the shade side, as bright as the server's colour
    float4 height;    // Base, falloff, 1/falloff or 0 for falloff 0, unused
    float4 sunOrigin; // Corner of the first cube of the sun grid
    float4 sunScale;  // 1/(edge of a cube * number of cubes) for each axis
    float4 skyOrigin; // The same for the sky grid
    float4 skyScale;
    float4 tiles;     // Columns and rows of the view grid, tiles in a row of an atlas, steps in each layer
};

// Layers 0 to 63 hold the sums of a FogAmount up to the depths of FogSliceDepth. The last one holds the finished fog in
// front of the sky, see FogStored. An atlas has one tile for each layer.
CSE_CONSTANT float kFogGridDepth = 4096.0f;
CSE_CONSTANT float kFogNearestSky = 0.5f;
CSE_CONSTANT int kFogSlices = 64;
CSE_CONSTANT int kFogSkyLayer = 64;
CSE_CONSTANT float kFogLastSlice = 63.0f;
CSE_CONSTANT float kFogLayers = 65.0f;
// The layers are added up in two passes, first within blocks and then across them. In one pass the last layers would
// have to read all others. kFogSkyLayer has to be a multiple of the size of a block, which makes the layer of the sky a
// block of its own.
CSE_CONSTANT int kFogBlock = 8;

// The target of the sky's depth is cleared to this, the largest value of a half float. It stays where a view shows no
// surface of the sky.
CSE_CONSTANT float kFogNoSky = 65504.0f;

CSE_CONSTANT float kFogWhite = 255.0f;
CSE_CONSTANT float3 kFogBrightness = float3(0.299f, 0.587f, 0.114f);

// Matched fog.
CSE_CONSTANT float kFogMatchedForwardness = 0.5f;
CSE_CONSTANT float2 kFogMatchedPhase = float2(0.8f, 1.5f); // Lowest and highest
CSE_CONSTANT float2 kFogMatchedExposure = float2(0.7f, 0.3f); // Of the sun and of the sky
CSE_CONSTANT float kFogLargestOffset = 48.0f;
CSE_CONSTANT float kFogSmallestAmount = 0.000001f;
CSE_CONSTANT float kFogSkyFade = 0.22f;

// Free fog.
CSE_CONSTANT float kFogFreeForwardness = 0.6f;
CSE_CONSTANT float kFogFreeLargestPhase = 4.0f;
CSE_CONSTANT float2 kFogFreeAmbient = float2(0.05f, 0.3f); // Everywhere, and under the open sky
CSE_CONSTANT float kFogClosedThickness = 1.0f;
CSE_CONSTANT float kFogClosedRise = 0.001f;

CSE_CONSTANT float kFogSmallestBrightness = 0.0001f;
CSE_CONSTANT float kFogSmallestChange = 0.0001f;

// Shared --------------------------------------------------------------------------------------------------------------

float FogBrightness(float3 color) {
    return dot(color, kFogBrightness);
}

// The largest share of a change, at most all of it, that keeps every channel between two limits.
float FogLargestShare(float3 start, float3 change, float3 low, float3 high) {
    const float3 size = abs(change);
    const float3 room = lerp(start - low, high - start, step(float3(0.0f, 0.0f, 0.0f), change));
    const float3 smallest = float3(kFogSmallestChange, kFogSmallestChange, kFogSmallestChange);
    const float3 shares = lerp(float3(1.0f, 1.0f, 1.0f), room / max(size, smallest), step(smallest, size));
    return saturate(min(shares.x, min(shares.y, shares.z)));
}

// Where a slice ends. The first one is empty, so the sum in front of a depth always exists.
float FogSliceDepth(int slice) {
    const float place = float(slice) / kFogLastSlice;
    return kFogGridDepth * place * place;
}

// Laying the fog over the scene ---------------------------------------------------------------------------------------

// From 0 to 1, to the right and down.
float2 FogViewPlace(float2 pixel, float4 viewport) {
    return (pixel - viewport.xy) * viewport.zw;
}

// In the grid, at the middle of a layer, so that filtering never mixes two layers.
float3 FogLayerPlace(float2 place, int layer) {
    return float3(place, (float(layer) + 0.5f) / kFogLayers);
}

float3 FogSkyPlace(float2 pixel, FogSurfaceConstants constants) {
    return FogLayerPlace(FogViewPlace(pixel, constants.viewport), kFogSkyLayer);
}

// Lays the fog over a surface. haze comes from FogBeforeDepth; the others are members of LegacyFragmentConstants.
// The alpha of the fog color scales what the fog adds, so additive draws with 0 there only lose light.
float4 FogOverSurface(float4 color, float eyeDepth, float4 haze, float4 fogColor, float4 fog, float4 fogAlpha,
    FogSurfaceConstants constants) {
    const float3 added = haze.rgb / kFogWhite * fogColor.a;
    float4 result = color;
    if (constants.sky.x != 0.0f) {
        result.rgb = saturate(color.rgb * haze.a + added);
    } else {
        // How much of the surface shows is the same instruction as without a grid.
        result = LegacyFog(color, eyeDepth, float4(added, fogColor.a), fog, fogAlpha);
    }
    return result;
}

// z of the direction from the eye through a pixel, for a direction with length 1.
float FogRise(float2 pixel, FogSurfaceConstants constants) {
    const float2 place = FogViewPlace(pixel, constants.viewport) * 2.0f - 1.0f;
    const float2 across = place * constants.spread.xy;
    return (constants.rise.x + constants.rise.y * place.x - constants.rise.z * place.y) /
        sqrt(1.0f + dot(across, across));
}

// The sky keeps its contrast: matched fog moves its brightness and its color by shares of their own.
float3 FogMatchedSky(float3 sky, float3 haze, float rise, float4 constants) {
    const float amount = constants.y * exp(-max(rise, 0.0f) / kFogSkyFade);
    const float skyBrightness = FogBrightness(sky);
    const float hazeBrightness = FogBrightness(haze);
    const float brightness = skyBrightness + constants.w * amount * (hazeBrightness - skyBrightness);
    const float colorShare = constants.z * amount;
    // Black fog has no color to give.
    const float hazeShare = saturate(skyBrightness / max(hazeBrightness, kFogSmallestBrightness)) * colorShare *
        step(kFogSmallestBrightness, hazeBrightness);
    const float3 grey = float3(brightness, brightness, brightness);
    const float3 offset = (sky - skyBrightness) * (1.0f - colorShare) + (haze - hazeBrightness) * hazeShare;
    return grey + offset * FogLargestShare(grey, offset, float3(0.0f, 0.0f, 0.0f),
        float3(kFogWhite, kFogWhite, kFogWhite));
}

// Lays the fog over the sky. haze is the grid at FogSkyPlace, rise comes from FogRise.
float4 FogOverSky(float4 color, float4 haze, float rise, FogSurfaceConstants constants) {
    const float3 sky = color.rgb * kFogWhite;
    float3 result;
    if (constants.sky.x != 0.0f) {
        result = haze.rgb + sky * haze.a * (1.0f - haze.rgb / kFogWhite);
    } else {
        result = FogMatchedSky(sky, haze.rgb, rise, constants.sky);
    }
    return float4(saturate(result / kFogWhite), color.a);
}

// Filling the grid ----------------------------------------------------------------------------------------------------

// Fog between two depths of a ray: the light that it sends to the eye, and the share of the light that it takes away.
// Matched fog counts both from the eye on, free fog from the first of the two depths on.
struct FogAmount {
    float3 light;
    float taken;
};

FogAmount FogNone() {
    FogAmount amount;
    amount.light = float3(0.0f, 0.0f, 0.0f);
    amount.taken = 0.0f;
    return amount;
}

FogAmount FogBehind(FogAmount front, FogAmount behind, FogFillConstants constants) {
    const float left = constants.eye.w != 0.0f ? 1.0f - front.taken : 1.0f;
    FogAmount amount;
    amount.light = front.light + left * behind.light;
    amount.taken = front.taken + left * behind.taken;
    return amount;
}

// 1 - exp(-thickness), also exact for the thin slices near the eye.
float FogTaken(float thickness) {
    const float kThin = 0.01f;
    const float series = thickness * (1.0f - thickness * (0.5f - thickness / 6.0f));
    return thickness < kThin ? series : 1.0f - exp(-thickness);
}

int FogLayer(uint2 texel, FogFillConstants constants) {
    const uint2 tile = texel / uint2(constants.tiles.xy);
    return int(tile.y * uint(constants.tiles.z) + tile.x);
}

int2 FogCell(uint2 texel, FogFillConstants constants) {
    return int2(texel % uint2(constants.tiles.xy));
}

int2 FogTexel(int2 cell, int layer, FogFillConstants constants) {
    const uint across = uint(constants.tiles.z);
    const uint2 tile = uint2(uint(layer) % across, uint(layer) / across);
    return cell + int2(tile) * int2(constants.tiles.xy);
}

// Through a place of the view, as FogViewPlace gives it. One unit long along the view direction.
float3 FogRayThrough(float2 place, FogFillConstants constants) {
    const float2 across = place * 2.0f - 1.0f;
    return constants.forward.xyz + constants.right.xyz * across.x - constants.up.xyz * across.y;
}

// Through the middle of a cell.
float3 FogRay(int2 cell, FogFillConstants constants) {
    return FogRayThrough((float2(cell) + 0.5f) / constants.tiles.xy, constants);
}

// In the light grids of the map, for a place on a ray.
float3 FogSunPlace(float3 ray, float depth, FogFillConstants constants) {
    return (constants.eye.xyz + ray * depth - constants.sunOrigin.xyz) * constants.sunScale.xyz;
}

float3 FogOpenSkyPlace(float3 ray, float depth, FogFillConstants constants) {
    return (constants.eye.xyz + ray * depth - constants.skyOrigin.xyz) * constants.skyScale.xyz;
}

float FogScattering(float toward, float forwardness) {
    const float squared = forwardness * forwardness;
    const float ratio = (1.0f + squared) / (1.0f + squared - 2.0f * forwardness * toward);
    return ratio * sqrt(ratio);
}

// How much of the sun's light the fog sends along the ray to the eye.
float FogPhase(float3 ray, FogFillConstants constants) {
    const float toward = dot(ray, constants.toSun.xyz) / length(ray);
    const float free = min(FogScattering(toward, kFogFreeForwardness), kFogFreeLargestPhase);
    const float matched = clamp(FogScattering(toward, kFogMatchedForwardness), kFogMatchedPhase.x,
        kFogMatchedPhase.y) / kFogMatchedPhase.y;
    return constants.eye.w != 0.0f ? free : matched;
}

float3 FogMatchedLight(float sun, float sky, float phase, FogFillConstants constants) {
    const float3 base = constants.color.rgb;
    const float range = constants.forward.w;
    const float tint = constants.right.w;
    const float lit = sun * phase;
    const float brightness = 1.0f - range +
        2.0f * range * (kFogMatchedExposure.x * lit + kFogMatchedExposure.y * sky);
    const float3 offset = brightness * tint * (lit * (constants.warm.rgb - base) +
        sky * (1.0f - lit) * (constants.cool.rgb - base));
    const float3 start = base * brightness;
    const float3 low = max(base - kFogLargestOffset, float3(0.0f, 0.0f, 0.0f));
    const float3 high = min(base + kFogLargestOffset, float3(kFogWhite, kFogWhite, kFogWhite));
    return start + offset * FogLargestShare(start, offset, low, high);
}

float3 FogFreeLight(float sun, float sky, float phase, FogFillConstants constants) {
    return constants.cool.rgb * (kFogFreeAmbient.x + kFogFreeAmbient.y * sky) +
        constants.warm.rgb * (constants.toSun.w * sun * phase);
}

float3 FogLightAt(float sun, float sky, float phase, FogFillConstants constants) {
    float3 light;
    if (constants.eye.w != 0.0f) {
        light = FogFreeLight(sun, sky, phase, constants);
    } else {
        light = FogMatchedLight(sun, sky, phase, constants);
    }
    return light;
}

// The fog between two depths, with the light at the middle.
FogAmount FogStep(float3 ray, float from, float to, float3 light, FogFillConstants constants) {
    const float density = constants.color.w;
    FogAmount amount;
    if (constants.eye.w != 0.0f) {
        const float height = constants.eye.z + ray.z * 0.5f * (from + to) - constants.height.x;
        const float thinned = density * exp(-max(height, 0.0f) * constants.height.z);
        amount.taken = FogTaken(thinned * (to - from) * length(ray));
    } else {
        const float squared = density * density;
        amount.taken = exp(-squared * from * from) * FogTaken(squared * (to - from) * (to + from));
    }
    amount.light = light * amount.taken;
    return amount;
}

// Where the ray of a cell ends. nearest is the smallest depth of its neighbours: a cell without a surface of the sky
// belongs to the picture's edge between sky and wall, where a pixel can still show the sky.
float FogSkyEnd(float depth, float nearest) {
    return clamp(depth >= kFogNoSky ? nearest : depth, kFogNearestSky, kFogGridDepth);
}

// The first layer of the block that a layer belongs to. The compiler for Direct3D refuses to divide signed numbers.
int FogBlockStart(int layer) {
    return int(uint(layer) / uint(kFogBlock)) * kFogBlock;
}

// The number of whole slices in front of the sky.
int FogSlicesBefore(float skyDepth) {
    return min(int(sqrt(skyDepth / kFogGridDepth) * kFogLastSlice) + 1, kFogSlices);
}

// First and last depth of a layer. The one of the sky starts where the whole slices end.
float2 FogLayerRange(int layer, float skyDepth) {
    const bool sky = layer == kFogSkyLayer;
    const int slice = sky ? FogSlicesBefore(skyDepth) : layer;
    const float start = slice == 0 ? 0.0f : FogSliceDepth(slice - 1);
    return float2(start, sky ? max(skyDepth, start) : FogSliceDepth(slice));
}

// The air behind the surface of the sky, all of it in the sun and under the open sky, behind the fog in front of it.
FogAmount FogWithClosedEnd(FogAmount front, float3 ray, float skyDepth, float phase, FogFillConstants constants) {
    const float kSmallestLeft = 0.000001f;
    const float rise = ray.z / length(ray);
    const float falloff = constants.height.y;
    const float height = constants.eye.z + ray.z * skyDepth - constants.height.x;
    const float column = height > 0.0f ? falloff * exp(-height * constants.height.z) : falloff - height;
    const bool open = rise < kFogClosedRise || falloff == 0.0f;
    const float thickness = open ? kFogClosedThickness :
        constants.color.w * column / max(rise, kFogClosedRise);
    const float inFront = -log(max(1.0f - front.taken, kSmallestLeft));
    FogAmount behind;
    behind.taken = FogTaken(min(thickness, max(kFogClosedThickness - inFront, 0.0f)));
    behind.light = FogFreeLight(1.0f, 1.0f, phase, constants) * behind.taken;
    return FogBehind(front, behind, constants);
}

// The finished fog of a sum from the eye on. Matched fog: its color in front of a surface. Free fog: the light it adds,
// below the soft limit, and the share of the light behind it that is left.
float4 FogStored(FogAmount amount, FogFillConstants constants) {
    float4 stored;
    if (constants.eye.w != 0.0f) {
        const float brightness = FogBrightness(amount.light);
        const float limit = constants.up.w;
        const float share = limit * (1.0f - exp(-brightness / limit)) / max(brightness, kFogSmallestBrightness);
        stored = float4(min(amount.light * share, float3(kFogWhite, kFogWhite, kFogWhite)), 1.0f - amount.taken);
    } else {
        stored = float4(amount.light / max(amount.taken, kFogSmallestAmount), 1.0f);
    }
    return stored;
}

// Reading the grid at a depth -----------------------------------------------------------------------------------------

// The way from the end of the last whole slice in front of a depth to that depth. Whoever reads the grid adds its fog
// to the sum of the whole slices. Mixing in the slice behind would show light from behind a surface on it, and more or
// less of that as the slices move with the eye.
struct FogRest {
    float3 ray; // From FogRayThrough
    int slice;
    float from;
    float to;
};

FogRest FogRestBefore(float2 place, float depth, FogFillConstants constants) {
    FogRest rest;
    rest.ray = FogRayThrough(place, constants);
    rest.to = clamp(depth, 0.0f, kFogGridDepth);
    rest.slice = int(sqrt(rest.to / kFogGridDepth) * kFogLastSlice);
    rest.from = min(FogSliceDepth(rest.slice), rest.to);
    return rest;
}

// A place on that way, from 0 to 1.
float FogRestDepth(FogRest rest, float share) {
    return rest.from + share * (rest.to - rest.from);
}

// Where on that way the light is read. That of the sun has edges and is read twice, a quarter from both ends; that of
// the sky is read in the middle.
CSE_CONSTANT float2 kFogRestSun = float2(0.25f, 0.75f);
CSE_CONSTANT float kFogRestSky = 0.5f;

// The finished fog in front of the depth of a rest: the sum of the whole slices and the way behind them. sum is the
// grid at the slice of the rest, sun and sky are the light grids at the places above.
float4 FogBeforeDepth(float4 sum, float2 sun, float sky, FogRest rest, FogFillConstants constants) {
    FogAmount front;
    front.light = sum.rgb;
    front.taken = sum.a;
    const float3 light = FogLightAt(0.5f * (sun.x + sun.y), sky, FogPhase(rest.ray, constants), constants);
    const FogAmount behind = FogStep(rest.ray, rest.from, rest.to, light, constants);
    return FogStored(FogBehind(front, behind, constants), constants);
}

#endif
