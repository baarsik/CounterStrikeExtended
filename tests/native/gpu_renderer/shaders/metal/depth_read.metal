// Metal's version of hlsl/depth_read.hlsl. The build compiles it.
#include <metal_stdlib>

using namespace metal;

struct Varying {
    float4 position [[position]];
};

vertex Varying DepthReadVertex(uint index [[vertex_id]]) {
    const float2 corner = float2((index << 1) & 2, index & 2);
    return {float4(corner * 2 - 1, 0, 1)};
}

fragment float4 ReadDepthSamplesFragment(Varying input [[stage_in]], depth2d_ms<float> depth [[texture(0)]]) {
    const uint2 pixel = uint2(input.position.xy);
    return float4(depth.read(pixel, 0), depth.read(pixel, 1), depth.read(pixel, 2), depth.read(pixel, 3));
}

fragment float4 ReadDepthSingleFragment(Varying input [[stage_in]], depth2d<float> depth [[texture(0)]]) {
    return float4(depth.read(uint2(input.position.xy)));
}

fragment float4 BlendDepthSamplesFragment(Varying input [[stage_in]], uint index [[sample_id]],
    depth2d_ms<float> depth [[texture(0)]]) {
    return float4(1, 1, 1, depth.read(uint2(input.position.xy), index));
}

fragment float4 BlendDepthSingleFragment(Varying input [[stage_in]], depth2d<float> depth [[texture(0)]]) {
    return float4(1, 1, 1, depth.read(uint2(input.position.xy)));
}
