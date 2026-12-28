#pragma once

// Liquid optics for the Smoked Tactical Glass surface: an anti-aliased rounded outline, a curved rim that bends
// the backdrop inwards with colour dispersion, a directional rim light, a frosted face mixed from a second, coarser
// blur level, and an exposure that adapts to the brightness of the scene behind each surface.
//
// The shape, bend, dispersion, rim light, two-level blur and backdrop measurement follow rust-glass
// (https://github.com/MasterKPG/rust-glass at 92ca11a5, MIT, Copyright (c) 2026 Mohammad Amara; the licence is in
// LICENSES/MIT.txt), rewritten for the SDL_GPU and OpenGL composites. Those shaders
// (render/native/shaders/shared/glass_optics.h, which Metal and HLSL include, and the program in
// vgui_background_blur_gl.cpp) mirror the functions and constants below; keep them in step.

#include "vgui_smoked_glass.h"
#include "vgui_style_service.h"
#include <algorithm>
#include <cmath>

namespace cse {
namespace ui {

// Archived: FlatGlassOptics keeps the flat smoked composite, LiquidGlassOptics (vgui_style_service.h) draws the
// liquid optics.
constexpr char GlassOpticsCvar[] = "vgui_glass_optics";

// Corner exponent of the outline. VGUI paints the glaze and the hairline edge with circular corners
// (RoundedInset), so the composite keeps the circle; larger exponents give continuous-curvature corners.
inline constexpr float GlassCornerExponent = 2.0f;

// Optics, in surface pixels at ReferenceScreenHeight. The bevel fills WindowInset and no more, so window text
// always sits on the flat face that SmokedBackdropCeiling bounds.
inline constexpr float GlassBevel = 16.0f;
// Small surfaces such as HUD pills keep the rim to this share of their shorter half-extent.
inline constexpr float GlassBevelShare = 0.35f;
inline constexpr float MinimumGlassBevel = 2.0f;
// How far the outline pulls the backdrop inwards, in surface pixels.
inline constexpr float GlassRefraction = 16.0f;
// Red bends this share more than green, blue this share less.
inline constexpr float GlassDispersion = 0.25f;
inline constexpr float GlassRim = 0.7f;
inline constexpr float GlassRimWidth = 1.5f;
// Share of the coarse blur level on the flat face; the rim band refracts the sharper level.
inline constexpr float GlassFrost = 0.15f;
// The rim band is exposed brighter than the face, up to its own ceiling, so the bend stays visible under the glaze.
inline constexpr float GlassEdgeGain = 2.5f;
inline constexpr float GlassEdgeCeiling = 0.6f;

// Liquid glass is clearer than flat smoke: it darkens the backdrop less and paints a thinner Glaze. The thinner
// Glaze leaves room to raise the backdrop ceiling while SecondaryText keeps 4.5:1 and DisabledText 3:1 over the
// brightest face, with about the margin SmokedBackdropCeiling keeps under Glaze.
inline constexpr float LiquidGlassDarkness = 0.4f;
inline constexpr Rgba LiquidGlaze{Glaze.r, Glaze.g, Glaze.b, 48};
inline constexpr float LiquidGlassCeiling = 56.0f / 255.0f;

// Adaptive exposure: the face maps the backdrop's mean luminance plus this many standard deviations to the
// ceiling, so bright scenes keep their texture instead of clipping flat. It never brightens past the style's tint.
inline constexpr float GlassExposureSpread = 1.5f;
inline constexpr float MinimumGlassBrightness = 1.0e-3f;
// Under a bright scene the face keeps the scene's contrast and lowers its level instead of scaling it down, so
// the backdrop stays legible through the glass. The measured spread fills the top of the ceiling, down to this
// share of it.
inline constexpr float GlassShadowShare = 0.25f;
// Saturation of the backdrop behind liquid glass, as a multiple of the scene's; luminance is unchanged.
inline constexpr float GlassVibrancy = 1.4f;
// A window beneath another one gets this edge in the captured backdrop, inside its bounds. Its own hairline is too
// thin to survive the blur, and without an edge the glass above looks as if nothing lay beneath it. It is never drawn
// on the screen itself. The width counts pixels of the capture, like the blur, which does not scale with the screen.
inline constexpr int CoveredEdgeWidth = 8;
inline constexpr Rgba CoveredEdge{Edge.r, Edge.g, Edge.b, 224};
// Its contents are smoothed first, because the blur of the glass alone leaves blocky remains of text. Then they get
// this much more contrast about the brightness of the window's own glass, because the glass above darkens them again.
inline constexpr float CoveredContrast = 2.5f;
inline constexpr float CoveredPivot = 0.2f;

// Rim light: the light comes from the upper left (surface y points down). Edges facing away keep a fainter glint.
inline constexpr float GlassLightX = -0.6f;
inline constexpr float GlassLightY = -0.8f;
inline constexpr float GlassRimAmbient = 0.3f;
inline constexpr float GlassRimBackGlint = 0.3f;
// The rim is stronger over dark scenes and weaker over bright ones, reaching its bright scale at this mean.
inline constexpr float GlassRimDarkScale = 1.25f;
inline constexpr float GlassRimBrightScale = 0.6f;
inline constexpr float GlassRimBrightMean = 0.5f;

// The backdrop is measured on a grid of this many samples per side of the surface, in the coarse blur level.
inline constexpr int GlassMeasureGrid = 8;
// The coarse level is this many times smaller than the sharp level on each axis.
inline constexpr int GlassCoarseScale = 4;

// Rec. 601 luma, as the measurement upstream.
inline constexpr float GlassLumaRed = 0.299f;
inline constexpr float GlassLumaGreen = 0.587f;
inline constexpr float GlassLumaBlue = 0.114f;

struct GlassField {
    float distance; // signed, negative inside
    float normalX;  // outward unit normal
    float normalY;
};

// Signed distance and outward normal of a rounded rectangle whose corners are superellipses of exponent `power`,
// at `x, y` from its centre.
inline GlassField GlassSquircle(float x, float y, float halfWidth, float halfHeight, float radius, float power) {
    constexpr float MinimumRadius = 1.0e-3f;
    constexpr float MinimumGradient = 1.0e-5f;
    const float r = (std::max)((std::min)({radius, halfWidth, halfHeight}), MinimumRadius);
    const float signX = x >= 0.0f ? 1.0f : -1.0f;
    const float signY = y >= 0.0f ? 1.0f : -1.0f;
    const float qx = (std::fabs)(x) - (halfWidth - r);
    const float qy = (std::fabs)(y) - (halfHeight - r);
    if (qx > 0.0f && qy > 0.0f) {
        const float ux = qx / r;
        const float uy = qy / r;
        const float length = std::pow(std::pow(ux, power) + std::pow(uy, power), 1.0f / power);
        const float k = std::pow(length, 1.0f - power);
        const float gx = std::pow(ux, power - 1.0f) * k / r;
        const float gy = std::pow(uy, power - 1.0f) * k / r;
        const float gradient = (std::max)(std::sqrt(gx * gx + gy * gy), MinimumGradient);
        return {(length - 1.0f) / gradient, signX * gx / gradient, signY * gy / gradient};
    }
    const float ex = qx - r;
    const float ey = qy - r;
    if (ex > ey) {
        return {ex, signX, 0.0f};
    }
    return {ey, 0.0f, signY};
}

// Rim width for a surface: GlassBevel at the screen's pixel scale, limited on small surfaces.
inline float GlassBevelFor(float width, float height, float pixelScale) {
    constexpr float Half = 0.5f;
    const float shorter = (std::min)(width, height) * Half;
    return (std::max)(MinimumGlassBevel, (std::min)(GlassBevel * pixelScale, shorter * GlassBevelShare));
}

// The rim follows a quarter circle: `face` runs from 0 at the outline to 1 where the flat face begins. Returns how
// far the backdrop is pulled inwards, as a share of GlassRefraction: 1 at the outline, 0 on the face.
inline float GlassBend(float face) {
    const float rim = 1.0f - (std::clamp)(face, 0.0f, 1.0f);
    return 1.0f - std::sqrt((std::max)(0.0f, 1.0f - rim * rim));
}

// Per-surface parameters the composites take as uniforms; lengths are in surface pixels.
struct GlassMaterial {
    bool liquid;
    float bevel;
    float refraction;
    float dispersion;
    float rim;
    float rimWidth;
    float frost;
};

// The material of a surface of the given size on a screen of the given height. The bend scales with the rim, so
// small surfaces refract proportionally less.
inline GlassMaterial GlassMaterialFor(bool liquid, float width, float height, int screenHeight) {
    const float scale = PixelScaleForHeight(screenHeight);
    const float bevel = GlassBevelFor(width, height, scale);
    return {liquid, bevel, bevel * (GlassRefraction / GlassBevel), GlassDispersion, GlassRim, GlassRimWidth * scale,
        GlassFrost};
}

// The backdrop a surface is composited with: liquid glass never darkens more than LiquidGlassDarkness.
inline BackdropStyle GlassBackdropFor(const BackdropStyle& style, bool liquid) {
    if (!liquid) {
        return style;
    }
    return {style.opacityTop, style.opacityBottom, (std::min)(style.darkness, LiquidGlassDarkness)};
}

// The brightest the face may get under the haze GlazeFor gives.
inline float GlassCeilingFor(bool liquid) {
    return liquid ? LiquidGlassCeiling : SmokedBackdropCeiling;
}

// The haze painted over a surface. Only a liquid composite takes the thinner one; a surface that fell back to an
// opaque fill keeps Glaze.
inline const Rgba& GlazeFor(bool liquidComposite) {
    return liquidComposite ? LiquidGlaze : Glaze;
}

// Exposure of the flat face for a backdrop of the given mean luminance and standard deviation. GlassFace maps a
// backdrop luminance v to min(v * tint, ceiling + (v - bright) * slope), within [0, ceiling]; the composites scale
// the backdrop colour by face / v, and further if needed to keep every channel under the ceiling, so its hue holds.
struct GlassExposure {
    float bright; // lands on the ceiling
    float slope;  // between the flat gain and the tint
};

inline GlassExposure GlassExposureFor(float tint, float ceiling, float mean, float deviation) {
    constexpr float Twice = 2.0f;
    const float spread = GlassExposureSpread * deviation;
    const float bright = (std::max)(mean + spread, MinimumGlassBrightness);
    const float gain = (std::min)(tint, ceiling / bright);
    const float stretch = ceiling * (1.0f - GlassShadowShare) / (std::max)(Twice * spread, MinimumGlassBrightness);
    return {bright, (std::clamp)(stretch, gain, tint)};
}

inline float GlassFace(float value, float tint, float ceiling, const GlassExposure& exposure) {
    if (!(ceiling > 0.0f)) {
        return value * tint;
    }
    const float shifted = ceiling + (value - exposure.bright) * exposure.slope;
    return (std::clamp)((std::min)(value * tint, shifted), 0.0f, ceiling);
}

// Rim light scale for a backdrop of the given mean luminance.
inline float GlassRimScale(float mean) {
    const float bright = (std::clamp)(mean / GlassRimBrightMean, 0.0f, 1.0f);
    return GlassRimDarkScale + (GlassRimBrightScale - GlassRimDarkScale) * bright;
}

} // namespace ui
} // namespace cse
