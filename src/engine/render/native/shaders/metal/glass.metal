// Smoked Tactical Glass composite. shared/glass_optics.h holds the optics.
#include "effect_types.h"
#include "../shared/glass_optics.h"

struct GlassVarying {
    float4 position [[position]];
    float2 screen;
    // Mean and standard deviation of the backdrop luminance behind the whole surface.
    float2 backdrop [[flat]];
};

// The measurement runs per vertex: every vertex of the surface quad reads the same grid of the coarse level.
vertex GlassVarying GlassVertex(EffectInput input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> coarse [[texture(0)]], sampler sampling [[sampler(0)]]) {
    GlassVarying output;
    output.position = float4(input.position * u.transform.xy + u.transform.zw, 0, 1);
    output.screen = input.position;
    const float2 surface = max(u.glassShape.zw, float2(1.0f));
    float sum = 0.0f;
    float sumOfSquares = 0.0f;
    for (int y = 0; y < kGlassMeasureGrid; ++y) {
        for (int x = 0; x < kGlassMeasureGrid; ++x) {
            const float2 p = u.glassRect.xy + u.glassRect.zw * GlassMeasureCell(x, y);
            const float luma = dot(coarse.sample(sampling, p / surface, level(0.0f)).rgb, kGlassLuma);
            sum += luma;
            sumOfSquares += luma * luma;
        }
    }
    output.backdrop = GlassMeasure(sum, sumOfSquares);
    return output;
}

// Bends the backdrop towards the center near the outline and splits its channels, then frosts it.
float3 RefractedBackdrop(float2 p, float2 surface, float2 normal, float face, constant EffectConstants& u,
    texture2d<float> sharp, sampler sharpSampling, texture2d<float> coarse, sampler coarseSampling) {
    const float2 inward = -normal * (GlassBend(face) * u.glassOptics.y);
    const float dispersion = u.glassOptics.z;
    const float3 refracted = float3(
        sharp.sample(sharpSampling, (p + inward * (1.0f + dispersion)) / surface).r,
        sharp.sample(sharpSampling, (p + inward) / surface).g,
        sharp.sample(sharpSampling, (p + inward * (1.0f - dispersion)) / surface).b);
    const float3 frosted = coarse.sample(coarseSampling, p / surface).rgb;
    return mix(refracted, frosted, u.glassTone.z * face);
}

fragment float4 GlassFragment(GlassVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> sharp [[texture(0)]], sampler sharpSampling [[sampler(0)]],
    texture2d<float> coarse [[texture(1)]], sampler coarseSampling [[sampler(1)]]) {
    const float2 p = input.screen;
    const float2 halfSize = u.glassRect.zw * 0.5f;
    const float3 field = GlassSquircle(p - (u.glassRect.xy + halfSize), halfSize, u.glassShape.x, u.glassShape.y);
    // One device pixel of coverage ramp at any surface-to-drawable scale.
    const float coverage = clamp(0.5f - field.x / max(fwidth(field.x), 1.0e-3f), 0.0f, 1.0f);
    if (coverage <= 0.0f) {
        discard_fragment();
    }
    const float alpha = coverage * GlassOpacity(p.y, u.glassRect, u.glassFade.xy);
    const float2 surface = max(u.glassShape.zw, float2(1.0f));
    const float tint = u.glassTone.x;
    const float ceiling = u.glassTone.y;
    if (u.glassTone.w < 0.5f) {
        const float3 flatColor = sharp.sample(sharpSampling, p / surface).rgb * tint;
        return float4(ceiling > 0.0f ? min(flatColor, float3(ceiling)) : flatColor, alpha);
    }
    const float depth = max(-field.x, 0.0f);
    const float face = clamp(depth / max(u.glassOptics.x, 1.0e-3f), 0.0f, 1.0f);
    const float3 backdrop = GlassVibrancy(RefractedBackdrop(p, surface, field.yz, face, u,
        sharp, sharpSampling, coarse, coarseSampling));
    const float3 faceColor = GlassFaceColor(backdrop, input.backdrop, tint, ceiling);
    const float3 edgeColor = GlassEdgeColor(backdrop, tint, ceiling);
    const float rim = GlassRim(field.yz, depth, input.backdrop.x, u.glassOptics.w, u.glassFade.z);
    const float3 rgb = min(mix(faceColor, edgeColor, 1.0f - face) + kGlassRimColor * rim, float3(1.0f));
    return float4(rgb, alpha);
}
