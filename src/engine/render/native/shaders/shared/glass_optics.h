// Smoked Tactical Glass composite. Mirrors vgui_glass_optics.h (ported from rust-glass, MIT; see
// LICENSES/MIT.txt) and the OpenGL program in vgui_background_blur_gl.cpp.
#ifndef CSE_SHADER_GLASS_OPTICS_H
#define CSE_SHADER_GLASS_OPTICS_H

#include "shader_language.h"

// Policy constants that have no uniform slot; each names the C++ constant it mirrors.
CSE_CONSTANT float3 kGlassLuma = float3(0.299f, 0.587f, 0.114f); // GlassLumaRed, GlassLumaGreen, GlassLumaBlue
CSE_CONSTANT int kGlassMeasureGrid = 8; // GlassMeasureGrid
CSE_CONSTANT float kGlassEdgeGain = 2.5f; // GlassEdgeGain
CSE_CONSTANT float kGlassEdgeCeiling = 0.6f; // GlassEdgeCeiling
CSE_CONSTANT float kGlassExposureSpread = 1.5f; // GlassExposureSpread
CSE_CONSTANT float kGlassMinimumBrightness = 1.0e-3f; // MinimumGlassBrightness
CSE_CONSTANT float kGlassShadowShare = 0.25f; // GlassShadowShare
CSE_CONSTANT float kGlassVibrancy = 1.4f; // GlassVibrancy
CSE_CONSTANT float2 kGlassLight = float2(-0.6f, -0.8f); // GlassLightX, GlassLightY
CSE_CONSTANT float kGlassRimAmbient = 0.3f; // GlassRimAmbient
CSE_CONSTANT float kGlassRimBackGlint = 0.3f; // GlassRimBackGlint
CSE_CONSTANT float kGlassRimDarkScale = 1.25f; // GlassRimDarkScale
CSE_CONSTANT float kGlassRimBrightScale = 0.6f; // GlassRimBrightScale
CSE_CONSTANT float kGlassRimBrightMean = 0.5f; // GlassRimBrightMean
CSE_CONSTANT float3 kGlassRimColor = float3(235.0f, 232.0f, 226.0f) / 255.0f; // Text

// Center of a cell of the measuring grid, as a fraction of the glass rectangle.
float2 GlassMeasureCell(int x, int y) {
    return (float2(float(x), float(y)) + 0.5f) / float(kGlassMeasureGrid);
}

// Mean and standard deviation from the grid's sums.
float2 GlassMeasure(float sum, float sumOfSquares) {
    const float count = float(kGlassMeasureGrid * kGlassMeasureGrid);
    const float mean = sum / count;
    return float2(mean, sqrt(max(sumOfSquares / count - mean * mean, 0.0f)));
}

// GlassSquircle: x = signed distance, yz = outward normal.
float3 GlassSquircle(float2 p, float2 halfSize, float radius, float power) {
    const float r = max(min(radius, min(halfSize.x, halfSize.y)), 1.0e-3f);
    const float2 s = float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
    const float2 q = abs(p) - (halfSize - r);
    float3 field;
    if (q.x > 0.0f && q.y > 0.0f) {
        const float2 scaled = q / r;
        const float l = PositivePow(PositivePow(scaled.x, power) + PositivePow(scaled.y, power), 1.0f / power);
        const float k = PositivePow(l, 1.0f - power);
        const float2 g = float2(PositivePow(scaled.x, power - 1.0f), PositivePow(scaled.y, power - 1.0f)) * k / r;
        const float gradientLength = max(length(g), 1.0e-5f);
        field = float3((l - 1.0f) / gradientLength, s * g / gradientLength);
    } else {
        const float2 e = q - r;
        field = e.x > e.y ? float3(e.x, s.x, 0.0f) : float3(e.y, 0.0f, s.y);
    }
    return field;
}

// GlassBend
float GlassBend(float face) {
    const float rim = 1.0f - clamp(face, 0.0f, 1.0f);
    return 1.0f - sqrt(max(0.0f, 1.0f - rim * rim));
}

// BackdropOpacity. fade is the opacity at the top and at the bottom.
float GlassOpacity(float y, float4 rect, float2 fade) {
    const float position = clamp((y - rect.y) / max(rect.w, 1.0f), 0.0f, 1.0f);
    return lerp(fade.x, fade.y, position * position * (3.0f - 2.0f * position));
}

// GlassVibrancy
float3 GlassVibrancy(float3 color) {
    const float luma = dot(color, kGlassLuma);
    return max(lerp(float3(luma, luma, luma), color, kGlassVibrancy), 0.0f);
}

// GlassExposureFor and GlassFace. measured is the vertex shader's mean and deviation.
float3 GlassFaceColor(float3 backdrop, float2 measured, float tint, float ceiling) {
    float3 result = backdrop * tint;
    if (ceiling > 0.0f) {
        const float spread = kGlassExposureSpread * measured.y;
        const float bright = max(measured.x + spread, kGlassMinimumBrightness);
        const float gain = min(tint, ceiling / bright);
        const float slope = clamp(ceiling * (1.0f - kGlassShadowShare) / max(2.0f * spread, kGlassMinimumBrightness),
            gain, tint);
        // The exposure maps luminance; the colour is scaled as a whole, with no channel past the ceiling, so
        // clipping never shifts its hue.
        const float luma = max(dot(backdrop, kGlassLuma), kGlassMinimumBrightness);
        const float target = clamp(min(luma * tint, ceiling + (luma - bright) * slope), 0.0f, ceiling);
        const float peak = max(max(backdrop.r, backdrop.g), max(backdrop.b, kGlassMinimumBrightness));
        result = backdrop * min(target / luma, ceiling / peak);
    }
    return result;
}

float3 GlassEdgeColor(float3 backdrop, float tint, float ceiling) {
    const float limit = ceiling > 0.0f ? max(kGlassEdgeCeiling, ceiling) : 1.0f;
    return min(backdrop * min(1.0f, tint * kGlassEdgeGain), float3(limit, limit, limit));
}

// GlassRimScale and the light along the outline. depth is the distance inside the outline.
float GlassRim(float2 normal, float depth, float mean, float strength, float width) {
    const float scale = lerp(kGlassRimDarkScale, kGlassRimBrightScale,
        clamp(mean / kGlassRimBrightMean, 0.0f, 1.0f));
    const float facing = dot(normal, normalize(kGlassLight));
    return strength * scale * exp(-depth / max(width, 1.0e-3f)) *
        (kGlassRimAmbient + (1.0f - kGlassRimAmbient) * max(facing, 0.0f) + kGlassRimBackGlint * max(-facing, 0.0f));
}

#endif
