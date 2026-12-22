// The scaled color copy of gpu_blit.cpp, for drivers that cannot use SDL's. Metal has no counterpart.
#include "bindings.hlsli"

// The caller's uniform block is this one float4, pushed to fragment slot 0. All four values are fractions of the
// whole source texture, measured from its top-left corner:
//   x, y  top-left corner of the source rectangle
//   z, w  width and height of the source rectangle
// The viewport selects the destination rectangle and the sampler selects the filter. Set the scissor as well.
cbuffer BlitConstants : register(b0, space3) {
    float4 SourceRect;
};

CSE_TEXTURE(Source, 0, space2);

struct BlitVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float2 uv : TEXCOORD0;
};

// Draw three vertices as a triangle list with no vertex buffers. The triangle covers the viewport and uv runs over it
// from (0, 0) at the top left to (1, 1) at the bottom right.
BlitVarying BlitVertex(uint index : SV_VertexID) {
    BlitVarying output;
    output.uv = float2(float((index << 1) & 2u), float(index & 2u));
    output.position = float4(output.uv.x * 2.0f - 1.0f, 1.0f - output.uv.y * 2.0f, 0.0f, 1.0f);
    return output;
}

float4 BlitFragment(BlitVarying input) : SV_Target0 {
    return Source.SampleLevel(SourceSampler, SourceRect.xy + input.uv * SourceRect.zw, 0.0f);
}
