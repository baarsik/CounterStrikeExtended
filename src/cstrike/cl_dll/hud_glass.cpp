#include "hud_glass.h"

#include "hud.h"
#include "cl_util.h"
#include "vgui/ISurface.h"
#include "../../vgui2/controls/controls.h"
#include "../../vgui2/controls/SmokedGlass.h"

#include <cmath>

bool HudGlassAvailable() {
    return cse::ui::ControlsSmokedGlass() && cse::ui::ControlsStyle();
}

// HUD content is laid out on a canvas of the screen divided by the current canvas scale, while the style
// service and Smoked metrics use VGUI surface pixels. Everything drawn on the canvas is magnified by that scale,
// so only the backdrop is placed in whole surface pixels.
bool DrawHudGlass(const cse::ui::BackdropRect& rect, int surfaceRadius, cse::ui::Rgba edge) {
    const auto* style = cse::ui::ControlsStyle();
    if (!cse::ui::ControlsSmokedGlass() || !style || ScreenWidth <= 0 || ScreenHeight <= 0 || rect.width <= 0 ||
        rect.height <= 0) {
        return false;
    }
    int surfaceWide = 0;
    int surfaceTall = 0;
    vgui2::surface()->GetScreenSize(surfaceWide, surfaceTall);
    if (surfaceWide <= 0 || surfaceTall <= 0) {
        return false;
    }
    const int canvasWide = surfaceWide / gHUD.m_iCanvasScale;
    const auto toHudX = [canvasWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * ScreenWidth / canvasWide));
    };
    const auto toSurfaceX = [surfaceWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * surfaceWide / ScreenWidth));
    };
    const auto toSurfaceY = [surfaceTall](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * surfaceTall / ScreenHeight));
    };
    const int surfaceLeft = toSurfaceX(rect.x);
    const int surfaceTop = toSurfaceY(rect.y);
    const cse::ui::BackdropRect bounds{surfaceLeft, surfaceTop, toSurfaceX(rect.x + rect.width) - surfaceLeft,
        toSurfaceY(rect.y + rect.height) - surfaceTop};
    const cse::ui::BackdropRect clip{0, 0, surfaceWide, surfaceTall};
    // Until the shared scene has been captured, the panel keeps its Original look instead of an opaque fill.
    const float backdropRadius = static_cast<float>(surfaceRadius * gHUD.m_iCanvasScale);
    if (!style->DrawSurface(&bounds, &clip, &cse::ui::SmokedBackdrop, backdropRadius)) {
        return false;
    }
    const float radius = static_cast<float>(toHudX(surfaceRadius));
    const auto fill = [&rect](cse::ui::Rgba color) {
        return [&rect, color](int x0, int y0, int x1, int y1) {
            gEngfuncs.pfnFillRGBABlend(rect.x + x0, rect.y + y0, x1 - x0, y1 - y0, color.r, color.g, color.b,
                color.a);
        };
    };
    cse::ui::VisitRoundedFill(rect.width, rect.height, radius, fill(cse::ui::Glaze));
    cse::ui::VisitRoundedOutline(rect.width, rect.height, radius, fill(edge));
    return true;
}
