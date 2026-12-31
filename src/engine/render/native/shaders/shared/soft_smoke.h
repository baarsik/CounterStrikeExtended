// The formulas of soft smoke. soft_smoke_renderer.cpp runs the passes and writes SmokeConstants; soft_smoke_shape.h
// describes the four texels of each puff. A depth here is the distance along the view direction, in units; L and all
// other distances run along the ray.
#ifndef CSE_SHADER_SOFT_SMOKE_H
#define CSE_SHADER_SOFT_SMOKE_H

#include "shader_language.h"
#include "volumetric_fog.h"

struct SmokeConstants {
    float4 forward;     // View direction; w = scene pixels along the edge of a smoke texel
    float4 right;       // Right and up reach to the edge of the viewport one unit away; w = samples per pixel
    float4 up;
    float4 noiseOrigin; // The eye in the noise, in whole tiles
    float4 viewport;    // x, y, width, height in pixels of the scene
    float4 depthRange;  // Stored depth of the near plane, 1/(far - near stored depth), near plane, far plane
    float4 texels;      // Columns and rows in use of the small target that the pass reads, edge of a smoke texel in
                        // units for each unit of depth, and which sample of a pixel the draw covers
    float4 tiles;       // Columns, rows, words for each tile, pixels along the edge of a tile
    float4 limits;      // When the composite trusts the smoke texels, see TexelLimits: unknown, spread, shading, gap
};

// The second uniform block of the fog variants.
struct SmokeFogConstants {
    float4 color;    // The color of the fog, 0 to 255; w = density. Flat fog has the same everywhere.
    float4 viewport; // Where the grid of the view lies in the scene, as in FogSurfaceConstants
    float4 kind;     // One of the three below; the others are unused
};

// SmokeFogKind of soft_smoke_renderer.h.
CSE_CONSTANT float kSmokeFlatFog = 1.0f;
CSE_CONSTANT float kSmokeMatchedFog = 2.0f;
CSE_CONSTANT float kSmokeFreeFog = 3.0f;

// The usual number of samples has shaders of its own, because a loop over a number that the compiler knows reads them
// much faster.
CSE_CONSTANT int kSmokeUsualSamples = 4;

CSE_CONSTANT float kSmokePi = 3.14159265f;
CSE_CONSTANT float kSmokeByteMaximum = 255.0f;
CSE_CONSTANT uint kSmokeBitsPerWord = 32u;

// Lists and puffs lie in textures with these widths, which soft_smoke_renderer.cpp repeats.
CSE_CONSTANT uint kSmokeWordsPerRow = 1024u;
CSE_CONSTANT uint kSmokePuffsPerRow = 64u;
CSE_CONSTANT uint kSmokeTexelsPerPuff = 4u;

// Shape of a puff.
CSE_CONSTANT float kSmokeNearPlane = 4.0f;
CSE_CONSTANT float kSmokeMinimumTransmission = 1.0f / 1024.0f;
CSE_CONSTANT float kSmokeThicknessPerDistance = 0.16f;
CSE_CONSTANT float kSmokeMinimumThickness = 16.0f;
CSE_CONSTANT float kSmokeMaximumThickness = 48.0f;
CSE_CONSTANT float kSmokeShift = 0.3f;

// Visible front and folds.
CSE_CONSTANT float kSmokeFrontCentre = 1.02f;
CSE_CONSTANT float kSmokeFrontFalloff = 0.5f;
CSE_CONSTANT float kSmokeFrontDepth = 0.6f;
CSE_CONSTANT float kSmokeFrontFade = 1.0f / 100.0f;
CSE_CONSTANT float kSmokeNoFront = -1.0f;
CSE_CONSTANT int kSmokeNoiseSteps = 8;
CSE_CONSTANT float kSmokeNoiseStep = 8.0f;
CSE_CONSTANT float kSmokeNoiseNearest = 24.0f;
CSE_CONSTANT float3 kSmokeNoiseSize = float3(288.0f, 288.0f, 201.6f);
CSE_CONSTANT float kSmokeNoiseOpacity = 1.2f;
CSE_CONSTANT float kSmokeNoiseLightRange = 7.0f;
CSE_CONSTANT float kSmokeNoiseLightMinimum = -3.5f;
CSE_CONSTANT float kSmokeFoldContrast = 0.7f;
CSE_CONSTANT float kSmokeFoldDensity = 1.5f;
CSE_CONSTANT float kSmokeFoldDistance = 128.0f;
CSE_CONSTANT float kSmokeFoldMinimum = 0.3f;
CSE_CONSTANT float kSmokeFoldStrength = 0.12f;
CSE_CONSTANT float kSmokeUsualGrey = 165.0f;

// Flat texels. Depths are in units, light in shares of white.
CSE_CONSTANT float kSmokeOneDepth = 0.5f;             // Depths that differ by no more are one surface
CSE_CONSTANT float kSmokePlaneBend = 1.0f;            // How far a plane may seem to bend between two neighbours
CSE_CONSTANT float kSmokePlaneShare = 0.5f;          // Of the limit "unknown", for tau within a texel on a plane
CSE_CONSTANT float kSmokeUnseen = 1.0f / 255.0f;      // Light that no longer counts
CSE_CONSTANT float kSmokeFlatFolds = -2.0f;           // Added to the folds of a flat texel

// Use of the texels in the composite.
CSE_CONSTANT float kSmokeThinShare = 0.5f;            // Of the thinnest puff at that depth: tau changes evenly there
CSE_CONSTANT float kSmokeThinSteepness = 4.0f;       // Of the limit "unknown", for how much a thin texel shows
CSE_CONSTANT float kSmokeThinReach = 2.0f;            // How far beyond its depths a thin texel still says something
CSE_CONSTANT float kSmokeSmallestShare = 0.2f;        // Of the texels that know a depth, for the others to follow them
CSE_CONSTANT float kSmokeOutsideShare = 0.5f;        // Of the limit "gap", for pixels at the edge of the picture
CSE_CONSTANT float2 kSmokeTogether = float2(0.5f, 0.002f); // Samples on one surface: units, and share of the depth
CSE_CONSTANT float kSmokeLargestTau = 80.0f; // exp stays finite

// Depth ---------------------------------------------------------------------------------------------------------------

// depth is what the depth texture holds. Parts of the picture that this view never drew can lie outside its range.
float SmokeEyeDepth(float depth, float4 depthRange) {
    const float share = saturate((depth - depthRange.x) * depthRange.y);
    return depthRange.w * depthRange.z / (depthRange.w * (1.0f - share) + depthRange.z * share);
}

// How far the surface leaves a plane between two opposite neighbours, in units: along a plane 1/depth changes evenly.
float SmokeBend(float before, float depth, float after) {
    return abs(2.0f / depth - 1.0f / before - 1.0f / after) * depth * depth;
}

// What more of a white background shows through the first tau than through the second.
float SmokeShown(float low, float high) {
    return exp(-low) - exp(-high);
}

// Whether a pixel over a texel with these depths and tau at both needs no depth because the texel lies on a plane. On a
// steep one, such as a floor far away, tau changes too much and too unevenly between the two depths.
bool SmokeOnPlane(float2 range, float bend, float slope, float2 taus, float4 limits) {
    return bend <= kSmokePlaneBend && range.y - range.x <= slope + kSmokeOneDepth &&
        SmokeShown(taus.x, taus.y) <= kSmokePlaneShare * limits.x;
}

// Shape ---------------------------------------------------------------------------------------------------------------

// Toward a place in the viewport, in pixels from its upper left corner. One unit long along the view direction.
float3 SmokeRay(float2 place, SmokeConstants constants) {
    const float2 across = place / constants.viewport.zw * 2.0f - 1.0f;
    return constants.forward.xyz + constants.right.xyz * across.x - constants.up.xyz * across.y;
}

// Share of a puff's thickness before t.
float SmokeLensShare(float t) {
    const float x = clamp(t, -1.0f, 1.0f);
    return 0.5f + x * (3.0f - x * x) * 0.25f;
}

float4 SmokeLensShare(float4 t) {
    const float4 x = clamp(t, -1.0f, 1.0f);
    return 0.5f + x * (3.0f - x * x) * 0.25f;
}

// Share of a ball before x.
float SmokeBallShare(float x) {
    const float t = clamp(x, -1.0f, 1.0f);
    return 0.5f + (t * sqrt(1.0f - t * t) + asin(t)) / kSmokePi;
}

// The place in the sprite for the unit direction.
float2 SmokeSpritePlace(float3 direction, float3 uAxis, float3 vAxis) {
    return 0.5f + float2(dot(direction, uAxis), dot(direction, vAxis));
}

bool SmokeInSprite(float2 place) {
    return place.x >= 0.0f && place.x <= 1.0f && place.y >= 0.0f && place.y <= 1.0f;
}

float SmokeThickness(float along) {
    return clamp(kSmokeThicknessPerDistance * along, kSmokeMinimumThickness, kSmokeMaximumThickness);
}

// What one puff adds to tau before each distance. along is the distance to the plane of the puff.
float4 SmokeDensity(float opacity, float along, float4 distances) {
    const float density = -log(max(1.0f - opacity, kSmokeMinimumTransmission));
    const float thickness = SmokeThickness(along);
    const float before = SmokeLensShare((kSmokeNearPlane - along) / thickness - kSmokeShift);
    return density * max(SmokeLensShare((distances - along) / thickness + kSmokeShift) - before, 0.0f);
}

// Shading -------------------------------------------------------------------------------------------------------------

// Where the front of a puff begins. depth is that of the front before the middle of the puff, in half sides.
float SmokeFrontPlace(float along, float halfSide, float depth) {
    return max(along - kSmokeFrontDepth * halfSide * depth, 0.0f);
}

// The square of that depth, less than 0 beside the puff. size is as below.
float SmokeSquaredFront(float along, float3 size) {
    return kSmokeFrontCentre - kSmokeFrontFalloff * (size.z - along * along) / (size.x * size.x);
}

struct SmokeFront {
    float total;
    float greySum;
    float weight;
    float weightedDistance;
    float nearest; // kSmokeNoFront before the first puff
};

SmokeFront SmokeNoPuffs() {
    SmokeFront front;
    front.total = 0.0f;
    front.greySum = 0.0f;
    front.weight = 0.0f;
    front.weightedDistance = 0.0f;
    front.nearest = kSmokeNoFront;
    return front;
}

// size is the last texel of the puff: half side, density in the middle, squared distance.
SmokeFront SmokeAddPuff(SmokeFront before, float along, float grey, float3 size) {
    SmokeFront front = before;
    const float squared = SmokeSquaredFront(along, size);
    if (squared > 0.0f) {
        const float depth = sqrt(squared);
        const float amount = size.y * squared *
            (1.0f - SmokeBallShare((kSmokeNearPlane - along) / (size.x * depth)));
        if (amount > 0.0f) {
            const float place = SmokeFrontPlace(along, size.x, depth);
            if (front.nearest == kSmokeNoFront) {
                front.nearest = place;
            } else if (place < front.nearest) {
                const float fade = exp((place - front.nearest) * kSmokeFrontFade);
                front.weight *= fade;
                front.weightedDistance *= fade;
                front.nearest = place;
            }
            const float share = amount * exp((front.nearest - place) * kSmokeFrontFade);
            front.total += amount;
            front.greySum += amount * grey;
            front.weight += share;
            front.weightedDistance += share * place;
        }
    }
    return front;
}

// 0 without a puff, where there is nothing to divide by.
float SmokeFrontDistance(SmokeFront front) {
    return front.weight > 0.0f ? front.weightedDistance / front.weight : 0.0f;
}

// 0 to 1. A picture of the smoke without a puff has the usual grey, because its neighbours blend with it.
float SmokeGrey(SmokeFront front) {
    return (front.weight > 0.0f ? front.greySum / front.total : kSmokeUsualGrey) / kSmokeByteMaximum;
}

// The place of a step through the noise, in tiles.
float3 SmokeNoisePlace(float3 direction, float frontDistance, int index, float3 noiseOrigin) {
    const float distance = max(kSmokeNoiseNearest, frontDistance) + (float(index) + 0.5f) * kSmokeNoiseStep;
    return noiseOrigin + direction * distance / kSmokeNoiseSize;
}

struct SmokeLight {
    float sum;
    float weight;
    float visible;
};

SmokeLight SmokeNoLight() {
    SmokeLight light;
    light.sum = 0.0f;
    light.weight = 0.0f;
    light.visible = 1.0f;
    return light;
}

// noise is the texel of the noise tile: density and light, each 0 to 1.
SmokeLight SmokeAddNoise(SmokeLight before, float2 noise, int index) {
    SmokeLight light = before;
    const float opacity = index < kSmokeNoiseSteps - 1 ? 1.0f - exp(-kSmokeNoiseOpacity * noise.x * noise.x) : 1.0f;
    const float share = light.visible * opacity;
    light.sum += share * (noise.y * kSmokeNoiseLightRange + kSmokeNoiseLightMinimum);
    light.weight += share;
    light.visible *= 1.0f - opacity;
    return light;
}

// g of the design, 0 to 1. total is the sum of all puffs.
float SmokeFolds(SmokeLight light, float total, float frontDistance) {
    const float x = kSmokeFoldContrast * light.sum / light.weight;
    return (0.5f - 0.5f * x / sqrt(1.0f + x * x)) * (1.0f - exp(-kSmokeFoldDensity * total)) *
        clamp(frontDistance / kSmokeFoldDistance, kSmokeFoldMinimum, 1.0f);
}

// Smoke texels --------------------------------------------------------------------------------------------------------

// A texel holds tau at its nearest and at its farthest depth, grey and folds. One that lies on a single surface with
// its neighbours, or in front of or behind all smoke, is flat: a pixel over it needs no depth.
float4 SmokeTexel(float2 taus, float grey, float folds, bool isFlat) {
    return float4(taus.x, taus.y, grey, isFlat ? folds + kSmokeFlatFolds : folds);
}

bool SmokeIsFlat(float4 texel) {
    return texel.w < 0.0f;
}

float SmokeFoldsOf(float4 texel) {
    return SmokeIsFlat(texel) ? texel.w - kSmokeFlatFolds : texel.w;
}

// Composite -----------------------------------------------------------------------------------------------------------

// The four texels around a pixel, in the order (0, 0), (1, 0), (0, 1), (1, 1).
struct SmokeCorners {
    float4 texels[4];
    float2 ranges[4]; // Their depths
    float4 weights;
    bool isFlat;      // The texel under the pixel is
    float outside;    // How far the pixel lies beyond the middle of the outermost texel, in texels
};

// between is the place of the pixel, counted from the middle of the first texel. The last texel ends the picture.
float SmokeOutside(float2 between, float2 last) {
    const float2 beyond = abs(between - clamp(between, float2(0.0f, 0.0f), last));
    return max(beyond.x, beyond.y);
}

// part is the place between the texels.
float4 SmokeBilinearWeights(float2 part) {
    const float2 rest = 1.0f - part;
    return float4(rest.x * rest.y, part.x * rest.y, rest.x * part.y, part.x * part.y);
}

// Grey and folds between the texels.
float2 SmokeShading(SmokeCorners corners) {
    float2 shading = float2(0.0f, 0.0f);
    CSE_UNROLL
    for (int index = 0; index < 4; ++index) {
        shading += corners.weights[index] * float2(corners.texels[index].z, SmokeFoldsOf(corners.texels[index]));
    }
    return shading;
}

// Whether grey and folds of the texels are close enough to each other for a surface behind this tau.
bool SmokeShadingFits(SmokeCorners corners, float tau, float4 limits) {
    float2 least = float2(1.0f, 1.0f);
    float2 most = float2(0.0f, 0.0f);
    CSE_UNROLL
    for (int index = 0; index < 4; ++index) {
        const float2 shading = float2(corners.texels[index].z, SmokeFoldsOf(corners.texels[index]));
        least = min(least, shading);
        most = max(most, shading);
    }
    const float2 spread = most - least;
    const float light = spread.x + kSmokeFoldStrength * kSmokeUsualGrey / kSmokeByteMaximum * spread.y;
    return light * SmokeShown(0.0f, tau) <= limits.z;
}

struct SmokeKnown {
    float tau;
    bool enough;   // False where the texels do not say it well enough, so that the puffs have to.
    float4 shares; // The weights of the texels that know the depth, or of all if none does
};

// tau at a depth from the texels around the pixel. A texel knows it on its own surfaces and, where its surfaces lie so
// close together that tau changes evenly, between them and a little beyond. Otherwise the depth lies before, between
// or behind the surfaces, and tau is only known to lie between two bounds. The texels that know take the others along
// if all the bounds together leave little open, or if they lie close to the pixel. Without any, the smoke hides more.
// At the edge of the picture a pixel can lie beyond the middle of the last texel. If that is large, nothing is known.
SmokeKnown SmokeKnownTau(SmokeCorners corners, float depth, float texelSize, float4 limits) {
    const float thin = kSmokeThinShare * SmokeThickness(depth);
    float sum = 0.0f;
    float share = 0.0f;
    float4 shares = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 values = float2(kSmokeLargestTau, 0.0f);
    float2 bounds = float2(kSmokeLargestTau, 0.0f);
    CSE_UNROLL
    for (int index = 0; index < 4; ++index) {
        const float4 texel = corners.texels[index];
        const float2 range = corners.ranges[index];
        const float extent = range.y - range.x;
        const bool isThin = extent <= thin &&
            extent * SmokeShown(texel.x, texel.y) <= kSmokeThinSteepness * limits.x * thin;
        const float reach = isThin ? clamp(extent, kSmokeOneDepth, kSmokeThinReach) : kSmokeOneDepth;
        float2 possible = texel.xy;
        bool knows = true;
        if (corners.isFlat && SmokeIsFlat(texel)) {
            possible = float2(0.5f, 0.5f) * (texel.x + texel.y);
        } else if (depth < range.x - reach) {
            possible = float2(0.0f, texel.x);
            knows = false;
        } else if (depth > range.y + reach) {
            possible = float2(texel.y, kSmokeLargestTau);
            knows = false;
        } else if (isThin) {
            const float place = extent > 0.0f ? (depth - range.x) / extent : 0.0f;
            const float along = max(texel.x + (texel.y - texel.x) * place, 0.0f);
            possible = float2(along, along);
        } else if (depth <= range.x + reach) {
            possible = texel.xx;
        } else if (depth >= range.y - reach) {
            possible = texel.yy;
        } else {
            knows = SmokeShown(texel.x, texel.y) <= limits.x;
        }
        bounds = float2(min(bounds.x, possible.x), max(bounds.y, possible.y));
        if (knows) {
            const float value = 0.5f * (possible.x + possible.y);
            sum += corners.weights[index] * value;
            share += corners.weights[index];
            shares[index] = corners.weights[index];
            values = float2(min(values.x, value), max(values.y, value));
        }
    }
    const bool settled = SmokeShown(bounds.x, bounds.y) <= limits.x;
    const float size = texelSize * depth;
    const bool inside = corners.outside * size <= kSmokeOutsideShare * limits.w;
    const bool close = share >= kSmokeSmallestShare && (1.0f - share) * size <= limits.w;
    SmokeKnown known;
    known.tau = share > 0.0f ? sum / share : bounds.y;
    known.shares = share > 0.0f ? shares : corners.weights;
    known.enough = inside && (settled || close) &&
        (share <= 0.0f || SmokeShown(values.x, values.y) <= limits.y) && SmokeShadingFits(corners, known.tau, limits);
    return known;
}

// Whether depths belong to one surface.
bool SmokeTogether(float smallest, float largest) {
    return largest - smallest <= kSmokeTogether.x + kSmokeTogether.y * smallest;
}

float SmokeDarkening(float folds) {
    return 1.0f - kSmokeFoldStrength * folds;
}

float SmokeTransmission(float tau, float folds) {
    return 1.0f / (1.0f + (exp(min(tau, kSmokeLargestTau)) - 1.0f) / SmokeDarkening(folds));
}

// Color to add, and in w the share of the background that stays. shading is grey and folds.
float4 SmokeOverScene(float transmission, float2 shading) {
    const float light = shading.x * SmokeDarkening(shading.y) * (1.0f - transmission);
    return float4(light, light, light, transmission);
}

// In fog --------------------------------------------------------------------------------------------------------------

// The smoke keeps its brightness in fog, because fog over it would show what the smoke hides. It only takes the hue of
// the fog before it, and its folds fade as the fog hides them. How much it covers stays the same.
// The fog is that before the mean depth of the smoke that the eye sees. The front of the folds would not do: it jumps
// to a near puff where that one begins, long before it hides anything of a cloud far behind it.

CSE_CONSTANT float kSmokeSmallestHaze = 0.001f;

// The smoke that is visible before two distances: the sum of its distances in xy, and how much it covers in zw.
float4 SmokeNothingVisible() {
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// Lays a puff over those that lie farther away. taus is what it adds to tau before the two distances, size as for
// SmokeAddPuff.
float4 SmokeAddVisible(float4 before, float2 taus, float along, float3 size) {
    const float place = SmokeFrontPlace(along, size.x, sqrt(max(SmokeSquaredFront(along, size), 0.0f)));
    const float2 covers = 1.0f - exp(-taus);
    return lerp(before, float4(place, place, 1.0f, 1.0f), covers.xyxy);
}

// The mean depth of the visible smoke before the two distances, 0 without smoke.
float2 SmokeVisibleDepths(float4 visible, float rayLength) {
    return float2(visible.z > 0.0f ? visible.x / visible.z : 0.0f, visible.w > 0.0f ? visible.y / visible.w : 0.0f) /
        rayLength;
}

// SmokeVisibleDepths of the four texels around a pixel.
struct SmokeVisibleCorners {
    float2 depths[4];
};

// The same between the texels, for a surface at this depth. Texels that show only other surfaces have no share, because
// other smoke can lie before those.
float SmokeVisibleDepth(SmokeCorners corners, float4 shares, SmokeVisibleCorners visible, float depth) {
    float sum = 0.0f;
    float weight = 0.0f;
    CSE_UNROLL
    for (int index = 0; index < 4; ++index) {
        const float2 range = corners.ranges[index];
        const float place = saturate((depth - range.x) / max(range.y - range.x, kSmokeOneDepth));
        const float cover = SmokeShown(0.0f, lerp(corners.texels[index].x, corners.texels[index].y, place));
        const float share = shares[index] * cover;
        sum += share * lerp(visible.depths[index].x, visible.depths[index].y, place);
        weight += share;
    }
    return weight > 0.0f ? sum / weight : 0.0f;
}

// The fog between the eye and a depth.
struct SmokeHaze {
    float3 color; // 0 to 255
    float share;  // Of the light behind the fog that gets through
};

// grid is the finished fog that ReadFog gives for that depth. Flat fog does without it.
SmokeHaze SmokeHazeAt(float depth, float4 grid, SmokeFogConstants fog) {
    SmokeHaze haze;
    if (fog.kind.x == kSmokeFreeFog) {
        haze.share = grid.a;
        haze.color = grid.rgb / max(1.0f - grid.a, kSmokeSmallestHaze);
    } else {
        const float thickness = fog.color.w * depth;
        haze.share = exp(-thickness * thickness);
        haze.color = fog.kind.x == kSmokeMatchedFog ? grid.rgb : fog.color.rgb;
    }
    return haze;
}

// As SmokeOverScene, with the light that the smoke has in fog.
float4 SmokeOverFoggedScene(float transmission, float2 shading, SmokeHaze haze) {
    const float grey = kFogWhite * shading.x * SmokeDarkening(shading.y * haze.share);
    const float3 start = float3(grey, grey, grey);
    const float3 hue = (haze.color - FogBrightness(haze.color)) * (1.0f - haze.share);
    const float3 low = max(start - kFogLargestOffset, 0.0f);
    const float3 high = min(start + kFogLargestOffset, kFogWhite);
    const float3 light = start + hue * FogLargestShare(start, hue, low, high);
    return float4(light / kFogWhite * (1.0f - transmission), transmission);
}

#endif
