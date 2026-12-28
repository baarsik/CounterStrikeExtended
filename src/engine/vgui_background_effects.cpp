#include "vgui_background_effects.h"
#include "vgui_background_blur_gl.h"
#include "vgui_backdrop_regions.h"
#include "vgui_window_shadow.h"
#include "../public/vgui_background_effects.h"
#include "../public/vgui_glass_optics.h"
#include "../public/vgui_smoked_glass.h"
#include "../public/vgui_style_service.h"
#include "../public/vgui_style.h"
#include "cvar.h"
#include "vgui2/BaseUISurface.h"
#include "../vgui2/controls/controls.h"
#include "vgui/IPanel.h"
#include "render/native/legacy_dispatch.h"
#include "render/backend.h"
#if defined(CSE_ENABLE_GPU_RENDERER)
#include "vgui_background_blur_gpu.h"
#endif

extern BaseUISurface g_BaseUISurface;
// The HUD viewport in scene pixels, with a bottom-left origin.
extern int glx;
extern int gly;
extern int glwidth;
extern int glheight;

namespace cse {
namespace ui {
namespace {
BackgroundBlur backgroundBlur;
UncapturedSurfaces uncapturedSurfaces;

bool CSE_ABI_CALL DrawBackground(std::uintptr_t handle, const BackdropStyle* style) {
    if (!handle || !style || !vgui2::ipanel() || (!render::UsingGpu() && !render::LegacyIndexedDrawingAllowed())) {
        return false;
    }
    const auto panel = static_cast<vgui2::VPANEL>(handle);
    BackdropRect bounds{};
    vgui2::ipanel()->GetAbsPos(panel, bounds.x, bounds.y);
    vgui2::ipanel()->GetSize(panel, bounds.width, bounds.height);
    int right = 0;
    int bottom = 0;
    BackdropRect clip{};
    vgui2::ipanel()->GetClipRect(panel, clip.x, clip.y, right, bottom);
    clip.width = right - clip.x;
    clip.height = bottom - clip.y;
    int screenWidth = 0;
    int screenHeight = 0;
    g_BaseUISurface.GetScreenSize(screenWidth, screenHeight);
    g_BaseUISurface.DrawFlushText();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        return DrawGpuBackground(bounds, clip, screenWidth, screenHeight, *style);
    }
#endif
    return backgroundBlur.Draw(bounds, clip, screenWidth, screenHeight, *style);
}

BackgroundEffectsApi api{sizeof(BackgroundEffectsApi), BackgroundEffectsVersion, DrawBackground};

void* CreateBackgroundEffects() {
    return &api;
}
EXPOSE_INTERFACE_FN(CreateBackgroundEffects, BackgroundEffectsApi, BackgroundEffectsInterface);

int CSE_ABI_CALL CurrentStyle() {
    return Cvar_VariableValue(VGuiStyleCvar) > 0.0f ? SmokedTacticalGlassVGuiStyle : OriginalVGuiStyle;
}

bool LiquidGlassEnabled() {
    return Cvar_VariableValue(GlassOpticsCvar) > 0.0f;
}

int CSE_ABI_CALL GlassOptics() {
    return LiquidGlassEnabled() ? LiquidGlassOptics : FlatGlassOptics;
}

bool CSE_ABI_CALL DrawSurface(const BackdropRect* bounds, const BackdropRect* clip,
    const BackdropStyle* style, float radius) {
    if (!bounds || !clip || !style || (!render::UsingGpu() && !render::LegacyIndexedDrawingAllowed())) {
        return false;
    }
    int width = 0;
    int height = 0;
    g_BaseUISurface.GetScreenSize(width, height);
    g_BaseUISurface.DrawFlushText();
    const bool liquid = LiquidGlassEnabled();
    const GlassMaterial material = GlassMaterialFor(liquid, static_cast<float>(bounds->width),
        static_cast<float>(bounds->height), height);
    const BackdropStyle backdrop = GlassBackdropFor(*style, liquid);
    const float ceiling = GlassCeilingFor(liquid);
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        return DrawGpuBackground(*bounds, *clip, width, height, backdrop, radius, ceiling, &material);
    }
#endif
    return backgroundBlur.Draw(*bounds, *clip, width, height, backdrop, radius, ceiling, &material);
}

// VGUI paints the whole screen through the viewport that GLBeginHud sets, so that rectangle is what it has covered.
void CSE_ABI_CALL CaptureBackdrop() {
    uncapturedSurfaces.Clear();
    g_BaseUISurface.DrawFlushText();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        RecaptureGpuBackground(glx, gly, glwidth, glheight);
        return;
    }
#endif
    if (render::LegacyIndexedDrawingAllowed()) {
        backgroundBlur.Recapture(glx, gly, glwidth, glheight);
    }
}

// Only the surfaces are captured, not the whole screen: with a map, the menu dims the screen behind its windows, and
// their glass keeps showing the undimmed scene everywhere else.
void CaptureSurfaces(const UncapturedSurfaces::List& surfaces) {
    int width = 0;
    int height = 0;
    g_BaseUISurface.GetScreenSize(width, height);
    g_BaseUISurface.DrawFlushText();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        CaptureGpuSurfaces(surfaces, width, height);
        return;
    }
#endif
    if (render::LegacyIndexedDrawingAllowed()) {
        backgroundBlur.CaptureSurfaces(surfaces.rects.data(), surfaces.count, width, height);
    }
}

// VGUI paints a window with all of its children before the next one, so everything beneath this surface is finished.
void CSE_ABI_CALL BeginFloatingSurface(const BackdropRect* bounds, float radius) {
    if (!bounds) {
        return;
    }
    const UncapturedSurfaces::List beneath = uncapturedSurfaces.TakeBeneath(*bounds);
    if (beneath.count) {
        // Before the shadow, which must not darken the glass that casts it.
        CaptureSurfaces(beneath);
    }
    DrawWindowShadow(*bounds, radius);
    uncapturedSurfaces.Add(*bounds);
}

StyleApi styleApi{sizeof(StyleApi), StyleApiVersion, CurrentStyle, DrawSurface, GlassOptics, CaptureBackdrop,
    BeginFloatingSurface};

void* CreateStyle() {
    return &styleApi;
}
EXPOSE_INTERFACE_FN(CreateStyle, StyleApi, StyleInterface);
} // namespace

void BeginBackgroundEffectsFrame() {
    uncapturedSurfaces.Clear();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        BeginGpuBackgroundFrame();
        return;
    }
#endif
    backgroundBlur.BeginFrame();
}

void CaptureBackgroundEffects(int x, int y, int width, int height) {
    // The scene has just covered what was painted before.
    uncapturedSurfaces.Clear();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (render::UsingGpu()) {
        CaptureGpuBackground(x, y, width, height);
        return;
    }
#endif
    if (render::LegacyIndexedDrawingAllowed()) {
        backgroundBlur.Capture(x, y, width, height);
    }
}

void ShutdownBackgroundEffects() {
    if (!render::UsingGpu()) {
        backgroundBlur.Shutdown();
    } // GPU effects retire with their owning session, before its device.
}

} // namespace ui
} // namespace cse
