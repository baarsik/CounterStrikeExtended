// Smoked Tactical Glass composite. shared/glass_optics.h holds the optics. Both sources have one level.
#include "effect_types.hlsli"
#include "../shared/glass_optics.h"

// GlassVertex measures the coarse level that GlassFragment also reads.
CSE_TEXTURE(Measured, 0, space0);
CSE_TEXTURE(Sharp, 0, space2);
CSE_TEXTURE(Coarse, 1, space2);

struct GlassVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float2 screen : TEXCOORD0;
    // Mean and standard deviation of the backdrop luminance behind the whole surface.
    CSE_LOCATION(1) nointerpolation float2 backdrop : TEXCOORD1;
};

// The measurement runs per vertex: every vertex of the surface quad reads the same grid of the coarse level.
GlassVarying GlassVertex(EffectInput input) {
    GlassVarying output;
    output.position = float4(input.position * vertexConstants.transform.xy + vertexConstants.transform.zw, 0.0f, 1.0f);
    output.screen = input.position;
    const float2 surface = max(vertexConstants.glassShape.zw, float2(1.0f, 1.0f));
    float sum = 0.0f;
    float sumOfSquares = 0.0f;
    [loop]
    for (int y = 0; y < kGlassMeasureGrid; ++y) {
        [loop]
        for (int x = 0; x < kGlassMeasureGrid; ++x) {
            const float2 p = vertexConstants.glassRect.xy + vertexConstants.glassRect.zw * GlassMeasureCell(x, y);
            const float luma = dot(Measured.SampleLevel(MeasuredSampler, p / surface, 0.0f).rgb, kGlassLuma);
            sum += luma;
            sumOfSquares += luma * luma;
        }
    }
    output.backdrop = GlassMeasure(sum, sumOfSquares);
    return output;
}

// Bends the backdrop towards the center near the outline and splits its channels, then frosts it.
float3 RefractedBackdrop(float2 p, float2 surface, float2 normal, float face) {
    const float2 inward = -normal * (GlassBend(face) * u.glassOptics.y);
    const float dispersion = u.glassOptics.z;
    const float3 refracted = float3(
        Sharp.SampleLevel(SharpSampler, (p + inward * (1.0f + dispersion)) / surface, 0.0f).r,
        Sharp.SampleLevel(SharpSampler, (p + inward) / surface, 0.0f).g,
        Sharp.SampleLevel(SharpSampler, (p + inward * (1.0f - dispersion)) / surface, 0.0f).b);
    const float3 frosted = Coarse.SampleLevel(CoarseSampler, p / surface, 0.0f).rgb;
    return lerp(refracted, frosted, u.glassTone.z * face);
}

float4 GlassFragment(GlassVarying input) : SV_Target0 {
    const float2 p = input.screen;
    const float2 halfSize = u.glassRect.zw * 0.5f;
    const float3 field = GlassSquircle(p - (u.glassRect.xy + halfSize), halfSize, u.glassShape.x, u.glassShape.y);
    // One device pixel of coverage ramp at any surface-to-drawable scale. fwidth may use one derivative for a whole
    // block of four pixels, which doubles the ramp at the corners and lets the scene show through there.
    const float ramp = abs(ddx_fine(field.x)) + abs(ddy_fine(field.x));
    const float coverage = clamp(0.5f - field.x / max(ramp, 1.0e-3f), 0.0f, 1.0f);
    if (coverage <= 0.0f) {
        discard;
    }
    const float alpha = coverage * GlassOpacity(p.y, u.glassRect, u.glassFade.xy);
    const float2 surface = max(u.glassShape.zw, float2(1.0f, 1.0f));
    const float tint = u.glassTone.x;
    const float ceiling = u.glassTone.y;
    float3 rgb;
    [branch]
    if (u.glassTone.w < 0.5f) {
        rgb = Sharp.SampleLevel(SharpSampler, p / surface, 0.0f).rgb * tint;
        if (ceiling > 0.0f) {
            rgb = min(rgb, float3(ceiling, ceiling, ceiling));
        }
    } else {
        const float depth = max(-field.x, 0.0f);
        const float face = clamp(depth / max(u.glassOptics.x, 1.0e-3f), 0.0f, 1.0f);
        const float3 backdrop = GlassVibrancy(RefractedBackdrop(p, surface, field.yz, face));
        const float3 faceColor = GlassFaceColor(backdrop, input.backdrop, tint, ceiling);
        const float3 edgeColor = GlassEdgeColor(backdrop, tint, ceiling);
        const float rim = GlassRim(field.yz, depth, input.backdrop.x, u.glassOptics.w, u.glassFade.z);
        rgb = min(lerp(faceColor, edgeColor, 1.0f - face) + kGlassRimColor * rim, float3(1.0f, 1.0f, 1.0f));
    }
    return float4(rgb, alpha);
}
