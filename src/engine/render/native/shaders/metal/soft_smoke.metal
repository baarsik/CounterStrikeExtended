// The passes of soft smoke in the order in which soft_smoke_renderer.cpp draws them. shared/soft_smoke.h has the
// formulas, hlsl/soft_smoke.hlsl the same passes for the other backends. Every small target holds the viewport from its
// upper left corner on.
// Where a view has fog, the entries that end in Fog take the place of the others. They cover the scene in the same way
// and only calculate the light of the smoke differently.
#include "fog_grid.h"
#include "../shared/soft_smoke.h"

static_assert(sizeof(SmokeConstants) == 144, "Smoke uniform layout");
static_assert(sizeof(SmokeFogConstants) == 48, "Smoke fog uniform layout");

struct SmokeVarying {
    float4 position [[position]];
};

// One triangle that covers the target; the scissor selects the part.
vertex SmokeVarying SmokeVertex(uint index [[vertex_id]]) {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return {float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f)};
}

// Depth range ---------------------------------------------------------------------------------------------------------

static uint2 ScenePixel(int2 texel, int2 corner, constant SmokeConstants& u) {
    return uint2(int2(u.viewport.xy) + min(texel * 2 + corner, int2(u.viewport.zw) - 1));
}

// The scene's depth can run backwards, so the order of the results is not that of the stored values.
static float4 OrderedDepths(float2 stored, constant SmokeConstants& u) {
    const float2 depths = float2(SmokeEyeDepth(stored.x, u.depthRange), SmokeEyeDepth(stored.y, u.depthRange));
    return float4(min(depths.x, depths.y), max(depths.x, depths.y), 0.0f, 0.0f);
}

static float2 StoredRange(int2 texel, int samples, constant SmokeConstants& u, depth2d_ms<float> sceneDepth) {
    float2 stored = float2(sceneDepth.read(ScenePixel(texel, int2(0), u), 0));
    for (int corner = 0; corner < 4; ++corner) {
        const uint2 pixel = ScenePixel(texel, int2(corner & 1, corner >> 1), u);
        for (int index = 0; index < samples; ++index) {
            const float depth = sceneDepth.read(pixel, uint(index));
            stored = float2(min(stored.x, depth), max(stored.y, depth));
        }
    }
    return stored;
}

fragment float4 SmokeDepthRangeSamples(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    depth2d_ms<float> sceneDepth [[texture(0)]]) {
    return OrderedDepths(StoredRange(int2(input.position.xy), int(u.right.w), u, sceneDepth), u);
}

fragment float4 SmokeDepthRangeUsualSamples(SmokeVarying input [[stage_in]],
    constant SmokeConstants& u [[buffer(0)]], depth2d_ms<float> sceneDepth [[texture(0)]]) {
    return OrderedDepths(StoredRange(int2(input.position.xy), kSmokeUsualSamples, u, sceneDepth), u);
}

fragment float4 SmokeDepthRangeSingle(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    depth2d<float> sceneDepth [[texture(0)]]) {
    const int2 texel = int2(input.position.xy);
    float2 stored = float2(sceneDepth.read(ScenePixel(texel, int2(0), u)));
    for (int corner = 1; corner < 4; ++corner) {
        const float depth = sceneDepth.read(ScenePixel(texel, int2(corner & 1, corner >> 1), u));
        stored = float2(min(stored.x, depth), max(stored.y, depth));
    }
    return OrderedDepths(stored, u);
}

// Four texels of the half-size range become one.
fragment float4 SmokeDepthRangeReduce(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    texture2d<float> source [[texture(0)]]) {
    const int2 texel = int2(input.position.xy) * 2;
    const int2 last = int2(u.texels.xy) - 1;
    float2 range = source.read(uint2(min(texel, last))).xy;
    for (int corner = 1; corner < 4; ++corner) {
        const float2 other = source.read(uint2(min(texel + int2(corner & 1, corner >> 1), last))).xy;
        range = float2(min(range.x, other.x), max(range.y, other.y));
    }
    return float4(range, 0.0f, 0.0f);
}

// Puffs ---------------------------------------------------------------------------------------------------------------

struct PuffSource {
    texture2d<float> puffs [[texture(0)]];
    texture2d<float> tileWords [[texture(1)]];
    texture2d_array<float> sprite [[texture(2)]];
    texture3d<float> noise [[texture(3)]];
    sampler spriteSampler [[sampler(2)]];
    sampler noiseSampler [[sampler(3)]];

    // The four bytes of a texel make one word.
    uint Bits(uint index) const {
        const float4 bytes = tileWords.read(uint2(index % kSmokeWordsPerRow, index / kSmokeWordsPerRow));
        const uint4 parts = uint4(bytes * kSmokeByteMaximum + 0.5f);
        return parts.x | (parts.y << 8) | (parts.z << 16) | (parts.w << 24);
    }

    float4 Texel(uint puff, uint index) const {
        return puffs.read(uint2((puff % kSmokePuffsPerRow) * kSmokeTexelsPerPuff + index, puff / kSmokePuffsPerRow));
    }
};

struct PuffSums {
    float4 taus;
    SmokeFront front;
    float4 visible; // Before the first two distances, only in fog
};

// All puffs of the tile at a place in the viewport, in pixels: tau before each distance, and the visible front. In fog
// the puffs lie in the list from far to near.
template<bool InFog>
static PuffSums SumPuffs(float2 place, float3 direction, float4 distances, constant SmokeConstants& u,
    PuffSource source) {
    const int2 tile = min(int2(place / u.tiles.w), int2(u.tiles.xy) - 1);
    const uint words = uint(u.tiles.z);
    const uint firstWord = uint(tile.y * int(u.tiles.x) + tile.x) * words;
    PuffSums sums;
    sums.taus = float4(0.0f);
    sums.front = SmokeNoPuffs();
    sums.visible = SmokeNothingVisible();
    for (uint word = 0u; word < words; ++word) {
        uint bits = source.Bits(firstWord + word);
        while (bits != 0u) {
            const uint puff = word * kSmokeBitsPerWord + ctz(bits);
            bits &= bits - 1u;
            const float4 centre = source.Texel(puff, 0);
            const float4 uAxis = source.Texel(puff, 1);
            const float4 vAxis = source.Texel(puff, 2);
            const float along = dot(centre.xyz, direction);
            const float3 size = source.Texel(puff, 3).xyz;
            const float2 spritePlace = SmokeSpritePlace(direction, uAxis.xyz, vAxis.xyz);
            if (SmokeInSprite(spritePlace)) {
                const float alpha = source.sprite.sample(source.spriteSampler, spritePlace, uint(uAxis.w),
                    level(0.0f)).r;
                const float4 taus = SmokeDensity(centre.w * alpha, along, distances);
                sums.taus += taus;
                if (InFog) {
                    sums.visible = SmokeAddVisible(sums.visible, taus.xy, along, size);
                }
            }
            sums.front = SmokeAddPuff(sums.front, along, vAxis.w, size);
        }
    }
    return sums;
}

// Grey and folds in a direction.
static float2 ShadeFront(float3 direction, SmokeFront front, constant SmokeConstants& u, PuffSource source) {
    const float frontDistance = SmokeFrontDistance(front);
    float folds = 0.0f;
    if (front.weight > 0.0f) {
        SmokeLight light = SmokeNoLight();
        for (int index = 0; index < kSmokeNoiseSteps; ++index) {
            const float3 noisePlace = SmokeNoisePlace(direction, frontDistance, index, u.noiseOrigin.xyz);
            light = SmokeAddNoise(light, source.noise.sample(source.noiseSampler, noisePlace, level(0.0f)).rg, index);
        }
        folds = SmokeFolds(light, front.total, frontDistance);
    }
    return float2(SmokeGrey(front), folds);
}

// Smoke texels --------------------------------------------------------------------------------------------------------

static float2 TexelRange(int2 texel, constant SmokeConstants& u, texture2d<float> depthRange) {
    return depthRange.read(uint2(clamp(texel, int2(0), int2(u.texels.xy) - 1))).xy;
}

struct SmokeTexels {
    float4 smoke [[color(0)]];
    float2 visible [[color(1)]]; // SmokeVisibleDepths before the nearest and the farthest depth, only in fog
};

template<bool InFog>
static SmokeTexels TexelsAt(float2 position, constant SmokeConstants& u, PuffSource source,
    texture2d<float> depthRange) {
    const int2 texel = int2(position);
    const float2 own = TexelRange(texel, u, depthRange);
    float2 around = own;
    float bend = 0.0f;
    float slope = 0.0f;
    for (int index = 0; index < 4; ++index) {
        // Right, down and the two diagonals.
        const int2 offset = int2(index == 1 ? 0 : 1, index == 0 ? 0 : (index == 3 ? -1 : 1));
        const float2 before = TexelRange(texel - offset, u, depthRange);
        const float2 after = TexelRange(texel + offset, u, depthRange);
        around = float2(min(around.x, min(before.x, after.x)), max(around.y, max(before.y, after.y)));
        bend = max(bend, max(SmokeBend(before.x, own.x, after.x), SmokeBend(before.y, own.y, after.y)));
        slope += index < 2 ? 0.5f * abs(after.x - before.x) : 0.0f;
    }

    const float2 place = position * u.forward.w;
    const float3 ray = SmokeRay(place, u);
    const float rayLength = length(ray);
    const float3 direction = ray / rayLength;
    const PuffSums sums = SumPuffs<InFog>(place, direction, float4(own, around) * rayLength, u, source);
    const bool isFlat = SmokeOnPlane(own, bend, slope, sums.taus.xy, u.limits) ||
        around.y - around.x <= kSmokeOneDepth || SmokeShown(sums.taus.z, sums.taus.w) <= kSmokeUnseen;
    const float2 shading = ShadeFront(direction, sums.front, u, source);
    return {SmokeTexel(sums.taus.xy, shading.x, shading.y, isFlat),
        SmokeVisibleDepths(sums.visible, rayLength)};
}

fragment float4 SmokeVolume(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    PuffSource source, texture2d<float> depthRange [[texture(4)]]) {
    return TexelsAt<false>(input.position.xy, u, source, depthRange).smoke;
}

fragment SmokeTexels SmokeVolumeFog(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    PuffSource source, texture2d<float> depthRange [[texture(4)]]) {
    return TexelsAt<true>(input.position.xy, u, source, depthRange);
}

// Composite -----------------------------------------------------------------------------------------------------------

// place is that of the pixel in the viewport.
static SmokeCorners ReadCorners(float2 place, constant SmokeConstants& u, texture2d<float> smoke,
    texture2d<float> depthRange) {
    const float2 between = place / u.forward.w - 0.5f;
    const float2 corner = floor(between);
    const int2 last = int2(u.texels.xy) - 1;
    SmokeCorners corners;
    corners.weights = SmokeBilinearWeights(between - corner);
    corners.outside = SmokeOutside(between, float2(last));
    corners.isFlat = SmokeIsFlat(smoke.read(uint2(min(int2(place / u.forward.w), last))));
    for (int index = 0; index < 4; ++index) {
        const uint2 texel = uint2(clamp(int2(corner) + int2(index & 1, index >> 1), int2(0), last));
        corners.texels[index] = smoke.read(texel);
        corners.ranges[index] = depthRange.read(texel).xy;
    }
    return corners;
}

// What a composite needs to know about the fog: nothing in a view without fog.
struct NoFog {
    static constexpr constant bool kInFog = false;

    float VisibleDepth(float2, SmokeCorners, float4, float, constant SmokeConstants&) const {
        return 0.0f;
    }

    float4 Cover(float transmission, float2 shading, float, float2, constant SmokeConstants&) const {
        return SmokeOverScene(transmission, shading);
    }
};

struct FogSource {
    texture2d<float> visible [[texture(7)]];
    FogTextures<8> textures;
};

struct ViewFog {
    static constexpr constant bool kInFog = true;

    FogSource source;
    constant SmokeFogConstants& constants;
    constant FogFillConstants& fill;

    // From the texels that ReadCorners takes.
    float VisibleDepth(float2 place, SmokeCorners corners, float4 shares, float depth,
        constant SmokeConstants& u) const {
        const int2 corner = int2(floor(place / u.forward.w - 0.5f));
        SmokeVisibleCorners visible;
        for (int index = 0; index < 4; ++index) {
            const int2 texel = clamp(corner + int2(index & 1, index >> 1), int2(0), int2(u.texels.xy) - 1);
            visible.depths[index] = source.visible.read(uint2(texel)).xy;
        }
        return SmokeVisibleDepth(corners, shares, visible, depth);
    }

    float4 Cover(float transmission, float2 shading, float visibleDepth, float2 place,
        constant SmokeConstants& u) const {
        float4 grid = float4(0.0f, 0.0f, 0.0f, 1.0f);
        if (constants.kind.x != kSmokeFlatFog) {
            grid = ReadFog(FogViewPlace(place + u.viewport.xy, constants.viewport), visibleDepth, source.textures,
                fill);
        }
        return SmokeOverFoggedScene(transmission, shading, SmokeHazeAt(visibleDepth, grid, constants));
    }
};

// What the smoke puts over the scene at a depth: from the texels around the pixel or, where they do not know enough,
// from the puffs.
template<typename Fog>
static float4 SmokeBefore(float depth, float2 place, constant SmokeConstants& u, PuffSource source,
    texture2d<float> depthRange, texture2d<float> smoke, Fog fog) {
    const SmokeCorners corners = ReadCorners(place, u, smoke, depthRange);
    const SmokeKnown known = SmokeKnownTau(corners, depth, u.texels.z, u.limits);
    float tau = known.tau;
    float2 shading = SmokeShading(corners);
    float visibleDepth = fog.VisibleDepth(place, corners, known.shares, depth, u);
    if (!known.enough) {
        const float3 ray = SmokeRay(place, u);
        const float rayLength = length(ray);
        const float3 direction = ray / rayLength;
        const PuffSums sums = SumPuffs<Fog::kInFog>(place, direction, float4(depth * rayLength), u, source);
        tau = sums.taus.x;
        shading = ShadeFront(direction, sums.front, u, source);
        visibleDepth = SmokeVisibleDepths(sums.visible, rayLength).x;
    }
    return fog.Cover(SmokeTransmission(tau, shading.y), shading, visibleDepth, place, u);
}

fragment float4 SmokeCompositeSingle(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    PuffSource source, texture2d<float> depthRange [[texture(4)]], texture2d<float> smoke [[texture(5)]],
    depth2d<float> sceneDepth [[texture(6)]]) {
    const float depth = SmokeEyeDepth(sceneDepth.read(uint2(input.position.xy)), u.depthRange);
    return SmokeBefore(depth, input.position.xy - u.viewport.xy, u, source, depthRange, smoke, NoFog{});
}

fragment float4 SmokeCompositeSingleFog(SmokeVarying input [[stage_in]], constant SmokeConstants& u [[buffer(0)]],
    constant SmokeFogConstants& fog [[buffer(1)]], constant FogFillConstants& fill [[buffer(2)]], PuffSource source,
    texture2d<float> depthRange [[texture(4)]], texture2d<float> smoke [[texture(5)]],
    depth2d<float> sceneDepth [[texture(6)]], FogSource fogSource) {
    const float depth = SmokeEyeDepth(sceneDepth.read(uint2(input.position.xy)), u.depthRange);
    return SmokeBefore(depth, input.position.xy - u.viewport.xy, u, source, depthRange, smoke,
        ViewFog{fogSource, fog, fill});
}

struct SmokeSamples {
    float4 color [[color(0)]];
    uint coverage [[sample_mask]];
};

// Each draw covers one sample. Where all samples of a pixel lie on one surface, the first draw covers them all with the
// smoke before their mean depth and the others leave the pixel alone.
template<typename Fog>
static SmokeSamples CoverSamples(float2 position, int samples, constant SmokeConstants& u, PuffSource source,
    texture2d<float> depthRange, texture2d<float> smoke, depth2d_ms<float> sceneDepth, Fog fog) {
    const int own = int(u.texels.w);
    float2 range = float2(u.depthRange.w, 0.0f);
    float sum = 0.0f;
    float ownDepth = 0.0f;
    for (int index = 0; index < samples; ++index) {
        const float depth = SmokeEyeDepth(sceneDepth.read(uint2(position), uint(index)), u.depthRange);
        range = float2(min(range.x, depth), max(range.y, depth));
        sum += depth;
        ownDepth = index == own ? depth : ownDepth;
    }
    const bool together = SmokeTogether(range.x, range.y);
    SmokeSamples output{float4(0.0f, 0.0f, 0.0f, 1.0f), 0u};
    // Metal goes on after a discard, so only the others calculate anything.
    if (together && own > 0) {
        discard_fragment();
    } else {
        output.color = SmokeBefore(together ? sum / float(samples) : ownDepth, position - u.viewport.xy, u, source,
            depthRange, smoke, fog);
        output.coverage = together ? (1u << uint(samples)) - 1u : 1u << uint(own);
    }
    return output;
}

fragment SmokeSamples SmokeCompositeSamples(SmokeVarying input [[stage_in]],
    constant SmokeConstants& u [[buffer(0)]], PuffSource source, texture2d<float> depthRange [[texture(4)]],
    texture2d<float> smoke [[texture(5)]], depth2d_ms<float> sceneDepth [[texture(6)]]) {
    return CoverSamples(input.position.xy, int(u.right.w), u, source, depthRange, smoke, sceneDepth, NoFog{});
}

fragment SmokeSamples SmokeCompositeUsualSamples(SmokeVarying input [[stage_in]],
    constant SmokeConstants& u [[buffer(0)]], PuffSource source, texture2d<float> depthRange [[texture(4)]],
    texture2d<float> smoke [[texture(5)]], depth2d_ms<float> sceneDepth [[texture(6)]]) {
    return CoverSamples(input.position.xy, kSmokeUsualSamples, u, source, depthRange, smoke, sceneDepth, NoFog{});
}

fragment SmokeSamples SmokeCompositeSamplesFog(SmokeVarying input [[stage_in]],
    constant SmokeConstants& u [[buffer(0)]], constant SmokeFogConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], PuffSource source, texture2d<float> depthRange [[texture(4)]],
    texture2d<float> smoke [[texture(5)]], depth2d_ms<float> sceneDepth [[texture(6)]], FogSource fogSource) {
    return CoverSamples(input.position.xy, int(u.right.w), u, source, depthRange, smoke, sceneDepth,
        ViewFog{fogSource, fog, fill});
}

fragment SmokeSamples SmokeCompositeUsualSamplesFog(SmokeVarying input [[stage_in]],
    constant SmokeConstants& u [[buffer(0)]], constant SmokeFogConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], PuffSource source, texture2d<float> depthRange [[texture(4)]],
    texture2d<float> smoke [[texture(5)]], depth2d_ms<float> sceneDepth [[texture(6)]], FogSource fogSource) {
    return CoverSamples(input.position.xy, kSmokeUsualSamples, u, source, depthRange, smoke, sceneDepth,
        ViewFog{fogSource, fog, fill});
}
