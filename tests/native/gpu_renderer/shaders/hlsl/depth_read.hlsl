// Read the scene's depth for depth_tests.cpp. compile_shaders.py builds this file and explains when to run it.
#include "bindings.hlsli"

CSE_TEXTURE_TYPED(Texture2DMS<float>, DepthSamples, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float>, DepthSingle, 0, space2);

// One triangle that covers the target.
float4 DepthReadVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2((index << 1) & 2, index & 2);
    return float4(corner * 2 - 1, 0, 1);
}

float4 ReadDepthSamplesFragment(float4 position : SV_Position) : SV_Target0 {
    const int2 pixel = int2(position.xy);
    return float4(DepthSamples.Load(pixel, 0), DepthSamples.Load(pixel, 1), DepthSamples.Load(pixel, 2),
        DepthSamples.Load(pixel, 3));
}

float4 ReadDepthSingleFragment(float4 position : SV_Position) : SV_Target0 {
    return DepthSingle.Load(int3(position.xy, 0)).xxxx;
}

// White whose opacity is the depth of the covered sample.
float4 BlendDepthSamplesFragment(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target0 {
    return float4(1, 1, 1, DepthSamples.Load(int2(position.xy), int(index)));
}

float4 BlendDepthSingleFragment(float4 position : SV_Position) : SV_Target0 {
    return float4(1, 1, 1, DepthSingle.Load(int3(position.xy, 0)));
}
