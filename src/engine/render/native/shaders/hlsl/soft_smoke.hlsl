// The passes of soft smoke in the order in which soft_smoke_renderer.cpp draws them. shared/soft_smoke.h has the
// formulas. Every small target holds the viewport from its upper left corner on.
#include "bindings.hlsli"
#include "../shared/soft_smoke.h"

cbuffer SmokeFragmentConstants : register(b0, space3) {
    SmokeConstants u;
};

// One triangle that covers the target; the scissor selects the part.
float4 SmokeVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f);
}

// Depth range ---------------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2DMS<float>, SceneDepthSamples, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, SceneDepth, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float4>, WideDepthRange, 0, space2);

int2 ScenePixel(int2 texel, int2 corner) {
    return int2(u.viewport.xy) + min(texel * 2 + corner, int2(u.viewport.zw) - 1);
}

// The scene's depth can run backwards, so the order of the results is not that of the stored values.
float4 OrderedDepths(float2 stored) {
    const float2 depths = float2(SmokeEyeDepth(stored.x, u.depthRange), SmokeEyeDepth(stored.y, u.depthRange));
    return float4(min(depths.x, depths.y), max(depths.x, depths.y), 0.0f, 0.0f);
}

float2 StoredRange(int2 texel, int samples) {
    float2 stored = SceneDepthSamples.Load(ScenePixel(texel, int2(0, 0)), 0).xx;
    for (int corner = 0; corner < 4; ++corner) {
        const int2 pixel = ScenePixel(texel, int2(corner & 1, corner >> 1));
        for (int index = 0; index < samples; ++index) {
            const float depth = SceneDepthSamples.Load(pixel, index);
            stored = float2(min(stored.x, depth), max(stored.y, depth));
        }
    }
    return stored;
}

float4 SmokeDepthRangeSamples(float4 position : SV_Position) : SV_Target0 {
    return OrderedDepths(StoredRange(int2(position.xy), int(u.right.w)));
}

float4 SmokeDepthRangeUsualSamples(float4 position : SV_Position) : SV_Target0 {
    return OrderedDepths(StoredRange(int2(position.xy), kSmokeUsualSamples));
}

float4 SmokeDepthRangeSingle(float4 position : SV_Position) : SV_Target0 {
    const int2 texel = int2(position.xy);
    float2 stored = SceneDepth.Load(int3(ScenePixel(texel, int2(0, 0)), 0)).xx;
    [unroll] for (int corner = 1; corner < 4; ++corner) {
        const float depth = SceneDepth.Load(int3(ScenePixel(texel, int2(corner & 1, corner >> 1)), 0));
        stored = float2(min(stored.x, depth), max(stored.y, depth));
    }
    return OrderedDepths(stored);
}

// Four texels of the half-size range become one.
float4 SmokeDepthRangeReduce(float4 position : SV_Position) : SV_Target0 {
    const int2 texel = int2(position.xy) * 2;
    const int2 last = int2(u.texels.xy) - 1;
    float2 range = WideDepthRange.Load(int3(min(texel, last), 0)).xy;
    [unroll] for (int corner = 1; corner < 4; ++corner) {
        const float2 other = WideDepthRange.Load(int3(min(texel + int2(corner & 1, corner >> 1), last), 0)).xy;
        range = float2(min(range.x, other.x), max(range.y, other.y));
    }
    return float4(range, 0.0f, 0.0f);
}

// Puffs ---------------------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float4>, Puffs, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float4>, TileWords, 1, space2);
CSE_TEXTURE_TYPED(Texture2DArray<float4>, Sprite, 2, space2);
CSE_TEXTURE_TYPED(Texture3D<float4>, Noise, 3, space2);

// The four bytes of a texel make one word.
uint PuffBits(uint index) {
    const float4 bytes = TileWords.Load(int3(uint2(index % kSmokeWordsPerRow, index / kSmokeWordsPerRow), 0));
    const uint4 parts = uint4(bytes * kSmokeByteMaximum + 0.5f);
    return parts.x | (parts.y << 8) | (parts.z << 16) | (parts.w << 24);
}

float4 PuffTexel(uint puff, uint index) {
    const uint2 texel = uint2((puff % kSmokePuffsPerRow) * kSmokeTexelsPerPuff + index, puff / kSmokePuffsPerRow);
    return Puffs.Load(int3(texel, 0));
}

struct PuffSums {
    float4 taus;
    SmokeFront front;
};

// All puffs of the tile at a place in the viewport, in pixels: tau before each distance, and the visible front.
PuffSums SumPuffs(float2 place, float3 direction, float4 distances) {
    const int2 tile = min(int2(place / u.tiles.w), int2(u.tiles.xy) - 1);
    const uint words = uint(u.tiles.z);
    const uint firstWord = uint(tile.y * int(u.tiles.x) + tile.x) * words;
    PuffSums sums;
    sums.taus = float4(0.0f, 0.0f, 0.0f, 0.0f);
    sums.front = SmokeNoPuffs();
    [loop] for (uint word = 0u; word < words; ++word) {
        uint bits = PuffBits(firstWord + word);
        [loop] while (bits != 0u) {
            const uint puff = word * kSmokeBitsPerWord + firstbitlow(bits);
            bits &= bits - 1u;
            const float4 centre = PuffTexel(puff, 0);
            const float4 uAxis = PuffTexel(puff, 1);
            const float4 vAxis = PuffTexel(puff, 2);
            const float along = dot(centre.xyz, direction);
            const float2 spritePlace = SmokeSpritePlace(direction, uAxis.xyz, vAxis.xyz);
            if (SmokeInSprite(spritePlace)) {
                const float alpha = Sprite.SampleLevel(SpriteSampler, float3(spritePlace, uAxis.w), 0.0f).r;
                sums.taus += SmokeDensity(centre.w * alpha, along, distances);
            }
            sums.front = SmokeAddPuff(sums.front, along, vAxis.w, PuffTexel(puff, 3).xyz);
        }
    }
    return sums;
}

// Grey and folds in a direction.
float2 ShadeFront(float3 direction, SmokeFront front) {
    const float frontDistance = SmokeFrontDistance(front);
    float folds = 0.0f;
    if (front.weight > 0.0f) {
        SmokeLight light = SmokeNoLight();
        [unroll] for (int index = 0; index < kSmokeNoiseSteps; ++index) {
            const float3 noisePlace = SmokeNoisePlace(direction, frontDistance, index, u.noiseOrigin.xyz);
            light = SmokeAddNoise(light, Noise.SampleLevel(NoiseSampler, noisePlace, 0.0f).rg, index);
        }
        folds = SmokeFolds(light, front.total, frontDistance);
    }
    return float2(SmokeGrey(front), folds);
}

// Smoke texels --------------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float4>, DepthRange, 4, space2);

float2 TexelRange(int2 texel) {
    return DepthRange.Load(int3(clamp(texel, int2(0, 0), int2(u.texels.xy) - 1), 0)).xy;
}

float4 SmokeVolume(float4 position : SV_Position) : SV_Target0 {
    const int2 texel = int2(position.xy);
    const float2 own = TexelRange(texel);
    float2 around = own;
    float bend = 0.0f;
    float slope = 0.0f;
    [unroll] for (int index = 0; index < 4; ++index) {
        // Right, down and the two diagonals.
        const int2 offset = int2(index == 1 ? 0 : 1, index == 0 ? 0 : (index == 3 ? -1 : 1));
        const float2 before = TexelRange(texel - offset);
        const float2 after = TexelRange(texel + offset);
        around = float2(min(around.x, min(before.x, after.x)), max(around.y, max(before.y, after.y)));
        bend = max(bend, max(SmokeBend(before.x, own.x, after.x), SmokeBend(before.y, own.y, after.y)));
        slope += index < 2 ? 0.5f * abs(after.x - before.x) : 0.0f;
    }

    const float2 place = position.xy * u.forward.w;
    const float3 ray = SmokeRay(place, u);
    const float rayLength = length(ray);
    const float3 direction = ray / rayLength;
    const PuffSums sums = SumPuffs(place, direction, float4(own, around) * rayLength);
    const bool isFlat = SmokeOnPlane(own, bend, slope, sums.taus.xy, u.limits) ||
        around.y - around.x <= kSmokeOneDepth || SmokeShown(sums.taus.z, sums.taus.w) <= kSmokeUnseen;
    const float2 shading = ShadeFront(direction, sums.front);
    return SmokeTexel(sums.taus.xy, shading.x, shading.y, isFlat);
}

// Composite -----------------------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float4>, Smoke, 5, space2);
CSE_TEXTURE_TYPED(Texture2DMS<float>, PixelDepthSamples, 6, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, PixelDepth, 6, space2);

// place is that of the pixel in the viewport.
SmokeCorners ReadCorners(float2 place) {
    const float2 between = place / u.forward.w - 0.5f;
    const float2 corner = floor(between);
    const int2 last = int2(u.texels.xy) - 1;
    SmokeCorners corners;
    corners.weights = SmokeBilinearWeights(between - corner);
    corners.outside = SmokeOutside(between, float2(last));
    corners.isFlat = SmokeIsFlat(Smoke.Load(int3(min(int2(place / u.forward.w), last), 0)));
    [unroll] for (int index = 0; index < 4; ++index) {
        const int2 texel = clamp(int2(corner) + int2(index & 1, index >> 1), int2(0, 0), last);
        corners.texels[index] = Smoke.Load(int3(texel, 0));
        corners.ranges[index] = DepthRange.Load(int3(texel, 0)).xy;
    }
    return corners;
}

// What the smoke puts over the scene at a depth: from the texels around the pixel or, where they do not know enough,
// from the puffs.
float4 SmokeBefore(float depth, float2 place) {
    const SmokeCorners corners = ReadCorners(place);
    const SmokeKnown known = SmokeKnownTau(corners, depth, u.texels.z, u.limits);
    float tau = known.tau;
    float2 shading = SmokeShading(corners);
    if (!known.enough) {
        const float3 ray = SmokeRay(place, u);
        const float rayLength = length(ray);
        const float3 direction = ray / rayLength;
        const float distance = depth * rayLength;
        const PuffSums sums = SumPuffs(place, direction, float4(distance, distance, distance, distance));
        tau = sums.taus.x;
        shading = ShadeFront(direction, sums.front);
    }
    return SmokeOverScene(SmokeTransmission(tau, shading.y), shading);
}

float4 SmokeCompositeSingle(float4 position : SV_Position) : SV_Target0 {
    const float depth = SmokeEyeDepth(PixelDepth.Load(int3(position.xy, 0)), u.depthRange);
    return SmokeBefore(depth, position.xy - u.viewport.xy);
}

struct SmokeSamples {
    float4 color : SV_Target0;
    uint coverage : SV_Coverage;
};

// Each draw covers one sample. Where all samples of a pixel lie on one surface, the first draw covers them all with the
// smoke before their mean depth and the others leave the pixel alone.
SmokeSamples CoverSamples(float2 position, int samples) {
    const int own = int(u.texels.w);
    float2 range = float2(u.depthRange.w, 0.0f);
    float sum = 0.0f;
    float ownDepth = 0.0f;
    for (int index = 0; index < samples; ++index) {
        const float depth = SmokeEyeDepth(PixelDepthSamples.Load(int2(position), index), u.depthRange);
        range = float2(min(range.x, depth), max(range.y, depth));
        sum += depth;
        ownDepth = index == own ? depth : ownDepth;
    }
    const bool together = SmokeTogether(range.x, range.y);
    SmokeSamples output;
    output.color = float4(0.0f, 0.0f, 0.0f, 1.0f);
    output.coverage = 0u;
    // Not only a coverage of 0: Direct3D's software adapter then draws the pixel all the same.
    if (together && own > 0) {
        discard;
    } else {
        output.color = SmokeBefore(together ? sum / float(samples) : ownDepth, position - u.viewport.xy);
        output.coverage = together ? (1u << uint(samples)) - 1u : 1u << uint(own);
    }
    return output;
}

SmokeSamples SmokeCompositeSamples(float4 position : SV_Position) {
    return CoverSamples(position.xy, int(u.right.w));
}

SmokeSamples SmokeCompositeUsualSamples(float4 position : SV_Position) {
    return CoverSamples(position.xy, kSmokeUsualSamples);
}
