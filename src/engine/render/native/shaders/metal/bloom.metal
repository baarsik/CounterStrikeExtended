// The passes of bloom in the order in which bloom_renderer.cpp draws them. shared/bloom.h has the formulas,
// hlsl/bloom.hlsl the same passes for the other backends.
#include "../shared/bloom.h"

static_assert(sizeof(BloomConstants) == 80, "Bloom uniform layout");

struct BloomVarying {
    float4 position [[position]];
};

// One triangle that covers the target; the scissor selects the part.
vertex BloomVarying BloomVertex(uint index [[vertex_id]]) {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return {float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f)};
}

static float3 Read(texture2d<float> source, sampler sampling, float2 place) {
    return source.sample(sampling, place, level(0.0f)).xyz;
}

// Makes the picture smaller: the mean of four filtered reads around the place. texel is the size of one of the source.
static float3 Tent(texture2d<float> source, sampler sampling, float2 place, float2 texel) {
    const float2 spread = kBloomSpread * texel;
    return (Read(source, sampling, place - spread) +
        Read(source, sampling, place + float2(spread.x, -spread.y)) +
        Read(source, sampling, place + float2(-spread.x, spread.y)) +
        Read(source, sampling, place + spread)) * 0.25f;
}

// Enlarges the picture. texel is the size of one of the source.
static float3 Smooth(texture2d<float> source, sampler sampling, float2 place, float2 texel) {
    const BloomReads reads = BloomSmoothReads(place, texel);
    const float3 upper = mix(Read(source, sampling, reads.first),
        Read(source, sampling, float2(reads.last.x, reads.first.y)), reads.weight.x);
    const float3 lower = mix(Read(source, sampling, float2(reads.first.x, reads.last.y)),
        Read(source, sampling, reads.last), reads.weight.x);
    return mix(upper, lower, reads.weight.y);
}

// Lamps of the world, before anything else is drawn over it.
fragment float4 BloomFindLamps(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> scene [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const int reads = int(u.values.x);
    float3 light = float3(0.0f);
    for (int y = 0; y < reads; ++y) {
        for (int x = 0; x < reads; ++x) {
            light += BloomLamp(Read(scene, sampling, BloomScenePlace(input.position.xy, int2(x, y), u)));
        }
    }
    return float4(light / float(reads * reads), 1.0f);
}

// What the finished view still shows of them.
fragment float4 BloomKeepVisible(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> scene [[texture(0)]], sampler sampling [[sampler(0)]],
    texture2d<float> lamps [[texture(1)]]) {
    const float3 lamp = lamps.read(uint2(input.position.xy)).xyz;
    float3 light = float3(0.0f);
    if (any(lamp > 0.0f)) {
        const int reads = int(u.values.x);
        for (int y = 0; y < reads; ++y) {
            for (int x = 0; x < reads; ++x) {
                light += BloomVisible(Read(scene, sampling, BloomScenePlace(input.position.xy, int2(x, y), u)));
            }
        }
        light = min(light / float(reads * reads), lamp);
    }
    return float4(light, 1.0f);
}

fragment float4 BloomReduce(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> larger [[texture(0)]], sampler sampling [[sampler(0)]]) {
    return float4(Tent(larger, sampling, BloomPlace(input.position.xy, u), u.texels.xy), 1.0f);
}

fragment float4 BloomMix(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> smaller [[texture(0)]], sampler sampling [[sampler(0)]],
    texture2d<float> same [[texture(1)]]) {
    return float4(u.values.y * Smooth(smaller, sampling, BloomPlace(input.position.xy, u), u.texels.xy) +
        u.values.z * same.read(uint2(input.position.xy)).xyz, 1.0f);
}

fragment float4 BloomGlow(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> mixed [[texture(0)]], sampler sampling [[sampler(0)]],
    texture2d<float> smallest [[texture(1)]]) {
    const float2 place = BloomPlace(input.position.xy, u);
    return float4(BloomLight(Smooth(mixed, sampling, place, u.texels.xy),
        Smooth(smallest, sampling, place, u.texels.zw), u.values.w), 1.0f);
}

// Over the scene, which keeps the share that the glow leaves of white.
fragment float4 BloomComposite(BloomVarying input [[stage_in]], constant BloomConstants& u [[buffer(0)]],
    texture2d<float> glows [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const float3 glow = Read(glows, sampling, BloomPlace(input.position.xy, u));
    if (!BloomShows(glow)) {
        discard_fragment();
    }
    return float4(BloomNoisy(glow, input.position.xy), 1.0f);
}
