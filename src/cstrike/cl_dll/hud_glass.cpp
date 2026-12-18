#include "hud_glass.h"

#include "hud.h"
#include "cl_util.h"
#include "vgui/ISurface.h"
#include "../../vgui2/controls/controls.h"
#include "../../vgui2/controls/SmokedGlass.h"
#include "../../public/vgui_glass_optics.h"

#include <cmath>

bool HudGlassAvailable() {
    return cse::ui::ControlsSmokedGlass() && cse::ui::ControlsStyle();
}

namespace {
// Screen pixels (GetScreenInfo) as VGUI surface pixels, which the style service and Smoked metrics use.
struct SurfaceSpace {
    int wide = 0;
    int tall = 0;

    int X(int value) const {
        return static_cast<int>(std::lround(static_cast<double>(value) * wide / ScreenWidth));
    }

    int Y(int value) const {
        return static_cast<int>(std::lround(static_cast<double>(value) * tall / ScreenHeight));
    }

    cse::ui::BackdropRect Bounds(const cse::ui::BackdropRect& rect) const {
        const int left = X(rect.x);
        const int top = Y(rect.y);
        return {left, top, X(rect.x + rect.width) - left, Y(rect.y + rect.height) - top};
    }

    cse::ui::BackdropRect Screen() const {
        return {0, 0, wide, tall};
    }
};

bool QuerySurfaceSpace(SurfaceSpace& space) {
    if (ScreenWidth <= 0 || ScreenHeight <= 0) {
        return false;
    }
    vgui2::surface()->GetScreenSize(space.wide, space.tall);
    return space.wide > 0 && space.tall > 0;
}
} // namespace

cse::ui::Rgba HudGlassGlaze() {
    return cse::ui::GlazeFor(cse::ui::LiquidGlass(cse::ui::ControlsStyle()));
}

// HUD content is laid out on a canvas of the screen divided by the current canvas scale, while the style
// service and Smoked metrics use VGUI surface pixels. Everything drawn on the canvas is magnified by that scale,
// so only the backdrop is placed in whole surface pixels.
bool DrawHudGlass(const cse::ui::BackdropRect& rect, int surfaceRadius, cse::ui::Rgba edge) {
    const auto* style = cse::ui::ControlsStyle();
    SurfaceSpace space;
    if (!cse::ui::ControlsSmokedGlass() || !style || rect.width <= 0 || rect.height <= 0 ||
        !QuerySurfaceSpace(space)) {
        return false;
    }
    const int canvasWide = space.wide / gHUD.m_iCanvasScale;
    const auto toHudX = [canvasWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * ScreenWidth / canvasWide));
    };
    const cse::ui::BackdropRect bounds = space.Bounds(rect);
    const cse::ui::BackdropRect clip = space.Screen();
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
    cse::ui::VisitRoundedFill(rect.width, rect.height, radius, fill(HudGlassGlaze()));
    cse::ui::VisitRoundedOutline(rect.width, rect.height, radius, fill(edge));
    return true;
}

bool DrawHudGlassBackdrop(const cse::ui::BackdropRect& rect, float radius, float opacity) {
    const auto* style = cse::ui::ControlsStyle();
    SurfaceSpace space;
    if (!cse::ui::ControlsSmokedGlass() || !style || rect.width <= 0 || rect.height <= 0 || !(opacity > 0.0f) ||
        !QuerySurfaceSpace(space)) {
        return false;
    }
    const cse::ui::BackdropRect bounds = space.Bounds(rect);
    const cse::ui::BackdropRect clip = space.Screen();
    const float fade = cse::ui::UnitValue(opacity);
    const cse::ui::BackdropStyle backdrop{fade, fade, cse::ui::SmokedBackdrop.darkness};
    const float surfaceRadius = std::isfinite(radius) && radius > 0.0f ?
        static_cast<float>(radius * space.wide / ScreenWidth) : 0.0f;
    return style->DrawSurface(&bounds, &clip, &backdrop, surfaceRadius);
}
