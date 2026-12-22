// Distances to simple shapes in pixels, and the marker drawn for a player.
// Ported from the canonical radar GLSL shaders; keep their numeric constants.
#ifndef CSE_SHADER_SHAPE_DISTANCE_H
#define CSE_SHADER_SHAPE_DISTANCE_H

#include "shader_language.h"

float cross2(float2 u, float2 v) {
    return u.x * v.y - u.y * v.x;
}

float segDist(float2 p, float2 a, float2 b) {
    const float2 e = b - a;
    const float2 w = p - a;
    const float t = clamp(dot(w, e) / max(dot(e, e), 1e-5f), 0.0f, 1.0f);
    return length(w - e * t);
}

float roundedBoxDist(float2 p, float2 halfSize, float radius) {
    const float2 q = abs(p) - halfSize + float2(radius, radius);
    return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f) - radius;
}

float signalArcDist(float2 p, float radius) {
    const float2 mirrored = float2(abs(p.x), p.y);
    float result;
    if (mirrored.y <= -mirrored.x) {
        result = abs(length(mirrored) - radius);
    } else {
        result = distance(mirrored, float2(0.70710678f, -0.70710678f) * radius);
    }
    return result;
}

float TriangleCoverage(float2 p, float2 t0, float2 t1, float2 t2, float feather) {
    const float d0 = cross2(t1 - t0, p - t0);
    const float d1 = cross2(t2 - t1, p - t1);
    const float d2 = cross2(t0 - t2, p - t2);
    const bool inside = (d0 >= 0.0f && d1 >= 0.0f && d2 >= 0.0f) || (d0 <= 0.0f && d1 <= 0.0f && d2 <= 0.0f);
    const float edge = min(segDist(p, t0, t1), min(segDist(p, t1, t2), segDist(p, t2, t0)));
    return 1.0f - EdgeStep(-feather, feather, inside ? -edge : edge);
}

// Premultiplied: a disc with a heading wedge, or an arrow when the player is off the map.
float4 PlayerMarker(float2 p, float2 center, float2 direction, bool offscreen, float radius, float4 color) {
    const bool directed = dot(direction, direction) > 0.5f;
    const float2 perpendicular = float2(-direction.y, direction.x);
    float4 result;
    if (offscreen && directed) {
        const float2 base = center - direction * (radius * 0.8f);
        const float coverage = TriangleCoverage(p, center + direction * (radius * 1.7f),
            base + perpendicular * (radius * 1.2f), base - perpendicular * (radius * 1.2f), 1.1f);
        const float alpha = color.a * coverage;
        result = float4(color.rgb * alpha, alpha);
    } else {
        const float disc = color.a * (1.0f - EdgeStep(radius - 1.2f, radius, distance(p, center)));
        float heading = 0.0f;
        if (directed) {
            const float2 base = center + direction * (cos(0.62f) * radius);
            const float2 width = perpendicular * (sin(0.62f) * radius);
            heading = color.a * TriangleCoverage(p, center + direction * (radius * 2.0f), base + width,
                base - width, 1.1f);
        }
        const float3 headingColor = float3(240.0f / 255.0f, 240.0f / 255.0f, 240.0f / 255.0f);
        result = float4(color.rgb * disc + headingColor * heading * (1.0f - disc), disc + heading * (1.0f - disc));
    }
    return result;
}

#endif
