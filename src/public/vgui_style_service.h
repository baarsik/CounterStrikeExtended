#pragma once

#include "interface.h"
#include "cse_module_abi.h"
#include "vgui_backdrop.h"
#include <cstddef>
#include <cstdint>

namespace cse {
namespace ui {

constexpr char StyleInterface[] = "CSEVGuiStyle001";
constexpr std::uint32_t StyleApiVersion = 1;
// GlassOptics values: the archived vgui_glass_optics cvar.
constexpr int FlatGlassOptics = 0;
constexpr int LiquidGlassOptics = 1;

// Optional, process-local service. Rectangle coordinates are absolute screen pixels, not panel handles.
// Draw only from background painting; the engine samples its captured backdrop and preserves GL state.
struct StyleApi {
    std::uint32_t size;
    std::uint32_t version;
    int (CSE_ABI_CALL *CurrentStyle)();
    bool (CSE_ABI_CALL *DrawSurface)(const BackdropRect* bounds, const BackdropRect* clip,
        const BackdropStyle* style, float radius);
    // Appended to version 1; size tells whether an engine provides it. Returns the vgui_glass_optics mode.
    int (CSE_ABI_CALL *GlassOptics)();
    // Appended after GlassOptics. Call once an opaque full-screen background, such as the main menu's picture, has been
    // painted: surfaces drawn later in this frame sample it instead of the empty scene behind it.
    void (CSE_ABI_CALL *CaptureBackdrop)();
    // Appended after CaptureBackdrop. Call for a window or popup menu just before DrawSurface, with the same bounds and
    // radius. The surface then blurs the floating surfaces painted beneath it in this frame, not only the scene, and
    // casts a soft shadow outside its own clip rectangle.
    void (CSE_ABI_CALL *BeginFloatingSurface)(const BackdropRect* bounds, float radius);
};

// Tables from engines that predate GlassOptics end after DrawSurface.
constexpr std::size_t MinimumStyleApiSize = offsetof(StyleApi, GlassOptics);
constexpr std::size_t GlassOpticsStyleApiSize = offsetof(StyleApi, CaptureBackdrop);
constexpr std::size_t CaptureBackdropStyleApiSize = offsetof(StyleApi, BeginFloatingSurface);
constexpr std::size_t FloatingSurfaceStyleApiSize = sizeof(StyleApi);

inline bool ValidStyleApi(const StyleApi* api) {
    return api && api->size >= MinimumStyleApiSize && api->version == StyleApiVersion &&
        api->CurrentStyle && api->DrawSurface;
}

// Whether DrawSurface composites liquid glass, so the caller paints the liquid Glaze over it.
inline bool LiquidGlass(const StyleApi* api) {
    return api && api->size >= GlassOpticsStyleApiSize && api->GlassOptics && api->GlassOptics() > FlatGlassOptics;
}

inline void CaptureStyleBackdrop(const StyleApi* api) {
    if (api && api->size >= CaptureBackdropStyleApiSize && api->CaptureBackdrop) {
        api->CaptureBackdrop();
    }
}

inline void BeginStyleFloatingSurface(const StyleApi* api, const BackdropRect& bounds, float radius) {
    if (api && api->size >= FloatingSurfaceStyleApiSize && api->BeginFloatingSurface) {
        api->BeginFloatingSurface(&bounds, radius);
    }
}

inline const StyleApi* QueryStyle(CreateInterfaceFn factory) {
    const auto* api = factory ? static_cast<const StyleApi*>(factory(StyleInterface, nullptr)) : nullptr;
    return ValidStyleApi(api) ? api : nullptr;
}

} // namespace ui
} // namespace cse
