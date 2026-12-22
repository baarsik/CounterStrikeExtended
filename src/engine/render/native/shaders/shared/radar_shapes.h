// Coverage of each radar primitive, from its distance field.
// Ported from the canonical radar GLSL shaders; keep their numeric constants.
#ifndef CSE_SHADER_RADAR_SHAPES_H
#define CSE_SHADER_RADAR_SHAPES_H

#include "shape_distance.h"

// The primitive kind travels as an interpolated float, so shaders compare it with the midpoint to the next kind.
CSE_CONSTANT float kRadarDiscEnd = 0.5f;
CSE_CONSTANT float kRadarConeEnd = 1.5f;
CSE_CONSTANT float kRadarTriangleEnd = 2.5f;
CSE_CONSTANT float kRadarCrossEnd = 3.5f;
CSE_CONSTANT float kRadarRingEnd = 4.5f;
CSE_CONSTANT float kRadarSolidEnd = 5.5f;
CSE_CONSTANT float kRadarGlyphEnd = 6.5f;
CSE_CONSTANT float kRadarQuestionEnd = 7.5f;
CSE_CONSTANT float kRadarBombEnd = 8.5f;
CSE_CONSTANT float kRadarSignalEnd = 9.5f;
// Larger values are the player marker fade.

// Which player markers are off the map: 0 neither, 1 the current, 2 the previous, 3 both. Interpolated as well.
CSE_CONSTANT float kOffscreenNeitherEnd = 0.5f;
CSE_CONSTANT float kOffscreenCurrentEnd = 1.5f;
CSE_CONSTANT float kOffscreenPreviousEnd = 2.5f;

float DiscCoverage(float2 p, float2 center, float radius, float feather) {
    return 1.0f - EdgeStep(radius - feather, radius, distance(p, center));
}

// The caller discards pixels at or behind the apex, where along is not positive.
float ConeCoverage(float2 offset, float2 direction, float along, float spread, float reach, float feather) {
    const float2 perpendicular = float2(-direction.y, direction.x);
    const float angle = atan(abs(dot(offset, perpendicular)) / along);
    const float edgeAngle = 1.0f - EdgeStep(spread - 0.10f, spread, angle);
    const float edgeReach = 1.0f - EdgeStep(reach - feather, reach, along);
    return exp(-3.5f * (along / reach)) * edgeAngle * edgeReach;
}

// Two diagonals as one shape.
float CrossCoverage(float2 p, float2 center, float extent, float halfWidth, float feather) {
    const float nearest = min(
        segDist(p, center + float2(-extent, -extent), center + float2(extent, extent)),
        segDist(p, center + float2(-extent, extent), center + float2(extent, -extent)));
    return 1.0f - EdgeStep(halfWidth - feather, halfWidth, nearest);
}

float RingCoverage(float2 p, float2 center, float outer, float inner, float feather) {
    const float fromCenter = distance(p, center);
    return (1.0f - EdgeStep(outer - feather, outer, fromCenter)) * EdgeStep(inner - feather, inner, fromCenter);
}

// A circular hook, a short stem and a dot share the cross's edge profile.
float QuestionMarkCoverage(float2 p, float2 center, float radius, float halfWidth, float feather) {
    const float2 q = (p - center) / radius;
    const float2 rel = q - float2(0.0f, -0.5f);
    const float2 arcEnd = float2(0.35355339f, 0.35355339f);
    float hook = abs(length(rel) - 0.5f);
    if (rel.y > 0.0f && rel.x < rel.y) {
        hook = min(distance(rel, float2(-0.5f, 0.0f)), distance(rel, arcEnd));
    }
    const float stem = segDist(q, arcEnd + float2(0.0f, -0.5f), float2(0.0f, 0.05f));
    const float dotDistance = distance(p, center + float2(0.0f, radius)) + halfWidth * 0.25f;
    const float nearest = min(min(hook, stem) * radius, dotDistance);
    return 1.0f - EdgeStep(halfWidth - feather, halfWidth, nearest);
}

// The body with its wire; the screen and keys are drawn in a darker shade of the color. Alpha is the coverage.
float4 BombShade(float2 p, float2 center, float radius, float feather, float3 color) {
    const float2 q = (p - center) / radius;
    const float body = roundedBoxDist(q - float2(0.0f, 0.12f), float2(0.9f, 0.62f), 0.10f);
    const float wire = min(segDist(q, float2(-0.52f, -0.42f), float2(-0.52f, -0.80f)),
        min(segDist(q, float2(-0.52f, -0.80f), float2(0.12f, -0.80f)),
            segDist(q, float2(0.12f, -0.80f), float2(0.12f, -0.42f)))) - 0.08f;
    const float coverage = 1.0f - EdgeStep(-feather, 0.0f, min(body, wire) * radius);

    float detail = roundedBoxDist(q - float2(-0.20f, -0.20f), float2(0.40f, 0.12f), 0.02f);
    detail = min(detail, roundedBoxDist(q - float2(0.55f, 0.10f), float2(0.13f, 0.38f), 0.03f));
    CSE_UNROLL
    for (int row = 0; row < 2; ++row) {
        CSE_UNROLL
        for (int column = 0; column < 3; ++column) {
            const float2 key = float2(-0.48f + float(column) * 0.24f, 0.14f + float(row) * 0.24f);
            detail = min(detail, roundedBoxDist(q - key, float2(0.075f, 0.055f), 0.01f));
        }
    }
    const float ink = 1.0f - EdgeStep(-0.4f, 0.4f, detail * radius);
    return float4(lerp(color, color * 0.20f, ink), coverage);
}

// Radio arcs with a slash through them, for a lost connection.
float SignalCoverage(float2 p, float2 center, float radius, float halfWidth, float feather) {
    const float2 q = p - center;
    const float2 rel = q - float2(0.0f, 0.5f * radius);
    const float arcs = min(signalArcDist(rel, 1.05f * radius), signalArcDist(rel, 0.60f * radius)) - halfWidth;
    const float dotDistance = length(rel) - max(1.65f, 0.14f * radius);
    const float slash = segDist(q, float2(-0.85f, 0.8f) * radius, float2(0.85f, -0.85f) * radius) - halfWidth;
    const float signal = max(min(arcs, dotDistance), 0.65f - slash);
    return 1.0f - EdgeStep(-feather, feather, min(signal, slash));
}

// Blends a player's current and previous markers once, including the pixels they share. Premultiplied.
// centers and directions hold the current marker in xy and the previous one in zw. offscreenAndWeights holds the
// off-map flags, the previous weight and the current weight.
float4 PlayerMarkerFade(float2 p, float4 centers, float4 directions, float3 offscreenAndWeights, float radius,
    float4 color, float previousOpacity) {
    const float offscreen = offscreenAndWeights.x;
    const bool currentOffscreen = (offscreen > kOffscreenNeitherEnd && offscreen < kOffscreenCurrentEnd) ||
        offscreen > kOffscreenPreviousEnd;
    const bool previousOffscreen = offscreen > kOffscreenCurrentEnd;
    const float4 current = PlayerMarker(p, centers.xy, directions.xy, currentOffscreen, radius, color) *
        offscreenAndWeights.z;
    const float4 previous = PlayerMarker(p, centers.zw, directions.zw, previousOffscreen, radius,
        float4(color.rgb, previousOpacity)) * offscreenAndWeights.y;
    return current + previous;
}

// Distance used by the radar's clip region, which is a circle or a square.
float RegionDistance(float2 p, float2 center, bool square) {
    const float2 offset = abs(p - center);
    return square ? max(offset.x, offset.y) : length(offset);
}

#endif
