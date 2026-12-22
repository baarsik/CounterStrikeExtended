#pragma once

// GLSL for lightmapped brush surfaces in the OpenGL renderer. gl_rsurf.cpp puts the #version line and a TEXTURE_MASK
// definition in front of both stages, one program per combination of the TEXTURE_MASK_* bits.
//
// Decals and wireframes are drawn over these surfaces by the fixed-function pipeline, so positions must come from
// ftransform() to land on the same depth.

constexpr char kWorldVertexShader[] = R"(
out vec4 surfaceColor;
out vec2 diffuseCoord;
out vec2 lightmapCoord;
out vec2 detailCoord;
out float eyeDepth;

void main() {
    gl_Position = ftransform();
    surfaceColor = gl_Color;
    diffuseCoord = (gl_TextureMatrix[0] * gl_MultiTexCoord0).xy;
    lightmapCoord = (gl_TextureMatrix[1] * gl_MultiTexCoord1).xy;
    detailCoord = (gl_TextureMatrix[2] * gl_MultiTexCoord2).xy;
    vec4 eye = gl_ModelViewMatrix * gl_Vertex;
    eyeDepth = abs(eye.z / eye.w);
}
)";

constexpr char kWorldFragmentShader[] = R"(
#define HAS_DIFFUSE ((TEXTURE_MASK & 1) != 0)
#define HAS_LIGHTMAP ((TEXTURE_MASK & 2) != 0)
#define HAS_DETAIL ((TEXTURE_MASK & 4) != 0)

// R_BuildLightMap stores light for this scale while shaders are in use: a full lightmap texel brightens the texture
// by a third instead of stopping at its own color.
const float kLightmapScale = 2.0 / 3.0;
const float kOverbright = 2.0;
const float kDetailScale = 2.0;

// GLSL cannot read whether GL_FOG is enabled or its mode. R_SetFogEnabled and R_SetFogMode set these.
const uint kFogExp = 1u;
const uint kFogExp2 = 2u;
uniform bool fogEnabled;
uniform uint fogMode;

layout(binding = 0) uniform sampler2D diffuseTexture;
layout(binding = 1) uniform sampler2D lightmapTexture;
layout(binding = 2) uniform sampler2D detailTexture;

in vec4 surfaceColor;
in vec2 diffuseCoord;
in vec2 lightmapCoord;
in vec2 detailCoord;
in float eyeDepth;

layout(location = 0) out vec4 outputColor;

float FogVisibility() {
    float visibility;
    if (fogMode == kFogExp2) {
        float densityDepth = gl_Fog.density * eyeDepth;
        visibility = exp(-densityDepth * densityDepth);
    } else if (fogMode == kFogExp) {
        visibility = exp(-gl_Fog.density * eyeDepth);
    } else {
        visibility = (gl_Fog.end - eyeDepth) * gl_Fog.scale;
    }
    return clamp(visibility, 0.0, 1.0);
}

void main() {
    vec4 color = vec4(1.0);
#if HAS_DIFFUSE
    color = texture(diffuseTexture, diffuseCoord);
#endif
#if HAS_LIGHTMAP
    color.rgb *= texture(lightmapTexture, lightmapCoord).rgb * kLightmapScale;
#if HAS_DIFFUSE
    color.rgb *= kOverbright;
#endif
#endif
#if HAS_DETAIL
    color.rgb *= texture(detailTexture, detailCoord).rgb * kDetailScale;
#endif
    color *= surfaceColor;
    if (fogEnabled) {
        color.rgb = mix(gl_Fog.color.rgb, color.rgb, FogVisibility());
    }
    outputColor = color;
}
)";
