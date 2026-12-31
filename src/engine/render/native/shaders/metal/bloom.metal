// The passes of bloom in the order in which bloom_renderer.cpp draws them. shared/bloom.h has the formulas,
// hlsl/bloom.hlsl the same passes for the other backends.
#include "fog_grid.h"
#include "../shared/bloom.h"

static_assert(sizeof(BloomConstants) == 96, "Bloom uniform layout");

struct BloomVarying {
    float4 position [[position]];
};

// One triangle that covers the target; the scissor selects the part.
vertex BloomVarying BloomVertex(uint index [[vertex_id]]) {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return {float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f)};
}

// Lamps ---------------------------------------------------------------------------------------------------------------

struct BloomLampInput {
    float2 position [[attribute(0)]];
    float4 edge [[attribute(1)]];
    float4 plane [[attribute(2)]];
    float4 most [[attribute(3)]];
};

struct BloomLampVarying {
    float4 position [[position]];
    float4 edge;
    float4 plane;
    float4 most;
};

vertex BloomLampVarying BloomLampVertex(BloomLampInput input [[stage_in]]) {
    return {float4(input.position, 0.0f, 1.0f), input.edge, input.plane, input.most};
}

struct BloomScene {
    texture2d<float> color [[texture(0)]];
    sampler sampling [[sampler(0)]];
};

struct SampledDepth {
    depth2d_ms<float> texture;

    // How many of these samples of a pixel show the lamp.
    float Shown(uint2 pixel, int2 samples, float nearestShown, constant BloomConstants& u) const {
        float shown = 0.0f;
        for (int index = 0; index < samples.y; ++index) {
            shown += BloomIsShown(texture.read(pixel, uint(samples.x + index)), nearestShown, u) ? 1.0f : 0.0f;
        }
        return shown;
    }
};

struct SingleDepth {
    depth2d<float> texture;

    float Shown(uint2 pixel, int2, float nearestShown, constant BloomConstants& u) const {
        return BloomIsShown(texture.read(pixel), nearestShown, u) ? 1.0f : 0.0f;
    }
};

template<typename Depth>
static BloomSight ReadLamp(float2 position, BloomLamp lamp, constant BloomConstants& u, BloomScene scene, Depth depth) {
    const float nearestShown = BloomNearestShown(lamp);
    float4 sum = float4(0.0f);
    float weight = 0.0f;
    float all = 0.0f;
    float most = 0.0f;
    for (int y = 0; y < kBloomReads; ++y) {
        for (int x = 0; x < kBloomReads; ++x) {
            const float2 place = BloomScenePlace(position, int2(x, y), lamp, u);
            const int2 samples = BloomSamples(int2(x, y), lamp, u);
            const float shown = depth.Shown(uint2(place), samples, nearestShown, u);
            most += float(samples.y);
            if (shown > 0.0f) {
                all += shown;
                weight += shown * shown;
                sum += shown * shown * scene.color.sample(scene.sampling, place * u.scene.zw, level(0.0f));
            }
        }
    }
    return BloomSeen(sum, weight, all, most);
}

static BloomLamp LampOf(BloomLampVarying input) {
    return {input.edge, input.plane, input.most};
}

// The color of the lamps before anything is drawn over them.
fragment float4 BloomFindLampsSamples(BloomLampVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    BloomScene scene, depth2d_ms<float> sceneDepth [[texture(1)]]) {
    const BloomLamp lamp = LampOf(input);
    return BloomFound(ReadLamp(input.position.xy, lamp, u, scene, SampledDepth{sceneDepth}), BloomCoverage(lamp, u));
}

fragment float4 BloomFindLampsSingle(BloomLampVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    BloomScene scene, depth2d<float> sceneDepth [[texture(1)]]) {
    const BloomLamp lamp = LampOf(input);
    return BloomFound(ReadLamp(input.position.xy, lamp, u, scene, SingleDepth{sceneDepth}), BloomCoverage(lamp, u));
}

struct BloomBefore {
    texture2d<float> found [[texture(2)]];
    FogTextures<3> fog;
};

template<typename Depth>
static float4 LightOf(float2 position, BloomLamp lamp, constant BloomConstants& u, constant SmokeFogConstants& fog,
    constant FogFillConstants& fill, BloomScene scene, Depth sceneDepth, BloomBefore before) {
    const float4 found = before.found.read(uint2(position));
    if (!BloomCanShow(lamp, found)) {
        return float4(0.0f);
    }
    const BloomSight finished = ReadLamp(position, lamp, u, scene, sceneDepth);
    if (finished.shown <= 0.0f) {
        return float4(0.0f);
    }
    const float3 color = finished.color.xyz;
    float3 early = min(color, lamp.most.xyz);
    float clear = 1.0f;
    if (!BloomIsLate(lamp)) {
        early = found.xyz / max(found.w, kBloomLeast);
        clear = BloomClear(early, color);
    }
    const float depth = BloomDepth(lamp);
    float4 grid = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (fog.kind.x == kSmokeMatchedFog || fog.kind.x == kSmokeFreeFog) {
        const float2 place = u.scene.xy + position * u.lamps.x;
        grid = ReadFog(FogViewPlace(place, fog.viewport), depth, before.fog, fill);
    }
    const float share = clear * BloomThroughSmoke(finished.color.w) * finished.shown * BloomCoverage(lamp, u) *
        BloomInView(position, u) * lamp.plane.w;
    return float4(BloomLight(early, SmokeHazeAt(depth, grid, fog)) * share, 1.0f);
}

// The light of the lamps that the finished view still shows.
fragment float4 BloomShowLampsSamples(BloomLampVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    constant SmokeFogConstants& fog [[buffer(1)]], constant FogFillConstants& fill [[buffer(2)]], BloomScene scene,
    depth2d_ms<float> sceneDepth [[texture(1)]], BloomBefore before) {
    return LightOf(input.position.xy, LampOf(input), u, fog, fill, scene, SampledDepth{sceneDepth}, before);
}

fragment float4 BloomShowLampsSingle(BloomLampVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    constant SmokeFogConstants& fog [[buffer(1)]], constant FogFillConstants& fill [[buffer(2)]], BloomScene scene,
    depth2d<float> sceneDepth [[texture(1)]], BloomBefore before) {
    return LightOf(input.position.xy, LampOf(input), u, fog, fill, scene, SingleDepth{sceneDepth}, before);
}

// Smaller and larger pictures -----------------------------------------------------------------------------------------

// place is in texels.
static float3 Read(texture2d<float> source, sampler sampling, float2 place, constant BloomConstants& u) {
    return source.sample(sampling, place * u.texels.zw, level(0.0f)).xyz * BloomInside(place, u.texels.xy);
}

static float3 Smooth(texture2d<float> source, sampler sampling, float2 place, constant BloomConstants& u) {
    const BloomReads reads = BloomSmoothReads(place);
    const float3 upper = mix(Read(source, sampling, reads.first, u),
        Read(source, sampling, float2(reads.last.x, reads.first.y), u), reads.weight.x);
    const float3 lower = mix(Read(source, sampling, float2(reads.first.x, reads.last.y), u),
        Read(source, sampling, reads.last, u), reads.weight.x);
    return mix(upper, lower, reads.weight.y);
}

fragment float4 BloomReduce(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> larger [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const float2 place = input.position.xy * 2.0f;
    return float4((Read(larger, sampling, place - kBloomSpread, u) +
        Read(larger, sampling, place + float2(kBloomSpread, -kBloomSpread), u) +
        Read(larger, sampling, place + float2(-kBloomSpread, kBloomSpread), u) +
        Read(larger, sampling, place + kBloomSpread, u)) * 0.25f, 1.0f);
}

fragment float4 BloomMix(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> smaller [[texture(0)]], sampler sampling [[sampler(0)]],
    texture2d<float> same [[texture(1)]]) {
    return float4(u.values.x * Smooth(smaller, sampling, input.position.xy * 0.5f, u) +
        u.values.y * same.read(uint2(input.position.xy)).xyz, 1.0f);
}

// Over the scene, which keeps the share that the glow leaves of white.
fragment float4 BloomComposite(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> light [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const float2 place = (input.position.xy - u.scene.xy) / u.values.z;
    const float3 glow = BloomGlow(Smooth(light, sampling, place, u), u.values.w);
    if (!BloomShows(glow)) {
        discard_fragment();
    }
    return float4(BloomNoisy(glow, input.position.xy), 1.0f);
}
