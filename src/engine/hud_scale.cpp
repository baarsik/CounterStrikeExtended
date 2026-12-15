#include "hud_scale.h"
#include "glquake.h"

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

HudScaleApi api{sizeof(HudScaleApi), HudScaleVersion, SetCanvasScale};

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
