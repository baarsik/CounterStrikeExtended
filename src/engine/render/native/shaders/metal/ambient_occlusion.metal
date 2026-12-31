// The passes of ambient occlusion in the order in which ambient_occlusion_renderer.cpp draws them.
// shared/ambient_occlusion.h has the formulas, hlsl/ambient_occlusion.hlsl the same passes for the other backends.
// Where a view has fog, the entries that end in Fog take the place of the others.
#include "fog_grid.h"
#include "../shared/ambient_occlusion.h"

static_assert(sizeof(OcclusionConstants) == 96, "Occlusion uniform layout");
static_assert(sizeof(SmokeFogConstants) == 48, "Occlusion fog uniform layout");

struct OcclusionVarying {
    float4 position [[position]];
};

// One triangle that covers the target; the scissor selects the part.
vertex OcclusionVarying OcclusionVertex(uint index [[vertex_id]]) {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return {float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f)};
}

// Depth ---------------------------------------------------------------------------------------------------------------

// The upper left pixel of a texel.
static uint2 ScenePixel(float4 position, constant OcclusionConstants& u) {
    return uint2(int2(u.viewport.xy) + int2(position.xy) * int(u.texel.x));
}

fragment float4 OcclusionDepthSamples(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], depth2d_ms<float> sceneDepth [[texture(0)]]) {
    return float4(SmokeEyeDepth(sceneDepth.read(ScenePixel(input.position, u), 0), u.depthRange), 0.0f, 0.0f, 0.0f);
}

fragment float4 OcclusionDepthSingle(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], depth2d<float> sceneDepth [[texture(0)]]) {
    return float4(SmokeEyeDepth(sceneDepth.read(ScenePixel(input.position, u)), u.depthRange), 0.0f, 0.0f, 0.0f);
}

// Search and filter ---------------------------------------------------------------------------------------------------

// The depths to the left, to the right, above and below, or the texel's own beyond the border.
static float4 DepthsAround(int2 texel, int2 size, texture2d<float> depths) {
    return float4(depths.read(uint2(max(texel.x - 1, 0), texel.y)).x,
        depths.read(uint2(min(texel.x + 1, size.x - 1), texel.y)).x,
        depths.read(uint2(texel.x, max(texel.y - 1, 0))).x,
        depths.read(uint2(texel.x, min(texel.y + 1, size.y - 1))).x);
}

template<int Steps>
static float4 Search(int2 texel, constant OcclusionConstants& u, texture2d<float> depths) {
    const int2 size = int2(u.view.zw);
    const float depth = depths.read(uint2(texel)).x;
    if (depth >= u.shade.w) {
        return float4(1.0f);
    }
    const OcclusionSurface surface = OcclusionSurfaceAt(texel, depth, DepthsAround(texel, size, depths), u);
    if (surface.reach < kOcclusionSmallestReach) {
        return float4(1.0f);
    }
    const int pattern = OcclusionPattern(texel);
    const float start = OcclusionStart(pattern);
    float lost = 0.0f;
    for (int index = 0; index < kOcclusionDirections; ++index) {
        const OcclusionSlice slice = OcclusionSliceAt(surface, index, pattern);
        float2 horizons = slice.lowest;
        for (int step = 0; step < Steps; ++step) {
            const int2 offset = OcclusionStep(slice, surface.reach, step, Steps, start);
            for (int side = 0; side < 2; ++side) {
                const int2 other = side == 0 ? texel + offset : texel - offset;
                // Nothing outside the picture shades.
                if (all(other >= 0) && all(other < size)) {
                    const float3 place = OcclusionPlace(other, depths.read(uint2(other)).x, u);
                    horizons[side] = OcclusionHorizon(horizons[side], slice.lowest[side], place, surface, slice,
                        u.search.y);
                }
            }
        }
        lost += OcclusionLost(horizons, slice);
    }
    return float4(saturate(1.0f - lost / float(kOcclusionDirections)));
}

fragment float4 OcclusionSearchHigh(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], texture2d<float> depths [[texture(0)]]) {
    return Search<kOcclusionStepsHigh>(int2(input.position.xy), u, depths);
}

fragment float4 OcclusionSearchLow(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], texture2d<float> depths [[texture(0)]]) {
    return Search<kOcclusionStepsLow>(int2(input.position.xy), u, depths);
}

fragment float4 OcclusionFilter(OcclusionVarying input [[stage_in]], constant OcclusionConstants& u [[buffer(0)]],
    texture2d<float> depths [[texture(0)]], texture2d<float> visibilities [[texture(1)]]) {
    const int2 texel = int2(input.position.xy);
    const int2 size = int2(u.view.zw);
    const float depth = depths.read(uint2(texel)).x;
    const float2 slope = OcclusionSlope(texel, depth, DepthsAround(texel, size, depths), u);
    float sum = 0.0f;
    float weights = 0.0f;
    for (int y = -kOcclusionFilterBefore; y <= kOcclusionFilterAfter; ++y) {
        for (int x = -kOcclusionFilterBefore; x <= kOcclusionFilterAfter; ++x) {
            const uint2 other = uint2(clamp(texel + int2(x, y), int2(0), size - 1));
            const float weight = OcclusionFilterWeight(int2(x, y), depths.read(other).x, depth, slope, u.search.z);
            sum += weight * visibilities.read(other).x;
            weights += weight;
        }
    }
    return float4(sum / weights);
}

// Composite -----------------------------------------------------------------------------------------------------------

struct OcclusionPictures {
    texture2d<float> filtered [[texture(1)]];
    texture2d<float> depths [[texture(2)]];
    texture2d<float> scene [[texture(3)]];
};

// The fog in front of a surface: none in a view without fog.
struct NoFog {
    float3 LightBefore(float, float, float2) const {
        return float3(0.0f);
    }
};

struct ViewFog {
    FogTextures<4> textures;
    constant SmokeFogConstants& constants;
    constant FogFillConstants& fill;

    // What the shade must not take from a pixel in front of this depth.
    float3 LightBefore(float shade, float depth, float2 position) const {
        float4 grid = float4(0.0f, 0.0f, 0.0f, 1.0f);
        if (constants.kind.x != kSmokeFlatFog) {
            grid = ReadFog(FogViewPlace(position, constants.viewport), depth, textures, fill);
        }
        return OcclusionFogLight(shade, SmokeHazeAt(depth, grid, constants));
    }
};

static float ShadeAt(float2 position, float depth, constant OcclusionConstants& u, OcclusionPictures pictures) {
    const int2 last = int2(u.view.zw) - 1;
    const float2 place = OcclusionTexelPlace(position - u.viewport.xy, u);
    const int2 first = int2(floor(place));
    float sum = 0.0f;
    float weights = 0.0f;
    for (int index = 0; index < 4; ++index) {
        const int2 corner = int2(index & 1, index >> 1);
        const uint2 texel = uint2(min(first + corner, last));
        const float weight = OcclusionCornerWeight(place - float2(first), corner, pictures.depths.read(texel).x, depth);
        sum += weight * pictures.filtered.read(texel).x;
        weights += weight;
    }
    return OcclusionShade(sum / weights, depth, u);
}

// The light to add to a surface at a depth, and in w the share of the scene that stays.
template<typename Fog>
static float4 LayerAt(float2 position, float depth, constant OcclusionConstants& u, OcclusionPictures pictures,
    Fog fog) {
    if (depth >= u.shade.w) {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }
    const float shade = ShadeAt(position, depth, u, pictures);
    return float4(fog.LightBefore(shade, depth, position), shade);
}

// The blending multiplies the scene by alpha and adds the color.
static float4 Cover(float2 position, float4 layer, OcclusionPictures pictures) {
    if (layer.w > kOcclusionUnshaded) {
        discard_fragment();
    }
    const float3 scene = pictures.scene.read(uint2(position)).xyz;
    return float4(OcclusionLightToAdd(layer.xyz, layer.w, scene), OcclusionNoisyShade(layer.w, scene, position));
}

// All samples of a pixel get the same layer: that at their mean depth where they show one surface, else the mean of
// their layers.
template<typename Fog>
static float4 CoverUsualSamples(float2 position, constant OcclusionConstants& u, depth2d_ms<float> sceneDepth,
    OcclusionPictures pictures, Fog fog) {
    float4 depths;
    for (int index = 0; index < kSmokeUsualSamples; ++index) {
        depths[index] = SmokeEyeDepth(sceneDepth.read(uint2(position), uint(index)), u.depthRange);
    }
    float4 layer = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (any(depths < u.shade.w)) {
        if (OcclusionIsTogether(depths)) {
            layer = LayerAt(position, dot(depths, float4(0.25f)), u, pictures, fog);
        } else {
            layer = float4(0.0f);
            for (int index = 0; index < kSmokeUsualSamples; ++index) {
                layer += LayerAt(position, depths[index], u, pictures, fog) * 0.25f;
            }
        }
    }
    return Cover(position, layer, pictures);
}

template<typename Fog>
static float4 CoverFirstSample(float2 position, constant OcclusionConstants& u, depth2d_ms<float> sceneDepth,
    OcclusionPictures pictures, Fog fog) {
    const float depth = SmokeEyeDepth(sceneDepth.read(uint2(position), 0), u.depthRange);
    return Cover(position, LayerAt(position, depth, u, pictures, fog), pictures);
}

template<typename Fog>
static float4 CoverSingle(float2 position, constant OcclusionConstants& u, depth2d<float> sceneDepth,
    OcclusionPictures pictures, Fog fog) {
    const float depth = SmokeEyeDepth(sceneDepth.read(uint2(position)), u.depthRange);
    return Cover(position, LayerAt(position, depth, u, pictures, fog), pictures);
}

fragment float4 OcclusionCompositeUsualSamples(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], depth2d_ms<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures) {
    return CoverUsualSamples(input.position.xy, u, sceneDepth, pictures, NoFog{});
}

fragment float4 OcclusionCompositeFirstSample(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], depth2d_ms<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures) {
    return CoverFirstSample(input.position.xy, u, sceneDepth, pictures, NoFog{});
}

fragment float4 OcclusionCompositeSingle(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], depth2d<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures) {
    return CoverSingle(input.position.xy, u, sceneDepth, pictures, NoFog{});
}

fragment float4 OcclusionCompositeUsualSamplesFog(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], constant SmokeFogConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], depth2d_ms<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures, FogTextures<4> fogTextures) {
    return CoverUsualSamples(input.position.xy, u, sceneDepth, pictures, ViewFog{fogTextures, fog, fill});
}

fragment float4 OcclusionCompositeFirstSampleFog(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], constant SmokeFogConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], depth2d_ms<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures, FogTextures<4> fogTextures) {
    return CoverFirstSample(input.position.xy, u, sceneDepth, pictures, ViewFog{fogTextures, fog, fill});
}

fragment float4 OcclusionCompositeSingleFog(OcclusionVarying input [[stage_in]],
    constant OcclusionConstants& u [[buffer(0)]], constant SmokeFogConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], depth2d<float> sceneDepth [[texture(0)]],
    OcclusionPictures pictures, FogTextures<4> fogTextures) {
    return CoverSingle(input.position.xy, u, sceneDepth, pictures, ViewFog{fogTextures, fog, fill});
}
