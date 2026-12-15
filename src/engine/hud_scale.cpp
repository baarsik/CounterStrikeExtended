#include "hud_scale.h"
#include "glquake.h"
#include "../vgui2/vgui_surfacelib/FontManager.h"

extern int glx, gly, glwidth, glheight;

namespace cse {
namespace hudscale {
namespace {

// The near and far planes GLBeginHud gives the HUD projection.
constexpr double HudDepthRange = 99999.0;

bool insideHudRedraw = false;
int canvasScale = 1;

// Replaces the HUD projection GLBeginHud pushed, leaving the modelview matrix current as it does.
void LoadCanvasProjection(int scale) {
    qglMatrixMode(GL_PROJECTION);
    qglLoadIdentity();
    qglOrtho(0.0, static_cast<double>(glwidth) / scale, static_cast<double>(glheight) / scale, 0.0,
        -HudDepthRange, HudDepthRange);
    qglMatrixMode(GL_MODELVIEW);
}

bool CSE_ABI_CALL SetCanvasScale(int scale) {
    if (!insideHudRedraw || scale < 1 || scale > MaximumScale) {
        return false;
    }
    if (scale != canvasScale) {
        canvasScale = scale;
        LoadCanvasProjection(scale);
    }
    return true;
}

std::uint32_t CSE_ABI_CALL CanvasFont(std::uint32_t font, int scale) {
    if (scale < 1 || scale > MaximumScale) {
        return 0;
    }
    return FontManager().GetCanvasFont(font, scale);
}

HudScaleApi api{sizeof(HudScaleApi), HudScaleVersion, SetCanvasScale, CanvasFont};

void* CreateHudScale() {
    return &api;
}
EXPOSE_INTERFACE_FN(CreateHudScale, HudScaleApi, HudScaleInterface);

} // namespace

void BeginHudRedraw() {
    insideHudRedraw = true;
    canvasScale = 1;
}

void EndHudRedraw() {
    insideHudRedraw = false;
    if (canvasScale != 1) {
        canvasScale = 1;
        LoadCanvasProjection(canvasScale);
    }
}

int CanvasScale() {
    return canvasScale;
}

} // namespace hudscale
} // namespace cse
