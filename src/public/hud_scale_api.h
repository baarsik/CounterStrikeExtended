#pragma once

#include "interface.h"
#include "cse_module_abi.h"
#include <cstdint>

namespace cse {
namespace hudscale {

constexpr char HudScaleInterface[] = "CSEHudScale001";
constexpr std::uint32_t HudScaleVersion = 1;

// Largest whole-number scale the engine accepts: 8 maps a 640x480 HUD onto a 5120x3840 screen.
constexpr int MaximumScale = 8;

// Optional engine service. A client that lays out its HUD on a canvas of the screen size divided by an
// integer scale calls SetCanvasScale at the start of every HUD redraw, before it draws anything. Until that
// redraw returns, the engine maps one canvas unit onto scale-by-scale screen pixels, samples HUD sprites drawn
// at their own size with nearest filtering and scales SPR_EnableScissor rectangles. Returns false outside a
// HUD redraw or for a scale outside 1..MaximumScale; the canvas then stays at 1.
//
// Text keeps its screen size on the canvas. During the redraw VGUI2 surface text metrics are in canvas units,
// the font's own divided by the scale, and glyphs are drawn from the font at its own size. CanvasFont returns a
// font handle that measures a VGUI2 font that way at any time, so the client can measure HUD text outside the
// redraw; it returns the font itself at scale 1 and 0 for an invalid font or scale.
struct HudScaleApi {
    std::uint32_t size;
    std::uint32_t version;
    bool (CSE_ABI_CALL *SetCanvasScale)(int scale);
    std::uint32_t (CSE_ABI_CALL *CanvasFont)(std::uint32_t font, int scale);
};

inline const HudScaleApi* QueryHudScale(CreateInterfaceFn factory) {
    const auto* api = factory ? static_cast<const HudScaleApi*>(factory(HudScaleInterface, nullptr)) : nullptr;
    return api && api->size >= sizeof(HudScaleApi) && api->version == HudScaleVersion && api->SetCanvasScale &&
        api->CanvasFont ? api : nullptr;
}

} // namespace hudscale
} // namespace cse
