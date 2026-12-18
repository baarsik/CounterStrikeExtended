#pragma once

#include "vgui_background_effects.h"
#include "vgui_style_service.h"
#include "vgui_spring.h"
#include "vgui_style.h"
#include <map>
#include <string>

namespace cse {
namespace ui {

inline const StyleApi*& ControlsStyle() {
    static const StyleApi* style = nullptr;
    return style;
}

inline bool ControlsSmokedGlass() {
    const auto* style = ControlsStyle();
    return style && style->CurrentStyle() == SmokedTacticalGlassVGuiStyle;
}

inline std::map<const void*, bool>& ControlsStyles() {
    static std::map<const void*, bool> styles;
    return styles;
}

inline std::map<const void*, bool>& ControlsDecorations() {
    static std::map<const void*, bool> visibility;
    return visibility;
}

inline std::map<const void*, bool>& ControlsSeparators() {
    static std::map<const void*, bool> enabled;
    return enabled;
}

struct MenuRowVisibility {
    bool logical = true;
    bool inRange = true;
};
struct MenuLineLimit {
    int requested = 0;
    int applied = 0;
};
inline std::map<const void*, MenuRowVisibility>& ControlsMenuRows() {
    static std::map<const void*, MenuRowVisibility> rows;
    return rows;
}
inline std::map<const void*, MenuLineLimit>& ControlsMenuLimits() {
    static std::map<const void*, MenuLineLimit> limits;
    return limits;
}
struct MenuMetrics;
// Menus that opted into non-dropdown metrics. Owners register once at construction, so binding the
// background effects does not clear this; panel destruction does.
inline std::map<const void*, const MenuMetrics*>& ControlsMenuMetrics() {
    static std::map<const void*, const MenuMetrics*> metrics;
    return metrics;
}
// Fonts that Smoked owners hand to their menus, kept apart from the menu's own item font so that the
// Original style never inherits them.
inline std::map<const void*, unsigned long>& ControlsMenuFonts() {
    static std::map<const void*, unsigned long> fonts;
    return fonts;
}
// Read-only text panels that Smoked pads on every side, by their vertical padding in design units.
inline std::map<const void*, int>& ControlsTextPadding() {
    static std::map<const void*, int> padding;
    return padding;
}
// A button's default text inset in pixels for each style, by ControlsSmokedGlass(); -1 is not yet computed.
// appliedStyle is the style the button's inset was last set for, so the default follows once per style change.
struct ButtonTextInsets {
    int byStyle[2] = {-1, -1};
    int appliedStyle = -1;
};
inline std::map<const void*, ButtonTextInsets>& ControlsButtonTextInsets() {
    static std::map<const void*, ButtonTextInsets> insets;
    return insets;
}
// The Smoked highlight plate of a menu, which glides between rows on springs. Positions are menu pixels.
struct MenuPlate {
    Spring top;
    Spring height;
    Spring opacity; // the Selection fill
    Spring accent;  // the Accent bar on the leading edge
    int x = 0;
    int wide = 0;
    double painted = 0.0; // frame time of the last paint; 0 before the first
};
inline std::map<const void*, MenuPlate>& ControlsMenuPlates() {
    static std::map<const void*, MenuPlate> plates;
    return plates;
}
inline bool MenuVisibleRequest(const void* panel, bool state) {
    auto row = ControlsMenuRows().find(panel);
    if (row != ControlsMenuRows().end()) {
        row->second.logical = state;
        return state && row->second.inRange;
    }
    return state;
}

struct ControlResourceGeometry {
    std::string x;
    std::string y;
    int width = 0;
    int height = 0;
    bool hasWidth = false;
    bool hasHeight = false;
    // Owners that move a window after loading its resources (the CS viewport letterbox) record the move
    // here, so replaying the resource geometry keeps it.
    int offsetX = 0;
    int offsetY = 0;
};

inline std::map<const void*, ControlResourceGeometry>& ControlsResourceGeometry() {
    static std::map<const void*, ControlResourceGeometry> geometry;
    return geometry;
}

struct ControlFontSelection {
    std::uintptr_t original = 0;
    std::uintptr_t themed = 0;
};

inline std::map<const void*, ControlFontSelection>& ControlsFonts() {
    static std::map<const void*, ControlFontSelection> fonts;
    return fonts;
}

inline std::uint64_t& ControlsGeneration() {
    static std::uint64_t generation = 0;
    return generation;
}

inline bool ControlsStyleChanged(const void* panel) {
    const auto found = ControlsStyles().find(panel);
    return found != ControlsStyles().end() && found->second != ControlsSmokedGlass();
}

inline void RememberControlStyle(const void* panel) {
    ControlsStyles()[panel] = ControlsSmokedGlass();
}

inline void ForgetControlStyle(const void* panel) {
    ControlsStyles().erase(panel);
    ControlsResourceGeometry().erase(panel);
    ControlsFonts().erase(panel);
    ControlsDecorations().erase(panel);
    ControlsSeparators().erase(panel);
    ControlsMenuRows().erase(panel);
    ControlsMenuLimits().erase(panel);
    ControlsMenuMetrics().erase(panel);
    ControlsMenuFonts().erase(panel);
    ControlsTextPadding().erase(panel);
    ControlsButtonTextInsets().erase(panel);
    ControlsMenuPlates().erase(panel);
}

inline const BackgroundEffectsApi*& ControlsBackgroundEffects() {
    static const BackgroundEffectsApi* effects = nullptr;
    return effects;
}

inline void BindBackgroundEffects(CreateInterfaceFn* factories, int count) {
    auto& effects = ControlsBackgroundEffects();
    effects = nullptr;
    ControlsStyle() = nullptr;
    ControlsStyles().clear();
    ControlsResourceGeometry().clear();
    ControlsFonts().clear();
    ControlsDecorations().clear();
    ControlsSeparators().clear();
    ControlsMenuRows().clear();
    ControlsMenuLimits().clear();
    ControlsMenuPlates().clear();
    ++ControlsGeneration();
    for (int index = 0; index < count; ++index) {
        if (!effects) {
            effects = QueryBackgroundEffects(factories[index]);
        }
        if (!ControlsStyle()) {
            ControlsStyle() = QueryStyle(factories[index]);
        }
    }
}

inline void ClearBackgroundEffects() {
    ControlsBackgroundEffects() = nullptr;
    ControlsStyle() = nullptr;
    ControlsStyles().clear();
    ControlsResourceGeometry().clear();
    ControlsFonts().clear();
    ControlsDecorations().clear();
    ControlsSeparators().clear();
    ControlsMenuRows().clear();
    ControlsMenuLimits().clear();
    ControlsMenuPlates().clear();
    ++ControlsGeneration();
}

} // namespace ui
} // namespace cse
