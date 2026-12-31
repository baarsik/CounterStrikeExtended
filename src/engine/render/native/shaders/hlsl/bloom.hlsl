// The passes of bloom in the order in which bloom_renderer.cpp draws them. shared/bloom.h has the formulas.
#include "bindings.hlsli"
#include "fog_grid.hlsli"
#include "../shared/bloom.h"

cbuffer BloomFragmentConstants : register(b0, space3) {
    BloomConstants u;
};

cbuffer BloomFogFragmentConstants : register(b1, space3) {
    SmokeFogConstants fog;
};

cbuffer BloomFogRestConstants : register(b2, space3) {
    FogFillConstants fogFill;
};

// One triangle that covers the target; the scissor selects the part.
float4 BloomVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f);
}

// Lamps ---------------------------------------------------------------------------------------------------------------

struct BloomLampVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float4 edge : TEXCOORD0;
    CSE_LOCATION(1) float4 plane : TEXCOORD1;
    CSE_LOCATION(2) float4 most : TEXCOORD2;
};

BloomLampVarying BloomLampVertex(CSE_LOCATION(0) float2 position : TEXCOORD0,
    CSE_LOCATION(1) float4 edge : TEXCOORD1, CSE_LOCATION(2) float4 plane : TEXCOORD2,
    CSE_LOCATION(3) float4 most : TEXCOORD3) {
    BloomLampVarying output;
    output.position = float4(position, 0.0f, 1.0f);
    output.edge = edge;
    output.plane = plane;
    output.most = most;
    return output;
}

CSE_TEXTURE(Scene, 0, space2);
CSE_TEXTURE_TYPED(Texture2DMS<float>, SceneDepthSamples, 1, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, SceneDepth, 1, space2);
CSE_TEXTURE(Found, 2, space2);
CSE_FOG_TEXTURES(FogGrid, 3, 4, 5);

BloomLamp LampOf(BloomLampVarying input) {
    BloomLamp lamp;
    lamp.edge = input.edge;
    lamp.plane = input.plane;
    lamp.most = input.most;
    return lamp;
}

float4 ReadScene(float2 place) {
    return Scene.SampleLevel(SceneSampler, place * u.scene.zw, 0.0f);
}

BloomSight ReadLampSamples(float2 position, BloomLamp lamp) {
    const float nearestShown = BloomNearestShown(lamp);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    float all = 0.0f;
    float most = 0.0f;
    [unroll] for (int y = 0; y < kBloomReads; ++y) {
        [unroll] for (int x = 0; x < kBloomReads; ++x) {
            const float2 place = BloomScenePlace(position, int2(x, y), lamp, u);
            const int2 samples = BloomSamples(int2(x, y), lamp, u);
            float shown = 0.0f;
            [loop] for (int index = 0; index < samples.y; ++index) {
                const float depth = SceneDepthSamples.Load(int2(place), samples.x + index);
                shown += BloomIsShown(depth, nearestShown, u) ? 1.0f : 0.0f;
            }
            most += float(samples.y);
            all += shown;
            weight += shown * shown;
            sum += shown * shown * ReadScene(place);
        }
    }
    return BloomSeen(sum, weight, all, most);
}

BloomSight ReadLampSingle(float2 position, BloomLamp lamp) {
    const float nearestShown = BloomNearestShown(lamp);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    float all = 0.0f;
    [unroll] for (int y = 0; y < kBloomReads; ++y) {
        [unroll] for (int x = 0; x < kBloomReads; ++x) {
            const float2 place = BloomScenePlace(position, int2(x, y), lamp, u);
            const float shown = BloomIsShown(SceneDepth.Load(int3(int2(place), 0)), nearestShown, u) ? 1.0f : 0.0f;
            all += shown;
            weight += shown * shown;
            sum += shown * shown * ReadScene(place);
        }
    }
    return BloomSeen(sum, weight, all, float(kBloomReads * kBloomReads));
}

// The color of the lamps before anything is drawn over them.
float4 BloomFindLampsSamples(BloomLampVarying input) : SV_Target0 {
    const BloomLamp lamp = LampOf(input);
    return BloomFound(ReadLampSamples(input.position.xy, lamp), BloomCoverage(lamp, u));
}

float4 BloomFindLampsSingle(BloomLampVarying input) : SV_Target0 {
    const BloomLamp lamp = LampOf(input);
    return BloomFound(ReadLampSingle(input.position.xy, lamp), BloomCoverage(lamp, u));
}

float4 LightOf(float2 position, BloomLamp lamp, float4 found, BloomSight finished) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    [branch] if (finished.shown > 0.0f) {
        float3 early = min(finished.color.xyz, lamp.most.xyz);
        float clear = 1.0f;
        [branch] if (!BloomIsLate(lamp)) {
            early = found.xyz / max(found.w, kBloomLeast);
            clear = BloomClear(early, finished.color.xyz);
        }
        const float depth = BloomDepth(lamp);
        float4 grid = float4(0.0f, 0.0f, 0.0f, 1.0f);
        [branch] if (fog.kind.x == kSmokeMatchedFog || fog.kind.x == kSmokeFreeFog) {
            const float2 place = u.scene.xy + position * u.lamps.x;
            grid = ReadFog(FogViewPlace(place, fog.viewport), depth, CSE_FOG_TEXTURE_ARGUMENTS(FogGrid), fogFill);
        }
        light = BloomLight(early, SmokeHazeAt(depth, grid, fog)) *
            (clear * BloomThroughSmoke(finished.color.w) * finished.shown * BloomCoverage(lamp, u) *
                BloomInView(position, u) * lamp.plane.w);
    }
    return float4(light, 1.0f);
}

// The light of the lamps that the finished view still shows.
float4 BloomShowLampsSamples(BloomLampVarying input) : SV_Target0 {
    const BloomLamp lamp = LampOf(input);
    const float4 found = Found.Load(int3(input.position.xy, 0));
    BloomSight finished;
    finished.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
    finished.shown = 0.0f;
    [branch] if (BloomCanShow(lamp, found)) {
        finished = ReadLampSamples(input.position.xy, lamp);
    }
    return LightOf(input.position.xy, lamp, found, finished);
}

float4 BloomShowLampsSingle(BloomLampVarying input) : SV_Target0 {
    const BloomLamp lamp = LampOf(input);
    const float4 found = Found.Load(int3(input.position.xy, 0));
    BloomSight finished;
    finished.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
    finished.shown = 0.0f;
    [branch] if (BloomCanShow(lamp, found)) {
        finished = ReadLampSingle(input.position.xy, lamp);
    }
    return LightOf(input.position.xy, lamp, found, finished);
}

// Smaller and larger pictures -----------------------------------------------------------------------------------------

CSE_TEXTURE(Light, 0, space2);
CSE_TEXTURE(Same, 1, space2);

// place is in texels.
float3 ReadLight(float2 place) {
    return Light.SampleLevel(LightSampler, place * u.texels.zw, 0.0f).xyz * BloomInside(place, u.texels.xy);
}

float3 SmoothLight(float2 place) {
    const BloomReads reads = BloomSmoothReads(place);
    const float3 upper = lerp(ReadLight(reads.first), ReadLight(float2(reads.last.x, reads.first.y)), reads.weight.x);
    const float3 lower = lerp(ReadLight(float2(reads.first.x, reads.last.y)), ReadLight(reads.last), reads.weight.x);
    return lerp(upper, lower, reads.weight.y);
}

float4 BloomReduce(float4 position : SV_Position) : SV_Target0 {
    const float2 place = position.xy * 2.0f;
    return float4((ReadLight(place - kBloomSpread) + ReadLight(place + float2(kBloomSpread, -kBloomSpread)) +
        ReadLight(place + float2(-kBloomSpread, kBloomSpread)) + ReadLight(place + kBloomSpread)) * 0.25f, 1.0f);
}

float4 BloomMix(float4 position : SV_Position) : SV_Target0 {
    return float4(u.values.x * SmoothLight(position.xy * 0.5f) +
        u.values.y * Same.Load(int3(position.xy, 0)).xyz, 1.0f);
}

// Over the scene, which keeps the share that the glow leaves of white.
float4 BloomComposite(float4 position : SV_Position) : SV_Target0 {
    const float3 glow = BloomGlow(SmoothLight((position.xy - u.scene.xy) / u.values.z), u.values.w);
    if (!BloomShows(glow)) {
        discard;
    }
    return float4(BloomNoisy(glow, position.xy), 1.0f);
}
