// The passes of ambient occlusion in the order in which ambient_occlusion_renderer.cpp draws them.
// shared/ambient_occlusion.h has the formulas. Where a view has fog, the entries that end in Fog take the place of the
// others.
#include "bindings.hlsli"
#include "fog_grid.hlsli"
#include "../shared/ambient_occlusion.h"

cbuffer OcclusionFragmentConstants : register(b0, space3) {
    OcclusionConstants u;
};

cbuffer OcclusionFogFragmentConstants : register(b1, space3) {
    SmokeFogConstants fog;
};

cbuffer OcclusionFogRestConstants : register(b2, space3) {
    FogFillConstants fogFill;
};

// One triangle that covers the target; the scissor selects the part.
float4 OcclusionVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f);
}

// The scene's depth is in the first slot of each pass that reads it.
CSE_TEXTURE_TYPED(Texture2DMS<float>, SceneDepthSamples, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, SceneDepth, 0, space2);

// Depth ---------------------------------------------------------------------------------------------------------------

// The upper left pixel of a texel.
int2 ScenePixel(float2 position) {
    return int2(u.viewport.xy) + int2(position) * int(u.texel.x);
}

float4 OcclusionDepthSamples(float4 position : SV_Position) : SV_Target0 {
    const float depth = SceneDepthSamples.Load(ScenePixel(position.xy), 0);
    return float4(SmokeEyeDepth(depth, u.depthRange), 0.0f, 0.0f, 0.0f);
}

float4 OcclusionDepthSingle(float4 position : SV_Position) : SV_Target0 {
    const float depth = SceneDepth.Load(int3(ScenePixel(position.xy), 0));
    return float4(SmokeEyeDepth(depth, u.depthRange), 0.0f, 0.0f, 0.0f);
}

// Search and filter ---------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float>, Depths, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, Visibilities, 1, space2);

// The depths to the left, to the right, above and below, or the texel's own beyond the border.
float4 DepthsAround(int2 texel, int2 size) {
    return float4(Depths.Load(int3(max(texel.x - 1, 0), texel.y, 0)),
        Depths.Load(int3(min(texel.x + 1, size.x - 1), texel.y, 0)),
        Depths.Load(int3(texel.x, max(texel.y - 1, 0), 0)),
        Depths.Load(int3(texel.x, min(texel.y + 1, size.y - 1), 0)));
}

float4 Search(int2 texel, int steps) {
    const int2 size = int2(u.view.zw);
    const float depth = Depths.Load(int3(texel, 0));
    float lost = 0.0f;
    [branch] if (depth < u.shade.w) {
        const OcclusionSurface surface = OcclusionSurfaceAt(texel, depth, DepthsAround(texel, size), u);
        const int pattern = OcclusionPattern(texel);
        const float start = OcclusionStart(pattern);
        [branch] if (surface.reach >= kOcclusionSmallestReach) {
            [unroll] for (int index = 0; index < kOcclusionDirections; ++index) {
                const OcclusionSlice slice = OcclusionSliceAt(surface, index, pattern);
                float2 horizons = slice.lowest;
                [unroll] for (int number = 0; number < steps; ++number) {
                    const int2 offset = OcclusionStep(slice, surface.reach, number, steps, start);
                    [unroll] for (int side = 0; side < 2; ++side) {
                        const int2 other = side == 0 ? texel + offset : texel - offset;
                        // Nothing outside the picture shades.
                        if (all(other >= 0) && all(other < size)) {
                            const float3 place = OcclusionPlace(other, Depths.Load(int3(other, 0)), u);
                            horizons[side] = OcclusionHorizon(horizons[side], slice.lowest[side], place, surface,
                                slice, u.search.y);
                        }
                    }
                }
                lost += OcclusionLost(horizons, slice);
            }
        }
    }
    const float visibility = saturate(1.0f - lost / float(kOcclusionDirections));
    return float4(visibility, visibility, visibility, visibility);
}

float4 OcclusionSearchHigh(float4 position : SV_Position) : SV_Target0 {
    return Search(int2(position.xy), kOcclusionStepsHigh);
}

float4 OcclusionSearchLow(float4 position : SV_Position) : SV_Target0 {
    return Search(int2(position.xy), kOcclusionStepsLow);
}

float4 OcclusionFilter(float4 position : SV_Position) : SV_Target0 {
    const int2 texel = int2(position.xy);
    const int2 size = int2(u.view.zw);
    const float depth = Depths.Load(int3(texel, 0));
    const float2 slope = OcclusionSlope(texel, depth, DepthsAround(texel, size), u);
    float sum = 0.0f;
    float weights = 0.0f;
    [unroll] for (int y = -kOcclusionFilterBefore; y <= kOcclusionFilterAfter; ++y) {
        [unroll] for (int x = -kOcclusionFilterBefore; x <= kOcclusionFilterAfter; ++x) {
            const int3 other = int3(clamp(texel + int2(x, y), int2(0, 0), size - 1), 0);
            const float weight = OcclusionFilterWeight(int2(x, y), Depths.Load(other), depth, slope, u.search.z);
            sum += weight * Visibilities.Load(other);
            weights += weight;
        }
    }
    const float visibility = sum / weights;
    return float4(visibility, visibility, visibility, visibility);
}

// Composite -----------------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float>, Filtered, 1, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, TexelDepths, 2, space2);
CSE_TEXTURE_TYPED(Texture2D<float4>, SceneColor, 3, space2);
CSE_FOG_TEXTURES(FogGrid, 4, 5, 6);

float ShadeAt(float2 position, float depth) {
    const int2 last = int2(u.view.zw) - 1;
    const float2 place = OcclusionTexelPlace(position - u.viewport.xy, u);
    const int2 first = int2(floor(place));
    float sum = 0.0f;
    float weights = 0.0f;
    [unroll] for (int index = 0; index < 4; ++index) {
        const int2 corner = int2(index & 1, index >> 1);
        const int3 texel = int3(min(first + corner, last), 0);
        const float weight = OcclusionCornerWeight(place - float2(first), corner, TexelDepths.Load(texel), depth);
        sum += weight * Filtered.Load(texel);
        weights += weight;
    }
    return OcclusionShade(sum / weights, depth, u);
}

// What the shade must not take from a pixel in front of this depth.
float3 FogLightBefore(float shade, float depth, float2 position) {
    float4 grid = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [branch] if (fog.kind.x != kSmokeFlatFog) {
        grid = ReadFog(FogViewPlace(position, fog.viewport), depth, CSE_FOG_TEXTURE_ARGUMENTS(FogGrid), fogFill);
    }
    return OcclusionFogLight(shade, SmokeHazeAt(depth, grid, fog));
}

// The light to add to a surface at a depth, and in w the share of the scene that stays.
float4 LayerAt(float2 position, float depth, bool inFog) {
    float4 layer = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [branch] if (depth < u.shade.w) {
        layer.w = ShadeAt(position, depth);
        if (inFog) {
            layer.xyz = FogLightBefore(layer.w, depth, position);
        }
    }
    return layer;
}

// The blending multiplies the scene by alpha and adds the color.
float4 Cover(float2 position, float4 layer) {
    if (layer.w > kOcclusionUnshaded) {
        discard;
    }
    const float3 scene = SceneColor.Load(int3(position, 0)).xyz;
    return float4(OcclusionLightToAdd(layer.xyz, layer.w, scene), OcclusionNoisyShade(layer.w, scene, position));
}

// All samples of a pixel get the same layer: that at their mean depth where they show one surface, else the mean of
// their layers.
float4 CoverUsualSamples(float2 position, bool inFog) {
    float4 depths;
    [unroll] for (int number = 0; number < kSmokeUsualSamples; ++number) {
        depths[number] = SmokeEyeDepth(SceneDepthSamples.Load(int2(position), number), u.depthRange);
    }
    float4 layer = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [branch] if (any(depths < u.shade.w)) {
        [branch] if (OcclusionIsTogether(depths)) {
            layer = LayerAt(position, dot(depths, float4(0.25f, 0.25f, 0.25f, 0.25f)), inFog);
        } else {
            layer = float4(0.0f, 0.0f, 0.0f, 0.0f);
            [unroll] for (int index = 0; index < kSmokeUsualSamples; ++index) {
                layer += LayerAt(position, depths[index], inFog) * 0.25f;
            }
        }
    }
    return Cover(position, layer);
}

float4 CoverFirstSample(float2 position, bool inFog) {
    const float depth = SmokeEyeDepth(SceneDepthSamples.Load(int2(position), 0), u.depthRange);
    return Cover(position, LayerAt(position, depth, inFog));
}

float4 CoverSingle(float2 position, bool inFog) {
    const float depth = SmokeEyeDepth(SceneDepth.Load(int3(position, 0)), u.depthRange);
    return Cover(position, LayerAt(position, depth, inFog));
}

float4 OcclusionCompositeUsualSamples(float4 position : SV_Position) : SV_Target0 {
    return CoverUsualSamples(position.xy, false);
}

float4 OcclusionCompositeFirstSample(float4 position : SV_Position) : SV_Target0 {
    return CoverFirstSample(position.xy, false);
}

float4 OcclusionCompositeSingle(float4 position : SV_Position) : SV_Target0 {
    return CoverSingle(position.xy, false);
}

float4 OcclusionCompositeUsualSamplesFog(float4 position : SV_Position) : SV_Target0 {
    return CoverUsualSamples(position.xy, true);
}

float4 OcclusionCompositeFirstSampleFog(float4 position : SV_Position) : SV_Target0 {
    return CoverFirstSample(position.xy, true);
}

float4 OcclusionCompositeSingleFog(float4 position : SV_Position) : SV_Target0 {
    return CoverSingle(position.xy, true);
}
