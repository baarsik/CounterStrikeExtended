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
// Draw only from background painting; the engine samples its pre-HUD scene and preserves GL state.
struct StyleApi {
    std::uint32_t size;
    std::uint32_t version;
    int (CSE_ABI_CALL *CurrentStyle)();
    bool (CSE_ABI_CALL *DrawSurface)(const BackdropRect* bounds, const BackdropRect* clip,
        const BackdropStyle* style, float radius);
    // Appended to version 1; size tells whether an engine provides it. Returns the vgui_glass_optics mode.
    int (CSE_ABI_CALL *GlassOptics)();
};

// Tables from engines that predate GlassOptics end after DrawSurface.
constexpr std::size_t MinimumStyleApiSize = offsetof(StyleApi, GlassOptics);

inline bool ValidStyleApi(const StyleApi* api) {
    return api && api->size >= MinimumStyleApiSize && api->version == StyleApiVersion &&
        api->CurrentStyle && api->DrawSurface;
}

// Whether DrawSurface composites liquid glass, so the caller paints the liquid Glaze over it.
inline bool LiquidGlass(const StyleApi* api) {
    return api && api->size >= sizeof(StyleApi) && api->GlassOptics && api->GlassOptics() > FlatGlassOptics;
}

inline const StyleApi* QueryStyle(CreateInterfaceFn factory) {
    const auto* api = factory ? static_cast<const StyleApi*>(factory(StyleInterface, nullptr)) : nullptr;
    return ValidStyleApi(api) ? api : nullptr;
}

} // namespace ui
} // namespace cse
