// Analytic radar primitives: each quad carries its shape in vertex attributes.
#include "effect_types.hlsli"
#include "../shared/radar_shapes.h"

CSE_TEXTURE(Atlas, 0, space2);

float4 RadarPrimitive(EffectVarying input) : SV_Target0 {
    const float kind = input.shape.x;
    const float feather = input.shape.y;
    const float radius = input.shape.z;
    const float extent = input.shape.w;
    const float2 center = input.center.xy;
    const float2 direction = input.center.zw;
    const float2 p = input.screen;
    // The kind is an interpolated value, so the glyph's derivatives must be taken before the branches on it.
    const float2 atlasDx = ddx(input.triangleA.xy);
    const float2 atlasDy = ddy(input.triangleA.xy);

    float coverage;
    float3 rgb = input.color.rgb;
    float opacity = input.color.a;
    if (kind < kRadarDiscEnd) {
        coverage = DiscCoverage(p, center, radius, feather);
    } else if (kind < kRadarConeEnd) {
        const float2 offset = p - center;
        const float along = dot(offset, direction);
        if (along <= 0.0f) {
            discard;
        }
        coverage = ConeCoverage(offset, direction, along, input.triangleB.z, extent, feather);
    } else if (kind < kRadarTriangleEnd) {
        coverage = TriangleCoverage(p, input.triangleA.xy, input.triangleA.zw, input.triangleB.xy, feather);
    } else if (kind < kRadarCrossEnd) {
        coverage = CrossCoverage(p, center, radius, extent, feather);
    } else if (kind < kRadarRingEnd) {
        coverage = RingCoverage(p, center, radius, extent, feather);
    } else if (kind < kRadarSolidEnd) {
        // The quad itself is the shape, as for polyline segments.
        coverage = 1.0f;
    } else if (kind < kRadarGlyphEnd) {
        // LUMINANCE_ALPHA atlas cell with alpha = coverage (the fill plus the baked drop
        // shadow) and luminance = the glyph fill. Modulate the caller color by luminance, so the
        // body takes the color while the baked drop shadow (luminance 0) stays black, matching the
        // engine's own scheme text.
        const float4 glyph = Atlas.SampleGrad(AtlasSampler, input.triangleA.xy, atlasDx, atlasDy);
        coverage = glyph.a;
        rgb *= glyph.r;
    } else if (kind < kRadarQuestionEnd) {
        coverage = QuestionMarkCoverage(p, center, radius, extent, feather);
    } else if (kind < kRadarBombEnd) {
        const float4 bomb = BombShade(p, center, radius, feather, rgb);
        coverage = bomb.a;
        rgb = bomb.rgb;
    } else if (kind < kRadarSignalEnd) {
        coverage = SignalCoverage(p, center, radius, extent, feather);
    } else {
        // Player marker fade: center holds both positions, and extent is the previous opacity.
        const float4 marker = PlayerMarkerFade(p, input.center, input.triangleA, input.triangleB.xyz, radius,
            input.color, extent);
        coverage = marker.a;
        rgb = coverage > 0.0f ? marker.rgb / coverage : input.color.rgb;
        opacity = 1.0f;
    }

    coverage *= 1.0f - EdgeStep(u.clip.z - 1.0f, u.clip.z, RegionDistance(p, u.clip.xy, u.clip.w > 0.5f));
    return float4(lerp(rgb, u.fade.rgb, u.fade.a), opacity * coverage);
}
