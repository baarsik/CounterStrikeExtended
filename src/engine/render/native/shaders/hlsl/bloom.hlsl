// The passes of bloom in the order in which bloom_renderer.cpp draws them. shared/bloom.h has the formulas.
#include "bindings.hlsli"
#include "../shared/bloom.h"

cbuffer BloomFragmentConstants : register(b0, space3) {
    BloomConstants u;
};

// The passes give them other names.
CSE_TEXTURE(First, 0, space2);
CSE_TEXTURE(Second, 1, space2);

// One triangle that covers the target; the scissor selects the part.
float4 BloomVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f);
}

float3 ReadFirst(float2 place) {
    return First.SampleLevel(FirstSampler, place, 0.0f).xyz;
}

float3 ReadSecond(float2 place) {
    return Second.SampleLevel(SecondSampler, place, 0.0f).xyz;
}

// Makes a picture smaller: the mean of four filtered reads around the place.
float3 TentOfFirst(float2 place) {
    const float2 spread = kBloomSpread * u.texels.xy;
    return (ReadFirst(place - spread) + ReadFirst(place + float2(spread.x, -spread.y)) +
        ReadFirst(place + float2(-spread.x, spread.y)) + ReadFirst(place + spread)) * 0.25f;
}

// Both enlarge a picture.
float3 SmoothFirst(float2 place) {
    const BloomReads reads = BloomSmoothReads(place, u.texels.xy);
    const float3 upper = lerp(ReadFirst(reads.first), ReadFirst(float2(reads.last.x, reads.first.y)), reads.weight.x);
    const float3 lower = lerp(ReadFirst(float2(reads.first.x, reads.last.y)), ReadFirst(reads.last), reads.weight.x);
    return lerp(upper, lower, reads.weight.y);
}

float3 SmoothSecond(float2 place) {
    const BloomReads reads = BloomSmoothReads(place, u.texels.zw);
    const float3 upper = lerp(ReadSecond(reads.first), ReadSecond(float2(reads.last.x, reads.first.y)),
        reads.weight.x);
    const float3 lower = lerp(ReadSecond(float2(reads.first.x, reads.last.y)), ReadSecond(reads.last),
        reads.weight.x);
    return lerp(upper, lower, reads.weight.y);
}

// Lamps of the world, before anything else is drawn over it. Reads the scene.
float4 BloomFindLamps(float4 position : SV_Position) : SV_Target0 {
    const int reads = int(u.values.x);
    float3 light = float3(0.0f, 0.0f, 0.0f);
    [loop] for (int y = 0; y < reads; ++y) {
        [loop] for (int x = 0; x < reads; ++x) {
            light += BloomLamp(ReadFirst(BloomScenePlace(position.xy, int2(x, y), u)));
        }
    }
    return float4(light / float(reads * reads), 1.0f);
}

// What the finished view still shows of them. Reads the scene and the lamps.
float4 BloomKeepVisible(float4 position : SV_Position) : SV_Target0 {
    const float3 lamp = Second.Load(int3(position.xy, 0)).xyz;
    float3 light = float3(0.0f, 0.0f, 0.0f);
    [branch] if (any(lamp > 0.0f)) {
        const int reads = int(u.values.x);
        [loop] for (int y = 0; y < reads; ++y) {
            [loop] for (int x = 0; x < reads; ++x) {
                light += BloomVisible(ReadFirst(BloomScenePlace(position.xy, int2(x, y), u)));
            }
        }
        light = min(light / float(reads * reads), lamp);
    }
    return float4(light, 1.0f);
}

// Reads the level before.
float4 BloomReduce(float4 position : SV_Position) : SV_Target0 {
    return float4(TentOfFirst(BloomPlace(position.xy, u)), 1.0f);
}

// Reads the smaller picture and the level that has the size of the target.
float4 BloomMix(float4 position : SV_Position) : SV_Target0 {
    return float4(u.values.y * SmoothFirst(BloomPlace(position.xy, u)) +
        u.values.z * Second.Load(int3(position.xy, 0)).xyz, 1.0f);
}

// Reads the mixed picture and the smallest level.
float4 BloomGlow(float4 position : SV_Position) : SV_Target0 {
    const float2 place = BloomPlace(position.xy, u);
    return float4(BloomLight(SmoothFirst(place), SmoothSecond(place), u.values.w), 1.0f);
}

// Over the scene, which keeps the share that the glow leaves of white. Reads the glow.
float4 BloomComposite(float4 position : SV_Position) : SV_Target0 {
    const float3 glow = ReadFirst(BloomPlace(position.xy, u));
    if (!BloomShows(glow)) {
        discard;
    }
    return float4(BloomNoisy(glow, position.xy), 1.0f);
}
