#pragma once

// Undefine the Windows API name macros before the VGUI interfaces are declared, so their member names stay
// CreateFont and GetClassName when a translation unit included windows.h first.
#pragma push_macro("GetClassName")
#pragma push_macro("CreateFont")
#undef GetClassName
#undef CreateFont

#include "Panel.h"
#include <algorithm>
#include <initializer_list>
#include <cwctype>
#include <cstdlib>
#include <typeinfo>
#include <cstdint>
#include <map>
#include <vector>
#include "vgui/ISurface.h"
#include "vgui/IPanel.h"
#include "vgui/IScheme.h"
#include "vgui/ISystem.h"
#include "../../public/vgui_background_controls.h"
#include "../../public/vgui_glass_optics.h"
#include "../../public/vgui_smoked_glass.h"

namespace vgui2 {
ISurface* surface();
IPanel* ipanel();
ISchemeManager* scheme();
ISystem* system();
class Menu;
namespace smoked {

inline Color ColorOf(cse::ui::Rgba color) {
    return Color(color.r, color.g, color.b, color.a);
}

inline float PixelScale() {
    int width = 0;
    int height = 0;
    surface()->GetScreenSize(width, height);
    return cse::ui::PixelScaleForHeight(height);
}

inline int Pixels(float value) {
    return static_cast<int>(std::lround(value * PixelScale()));
}

// Integer metrics convert to float exactly; the conversion is explicit for MSVC's /WX builds.
inline int Pixels(int value) {
    return Pixels(static_cast<float>(value));
}

inline float ResourceScale() {
    // Legacy form rows are 24 units; match the shared 32-pixel control height at the reference density.
    constexpr float LegacyRowHeight = 24.0f;
    return PixelScale() * static_cast<float>(cse::ui::ControlHeight) / LegacyRowHeight;
}

inline int ResourcePixels(int value) {
    return static_cast<int>(std::lround(static_cast<float>(value) * ResourceScale()));
}

inline int NormalizedPixels(int value) {
    return static_cast<int>(std::lround(static_cast<float>(value) / ResourceScale()));
}

inline void RefreshResourceBounds(Panel* panel) {
    const auto found = cse::ui::ControlsResourceGeometry().find(panel);
    if (found == cse::ui::ControlsResourceGeometry().end()) {
        return;
    }
    const auto& source = found->second;
    int screenWidth = 0;
    int screenHeight = 0;
    surface()->GetScreenSize(screenWidth, screenHeight);
    const auto position = [panel](const std::string& value, int extent, int current) {
        if (value.empty()) {
            return current;
        }
        const char* number = value.c_str();
        const char anchor = static_cast<char>(*number & 0xDF);
        if (anchor == 'R' || anchor == 'C') {
            ++number;
        }
        const int offset = panel->GetProportionalScaledValue(std::atoi(number));
        return anchor == 'R' ? extent - offset : (anchor == 'C' ? extent / 2 + offset : offset);
    };
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    panel->GetBounds(x, y, width, height);
    const int left = source.x.empty() ? x : position(source.x, screenWidth, x) + source.offsetX;
    const int top = source.y.empty() ? y : position(source.y, screenHeight, y) + source.offsetY;
    panel->SetBounds(left, top,
        source.hasWidth ? panel->GetProportionalScaledValue(source.width) : width,
        source.hasHeight ? panel->GetProportionalScaledValue(source.height) : height);
}

// Schemes are applied children first, so a parent replayed after its children resizes them again through
// their auto-resize pins. Replay the parent, then restore its descendants' own resource geometry.
inline void RefreshResourceTree(Panel* panel) {
    int width = 0;
    int height = 0;
    panel->GetSize(width, height);
    RefreshResourceBounds(panel);
    if (panel->GetWide() == width && panel->GetTall() == height) {
        return;
    }
    const auto descendants = [](Panel* parent, const auto& visit) -> void {
        for (int index = 0; index < parent->GetChildCount(); ++index) {
            if (Panel* child = parent->GetChild(index)) {
                RefreshResourceBounds(child);
                visit(child, visit);
            }
        }
    };
    descendants(panel, descendants);
}

inline bool CompactLayout() {
    int width = 0;
    int height = 0;
    surface()->GetScreenSize(width, height);
    constexpr int CompactScreenHeight = 600;
    return height < CompactScreenHeight;
}

inline HFont LayoutFont(Panel* panel, HFont candidate) {
    const auto selection = cse::ui::ControlsFonts().find(panel);
    return selection != cse::ui::ControlsFonts().end() && candidate == selection->second.themed
        ? static_cast<HFont>(selection->second.original) : candidate;
}

// The Counter-Strike team, class and buy menus. Their action rows read as a left-aligned list, like the
// Original menus, and their text uses the form size, bounded by each label's resource height.
inline bool InGameMenu(Panel* panel, bool includeBuyMenu) {
    for (Panel* parent = panel; parent; parent = parent->GetParent()) {
        const char* name = parent->GetName();
        if (!std::strcmp(name, "TeamMenu") || !std::strcmp(name, "ClassMenu") ||
            (includeBuyMenu && !std::strcmp(name, "BuyMenu"))) {
            return true;
        }
    }
    return false;
}

inline bool GameMenuAction(Panel* panel) {
    return !std::strcmp(panel->GetClassName(), "Button") && InGameMenu(panel, true);
}

template<typename Action, typename Item>
inline bool CenterCaption(Item* panel) {
    // Message-map names are inherited by image/map buttons with deliberate custom alignment.
    return cse::ui::ControlsSmokedGlass() && typeid(*panel) == typeid(Action) &&
        panel->GetImageCount() == 1 && panel->GetImageAtIndex(0) == panel->GetTextImage() &&
        !GameMenuAction(panel);
}

inline bool DocumentLayout(Panel* panel) {
    return !std::strcmp(panel->GetName(), "VGUITextWindow") || !std::strcmp(panel->GetName(), "ClientMOTD");
}

inline bool OptionsLayout(Panel* panel) {
    return !std::strcmp(panel->GetName(), "OptionsDialog");
}

inline bool ReadableFormText(Panel* panel) {
    if (!std::strcmp(panel->GetClassName(), "MenuItem") || InGameMenu(panel, true) ||
        (panel->GetParent() && DocumentLayout(panel->GetParent()))) {
        return true;
    }
    for (Panel* parent = panel->GetParent(); parent; parent = parent->GetParent()) {
        // The Options pages share body text; the Interface page matches its neighbours.
        if (!std::strcmp(parent->GetName(), "bottombar")) {
            return true;
        }
    }
    return false;
}

// Scheme fonts stay untouched. Only ordinary UI text is replaced; symbol/custom fonts keep their owner.
struct ReplacementFonts {
    std::uint64_t generation = 0;
    std::map<std::pair<int, int>, HFont> fonts;
};

// Replacement fonts by height and weight, rebuilt when the style generation changes.
inline ReplacementFonts& ReplacementFontCache() {
    static ReplacementFonts cache;
    if (cache.generation != cse::ui::ControlsGeneration()) {
        cache.fonts.clear();
        cache.generation = cse::ui::ControlsGeneration();
    }
    return cache;
}

inline bool ReplacementFont(HFont font) {
    for (const auto& entry : ReplacementFontCache().fonts) {
        if (entry.second == font) {
            return true;
        }
    }
    return false;
}

inline HFont TextFont(Panel* panel, IScheme* scheme, HFont candidate, bool title = false, int maximumTall = 0) {
    auto& selections = cse::ui::ControlsFonts();
    const auto previous = selections.find(panel);
    HFont original = candidate;
    // Any replacement font stands for the panel's scheme font, including one computed but not applied
    // (a caption measured at full size while a fitted size is still on screen).
    if (previous != selections.end() && (candidate == previous->second.themed || ReplacementFont(candidate))) {
        original = static_cast<HFont>(previous->second.original);
    }
    if (!cse::ui::ControlsSmokedGlass()) {
        selections.erase(panel);
        return original;
    }
    bool ordinary = title;
    bool smallText = false;
    bool bold = false;
    constexpr const char* TextAliases[]{"Default", "DefaultSmall", "DefaultVerySmall", "DefaultLarge",
        "DefaultBold", "DefaultSmallBold", "MenuLarge", "MenuItemFont", "LabelFont"};
    for (const char* alias : TextAliases) {
        if (original && original == scheme->GetFontEx(alias, panel->IsProportional(), panel->IsHDProportional())) {
            ordinary = true;
            smallText = std::strstr(alias, "Small") != nullptr;
            bold = std::strstr(alias, "Bold") != nullptr;
            break;
        }
    }
    // Dense resource-based pages need their original tab metrics on small screens.
    if (!ordinary || !original || (CompactLayout() && !std::strcmp(panel->GetName(), "tab"))) {
        selections.erase(panel);
        return original;
    }
    using cse::ui::MinimumBodyTextHeight;
    using cse::ui::MinimumSmallTextHeight;
    constexpr int TextVerticalPadding = 2;
    constexpr int NormalWeight = 400;
    constexpr int EmphasisWeight = 600;
    constexpr int FontAntialias = 0x010; // ISurface026's antialiased glyph flag.
    const bool formText = ReadableFormText(panel);
    const int minimumHeight = title ? cse::ui::MinimumTitleTextHeight
        : (smallText ? MinimumSmallTextHeight : MinimumBodyTextHeight);
    const int referenceHeight = title ? cse::ui::TitleTextHeight : (formText ? cse::ui::FormTextHeight
        : (smallText ? cse::ui::SmallTextHeight : cse::ui::BodyTextHeight));
    int tall = (std::max)(minimumHeight, Pixels(static_cast<float>(referenceHeight)));
    if (!title) {
        if (!formText) {
            tall = (std::min)(tall, (std::max)(MinimumSmallTextHeight, surface()->GetFontTall(original)));
        }
        if (panel->GetTall() > 0) {
            tall = (std::min)(tall, (std::max)(MinimumSmallTextHeight, panel->GetTall() - TextVerticalPadding));
        }
    }
    if (maximumTall > 0) {
        tall = (std::min)(tall, (std::max)(MinimumBodyTextHeight, maximumTall));
    }
    const int weight = bold ? EmphasisWeight : NormalWeight;
    HFont& font = ReplacementFontCache().fonts[{tall, weight}];
    if (!font) {
        const HFont created = surface()->CreateFont();
        if (surface()->AddGlyphSetToFont(created, "Arial", tall, weight, 0, 0, FontAntialias, 0, 0)) {
            font = created;
        }
    }
    if (!font) {
        return original;
    }
    if (!title && panel->GetTall() > 0 && surface()->GetFontTall(font) > panel->GetTall()) {
        return original;
    }
    selections[panel] = {original, font};
    return font;
}

// The largest replacement font whose caption fits the item's current width. Captions are fitted again whenever
// the owner lays the item out, so a button created narrow and widened later regains its full text size.
template<typename Item>
HFont FittedCaptionFont(Item* item) {
    HFont current = item->GetFont();
    if (!cse::ui::ControlsSmokedGlass() || item->GetWide() <= 0 ||
        !std::strcmp(item->GetClassName(), "MenuItem") || !std::strcmp(item->GetClassName(), "RadioButton") ||
        !std::strcmp(item->GetName(), "tab")) {
        return current;
    }
    const auto selection = cse::ui::ControlsFonts().find(item);
    if (selection == cse::ui::ControlsFonts().end()) {
        return current;
    }
    IScheme* itemScheme = vgui2::scheme()->GetIScheme(item->GetScheme());
    const HFont original = static_cast<HFont>(selection->second.original);
    HFont font = TextFont(item, itemScheme, current);
    constexpr int CaptionCells = 1024;
    wchar_t text[CaptionCells]{};
    item->GetText(text, CaptionCells);
    int width = 0;
    int height = 0;
    surface()->GetTextSize(font, text, width, height);
    if (width <= 0) {
        return font;
    }
    constexpr int HorizontalPadding = 8;
    const int availableWidth = (std::max)(1, item->GetWide() - Pixels(HorizontalPadding));
    if (width <= availableWidth) {
        return font;
    }
    constexpr int MinimumFittedHeight = cse::ui::MinimumBodyTextHeight;
    const int fontTall = surface()->GetFontTall(font);
    int fittedTall = (std::max)(MinimumFittedHeight,
        static_cast<int>(std::floor(static_cast<float>(fontTall) * availableWidth / width)));
    do {
        font = TextFont(item, itemScheme, font, false, fittedTall);
        surface()->GetTextSize(font, text, width, height);
    } while (width > availableWidth && fittedTall-- > MinimumFittedHeight);
    if (width > availableWidth) {
        int originalWidth = 0;
        int originalHeight = 0;
        surface()->GetTextSize(original, text, originalWidth, originalHeight);
        if (originalWidth < width) {
            return original;
        }
    }
    return font;
}

template<typename Item>
void FitCaption(Item* item) {
    const HFont font = FittedCaptionFont(item);
    if (font != item->GetFont()) {
        item->SetFont(font);
    }
}

inline const cse::ui::MenuMetrics& MetricsOf(const Menu* menu) {
    const auto& registry = cse::ui::ControlsMenuMetrics();
    const auto found = menu ? registry.find(menu) : registry.end();
    return found != registry.end() && found->second ? *found->second : cse::ui::DropdownMenuMetrics;
}

inline void UseMenuMetrics(const Menu* menu, const cse::ui::MenuMetrics& metrics) {
    cse::ui::ControlsMenuMetrics()[menu] = &metrics;
}

// The field font an owner such as a combo box hands its menu. Only Smoked layout reads it, so a switch back to
// the Original keeps the menu's stock item font and row height.
inline void UseMenuFieldFont(const Menu* menu, HFont font) {
    cse::ui::ControlsMenuFonts()[menu] = font;
}

inline HFont MenuFieldFont(const Menu* menu) {
    const auto& fonts = cse::ui::ControlsMenuFonts();
    const auto found = fonts.find(menu);
    return found != fonts.end() ? static_cast<HFont>(found->second) : 0;
}

// A read-only text panel, such as the tooltip window, that Smoked pads on every side.
inline void UseTextPadding(const Panel* panel, int vertical) {
    cse::ui::ControlsTextPadding()[panel] = vertical;
}

// The padding above and below a registered panel's text in Smoked, in pixels; 0 elsewhere.
inline int TextPadding(const Panel* panel) {
    if (!cse::ui::ControlsSmokedGlass()) {
        return 0;
    }
    const auto& padding = cse::ui::ControlsTextPadding();
    const auto found = padding.find(panel);
    return found != padding.end() ? Pixels(found->second) : 0;
}

inline int MenuHeight(const Menu* menu, int original) {
    return cse::ui::ControlsSmokedGlass() ? Pixels(static_cast<float>(MetricsOf(menu).rowHeight)) : original;
}

template<typename Item>
int MenuWidth(Item* item, int original) {
    if (!cse::ui::ControlsSmokedGlass()) {
        return original;
    }
    constexpr int MenuTextCells = 1024;
    wchar_t text[MenuTextCells]{};
    item->GetText(text, MenuTextCells);
    int width = 0;
    int height = 0;
    surface()->GetTextSize(item->GetFont(), text, width, height);
    return (std::max)(original, width) + Pixels(cse::ui::MenuWidthPadding);
}

template<typename Item>
bool MenuSeparator(Item* item) {
    if (item->IsCheckable() || item->HasMenu() || item->GetImageCount() > 1) {
        return false;
    }
    constexpr int TextCells = 1024;
    wchar_t text[TextCells]{};
    item->GetText(text, TextCells);
    for (const wchar_t character : text) {
        if (character && !std::iswspace(character)) {
            return false;
        }
    }
    return true;
}

template<typename Item>
void MenuAvailability(Item* item) {
    auto& availability = cse::ui::ControlsSeparators();
    if (cse::ui::ControlsSmokedGlass() && MenuSeparator(item)) {
        availability.emplace(item, item->IsEnabled());
        item->SetEnabled(false);
    } else {
        const auto original = availability.find(item);
        if (original != availability.end()) {
            item->SetEnabled(original->second);
            availability.erase(original);
        }
    }
}

template<typename Item>
int MenuRowHeight(Item* item) {
    const int rowHeight = Pixels(MetricsOf(item->GetParentMenu()).rowHeight);
    return MenuSeparator(item) ? Pixels(cse::ui::MenuSeparatorHeight) : (std::max)(rowHeight,
        surface()->GetFontTall(item->GetFont()) + Pixels(cse::ui::MenuRowTextPadding));
}

// Menus with their own text step use the title path: it is not capped by the row's current height, and it
// replaces the candidate even when it is not a scheme text alias, so register only menus with ordinary text.
template<typename Item>
HFont MenuItemFont(Item* item, IScheme* scheme, HFont candidate) {
    const int textHeight = MetricsOf(item->GetParentMenu()).textHeight;
    return textHeight > 0 ? TextFont(item, scheme, candidate, true, Pixels(static_cast<float>(textHeight)))
        : TextFont(item, scheme, candidate);
}

template<typename MenuType>
void RestoreMenuRows(MenuType* menu) {
    auto& rows = cse::ui::ControlsMenuRows();
    for (int index = 0; index < menu->GetItemCount(); ++index) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(index));
        const auto row = rows.find(item);
        if (row != rows.end()) {
            const bool visible = row->second.logical;
            rows.erase(row);
            item->SetVisible(visible);
        }
    }
}

template<typename MenuType>
void ScrollMenuRows(MenuType* menu, int first, int count) {
    RestoreMenuRows(menu);
    auto& rows = cse::ui::ControlsMenuRows();
    for (int index = 0; index < menu->GetItemCount(); ++index) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(index));
        if (!item) {
            continue;
        }
        const bool visible = item->IsVisible();
        const bool inRange = index >= first && index < first + count;
        item->SetVisible(visible && inRange);
        rows[item] = {visible, inRange};
    }
}

template<typename MenuType>
int MenuVisibleLimit(MenuType* menu, int current) {
    auto& limits = cse::ui::ControlsMenuLimits();
    auto entry = limits.find(menu);
    if (!cse::ui::ControlsSmokedGlass()) {
        const int requested = entry == limits.end() ? current : entry->second.requested;
        limits.erase(menu);
        return requested;
    }
    const int requested = entry == limits.end() || current != entry->second.applied
        ? current : entry->second.requested;
    int height = Pixels(MetricsOf(menu).rowHeight);
    for (int row = 0; row < menu->GetItemCount(); ++row) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(row));
        if (item && item->IsVisible()) {
            height = (std::max)(height, MenuRowHeight(item));
        }
    }
    int screenWide = 0;
    int screenTall = 0;
    surface()->GetScreenSize(screenWide, screenTall);
    const int available = (std::max)(1, (screenTall - Pixels(cse::ui::MenuScreenMargin)) / height);
    const int applied = (std::max)(1, (std::min)(requested, available));
    limits[menu] = {requested, applied};
    return applied;
}

template<typename MenuType>
int MenuTextInset(MenuType* menu) {
    for (int row = 0; row < menu->GetItemCount(); ++row) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(row));
        if (item && item->IsCheckable()) {
            return Pixels(cse::ui::MenuCheckTextInset);
        }
    }
    return Pixels(MetricsOf(menu).textInset);
}

template<typename MenuType>
void LayoutMenu(MenuType* menu, int fixedWidth, int minimumWidth, int scrollWidth) {
    const auto& metrics = MetricsOf(menu);
    const int padding = Pixels(metrics.padding);
    const int textInset = MenuTextInset(menu);
    int screenWide = 0;
    int screenTall = 0;
    surface()->GetScreenSize(screenWide, screenTall);
    int contentWide = 0;
    for (int row = 0; row < menu->GetItemCount(); ++row) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(row));
        if (!item) {
            continue;
        }
        MenuAvailability(item);
        constexpr int TextCells = 1024;
        wchar_t text[TextCells]{};
        item->GetText(text, TextCells);
        int width = 0;
        int height = 0;
        surface()->GetTextSize(item->GetFont(), text, width, height);
        const int trailing = Pixels(item->HasMenu() ? cse::ui::MenuCascadeTrailingInset : cse::ui::MenuTrailingInset);
        contentWide = (std::max)(contentWide, width + textInset + trailing);
    }
    int width = fixedWidth > 0 ? fixedWidth : (std::max)({minimumWidth, Pixels(metrics.minimumWidth),
        contentWide + padding + padding + scrollWidth});
    width = (std::min)(width, (std::max)(1, screenWide - padding - padding));
    const int itemWide = (std::max)(0, width - padding - padding - scrollWidth);
    int top = padding;
    for (int row = 0; row < menu->GetItemCount(); ++row) {
        auto* item = menu->GetMenuItem(menu->GetMenuID(row));
        if (!item || !item->IsVisible()) {
            continue;
        }
        const int tall = MenuRowHeight(item);
        item->SetBounds(padding, top, itemWide, tall);
        item->SetTextInset(textInset, 0);
        item->InvalidateLayout(false, false);
        top += tall;
    }
    menu->SetSize(width, top + padding);
}

inline Color SchemeColor(const char* name, Color original) {
    cse::ui::Rgba color{};
    if (cse::ui::ControlsSmokedGlass() && cse::ui::SmokedSchemeColor(name,
        {original.r(), original.g(), original.b(), original.a()}, color)) {
        return ColorOf(color);
    }
    return original;
}

inline cse::ui::MaterialRole Role(PanelMessageMap* map) {
    for (; map; map = map->baseMap) {
        const auto role = cse::ui::SmokedRole(map->pfnClassName ? map->pfnClassName() : nullptr);
        if (role != cse::ui::MaterialRole::None) {
            return role;
        }
    }
    return cse::ui::MaterialRole::None;
}

// Coverage of one corner quadrant of a whole-pixel radius, in 1/CornerSamples^2 steps. Row 0 and column 0 are
// the outermost pixels. Corners are cached per radius and stroke so anti-aliased shapes stay cheap to repaint.
struct CornerCoverage {
    int size = 0;
    std::vector<std::uint8_t> cells;
};

inline constexpr int CornerSamples = 4;
inline constexpr int FullCoverage = CornerSamples * CornerSamples;

inline const CornerCoverage& CornerMask(float radius, float stroke) {
    constexpr float KeyScale = 8.0f;
    static std::map<std::pair<int, int>, CornerCoverage> cache;
    const std::pair<int, int> key{static_cast<int>(std::lround(radius * KeyScale)),
        static_cast<int>(std::lround(stroke * KeyScale))};
    CornerCoverage& corner = cache[key];
    if (corner.size != 0 || radius <= 0.0f) {
        return corner;
    }
    corner.size = static_cast<int>(radius);
    corner.cells.assign(static_cast<size_t>(corner.size * corner.size), 0);
    const float inner = stroke > 0.0f ? (std::max)(0.0f, radius - stroke) : -1.0f;
    for (int row = 0; row < corner.size; ++row) {
        for (int column = 0; column < corner.size; ++column) {
            int covered = 0;
            for (int sampleY = 0; sampleY < CornerSamples; ++sampleY) {
                for (int sampleX = 0; sampleX < CornerSamples; ++sampleX) {
                    constexpr float SampleCenter = 0.5f;
                    const float dx = radius - (column + (sampleX + SampleCenter) / CornerSamples);
                    const float dy = radius - (row + (sampleY + SampleCenter) / CornerSamples);
                    const float distance = std::sqrt(dx * dx + dy * dy);
                    covered += distance <= radius && distance > inner ? 1 : 0;
                }
            }
            corner.cells[static_cast<size_t>(row * corner.size + column)] = static_cast<std::uint8_t>(covered);
        }
    }
    return corner;
}

// Paints the four mirrored corner quadrants; solid runs of full coverage are merged into one rectangle.
inline void PaintCorners(int x, int y, int width, int height, const CornerCoverage& corner, Color color) {
    const int size = corner.size;
    const auto pixel = [&](int column, int row, int coverage, int run) {
        const int alpha = coverage >= FullCoverage ? color.a() : color.a() * coverage / FullCoverage;
        if (alpha <= 0) {
            return;
        }
        surface()->DrawSetColor(Color(color.r(), color.g(), color.b(), alpha));
        const int mirroredColumn = width - column - run;
        const int mirroredRow = height - row - 1;
        surface()->DrawFilledRect(x + column, y + row, x + column + run, y + row + 1);
        if (mirroredColumn >= column + run) {
            surface()->DrawFilledRect(x + mirroredColumn, y + row, x + mirroredColumn + run, y + row + 1);
        }
        if (mirroredRow > row) {
            surface()->DrawFilledRect(x + column, y + mirroredRow, x + column + run, y + mirroredRow + 1);
            if (mirroredColumn >= column + run) {
                surface()->DrawFilledRect(x + mirroredColumn, y + mirroredRow, x + mirroredColumn + run,
                    y + mirroredRow + 1);
            }
        }
    };
    for (int row = 0; row < size; ++row) {
        int column = 0;
        while (column < size) {
            const int coverage = corner.cells[static_cast<size_t>(row * size + column)];
            int run = 1;
            while (column + run < size && corner.cells[static_cast<size_t>(row * size + column + run)] == coverage) {
                ++run;
            }
            pixel(column, row, coverage, run);
            column += run;
        }
    }
}

inline float ClampRadius(int width, int height, float radius) {
    constexpr float Half = 0.5f;
    if (!std::isfinite(radius) || radius < 1.0f) {
        return 0.0f;
    }
    return std::floor((std::min)(radius, (std::min)(width, height) * Half));
}

inline void Fill(int x, int y, int width, int height, float radius, Color color) {
    if (width <= 0 || height <= 0 || color.a() == 0) {
        return;
    }
    radius = ClampRadius(width, height, radius);
    const CornerCoverage& corner = CornerMask(radius, 0.0f);
    const int size = corner.size;
    surface()->DrawSetColor(color);
    if (size == 0) {
        surface()->DrawFilledRect(x, y, x + width, y + height);
        return;
    }
    if (height > size + size) {
        surface()->DrawFilledRect(x, y + size, x + width, y + height - size);
    }
    if (width > size + size) {
        surface()->DrawFilledRect(x + size, y, x + width - size, y + size);
        surface()->DrawFilledRect(x + size, y + height - size, x + width - size, y + height);
    }
    PaintCorners(x, y, width, height, corner, color);
}

inline void Outline(int width, int height, float radius, Color color, int x = 0, int y = 0) {
    if (width <= 0 || height <= 0) {
        return;
    }
    radius = ClampRadius(width, height, radius);
    constexpr float StrokeWidth = 1.0f;
    const CornerCoverage& corner = CornerMask(radius, StrokeWidth);
    const int size = corner.size;
    surface()->DrawSetColor(color);
    if (width > size + size) {
        surface()->DrawFilledRect(x + size, y, x + width - size, y + 1);
        surface()->DrawFilledRect(x + size, y + height - 1, x + width - size, y + height);
    }
    if (height > size + size) {
        surface()->DrawFilledRect(x, y + size, x + 1, y + height - size);
        surface()->DrawFilledRect(x + width - 1, y + size, x + width, y + height - size);
    }
    if (size > 0) {
        PaintCorners(x, y, width, height, corner, color);
    }
}

// Small circles need coverage at diagonal edges; one-pixel rounded-box outlines leave visible gaps.
inline void Circle(int x, int y, int diameter, Color color, float strokeWidth = 0.0f) {
    constexpr float HalfPixel = 0.5f;
    const float center = diameter * HalfPixel;
    const float radius = center - HalfPixel;
    const float innerRadius = radius - strokeWidth;
    for (int row = 0; row < diameter; ++row) {
        for (int column = 0; column < diameter; ++column) {
            const float dx = column + HalfPixel - center;
            const float dy = row + HalfPixel - center;
            const float distance = std::sqrt(dx * dx + dy * dy);
            float coverage = (std::clamp)(radius + HalfPixel - distance, 0.0f, 1.0f);
            if (strokeWidth > 0.0f) {
                coverage *= (std::clamp)(distance - innerRadius + HalfPixel, 0.0f, 1.0f);
            }
            const int alpha = static_cast<int>(std::lround(color.a() * coverage));
            if (alpha > 0) {
                surface()->DrawSetColor(Color(color.r(), color.g(), color.b(), alpha));
                surface()->DrawFilledRect(x + column, y + row, x + column + 1, y + row + 1);
            }
        }
    }
}

inline void Chevron(int width, int height, int direction, Color color, bool vertical = false, int x = 0, int y = 0) {
    constexpr int MinimumHalfSize = 2;
    constexpr int HeightDivisor = 6;
    const int half = (std::max)(MinimumHalfSize, (std::min)(width, height) / HeightDivisor);
    const int centerX = x + width / 2;
    const int centerY = y + height / 2;
    surface()->DrawSetColor(color);
    if (vertical) {
        surface()->DrawLine(centerX - half, centerY - direction * half / 2, centerX, centerY + direction * half / 2);
        surface()->DrawLine(centerX, centerY + direction * half / 2, centerX + half, centerY - direction * half / 2);
    } else {
        surface()->DrawLine(centerX - direction * half / 2, centerY - half, centerX + direction * half / 2, centerY);
        surface()->DrawLine(centerX + direction * half / 2, centerY, centerX - direction * half / 2, centerY + half);
    }
}

inline float Radius(Panel* panel, cse::ui::MaterialRole role) {
    (void)panel;
    const float radius = role == cse::ui::MaterialRole::Window || role == cse::ui::MaterialRole::Menu
        ? cse::ui::SurfaceRadius : cse::ui::ControlRadius;
    return static_cast<float>(Pixels(radius));
}

// The selection plate of a Smoked menu. It glides between rows on springs and fades in and out instead of jumping
// with the armed row; items paint only their pressed plate. Call from the menu's Paint, which runs after its glass
// background and before its items.
template<typename Item>
void PaintMenuPlate(const Menu* menu, Item* armed) {
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    const auto& metrics = MetricsOf(menu);
    auto& plate = cse::ui::ControlsMenuPlates()[menu];
    // A menu that was not painted for this long, such as one that was closed, opens with its plate in place.
    constexpr double ResumeSeconds = 0.25;
    const double now = system()->GetFrameTime();
    const bool resumed = plate.painted > 0.0 && now >= plate.painted && now - plate.painted < ResumeSeconds;
    const float seconds = resumed ? static_cast<float>(now - plate.painted) : 0.0f;
    plate.painted = now;
    const bool selectable = armed && armed->IsVisible() && armed->IsEnabled() && armed->IsArmed() &&
        !MenuSeparator(armed);
    const bool hovered = selectable && armed->IsCursorOver();
    // Quiet menus fill the row under the mouse and mark keyboard focus with the bar alone, and a pressed row takes
    // MenuPressed from its item; the other menus keep the plate and bar on the armed row, pressed or not.
    const bool filled = selectable && (!metrics.quietFocus || (hovered && !armed->IsDepressed()));
    const bool accented = selectable && !(metrics.quietFocus && hovered);
    if (selectable) {
        int x = 0;
        int y = 0;
        int wide = 0;
        int tall = 0;
        armed->GetBounds(x, y, wide, tall);
        if (!resumed || (plate.opacity.Value() <= 0.0f && plate.accent.Value() <= 0.0f)) {
            plate.top.Set(static_cast<float>(y));
            plate.height.Set(static_cast<float>(tall));
        } else {
            plate.top.Step(static_cast<float>(y), cse::ui::SmoothSpring, seconds);
            plate.height.Step(static_cast<float>(tall), cse::ui::SmoothSpring, seconds);
        }
        plate.x = x;
        plate.wide = wide;
    }
    const auto fade = [&](cse::ui::Spring& spring, bool on) {
        const float target = on ? 1.0f : 0.0f;
        if (resumed) {
            spring.Step(target, cse::ui::SnapSpring, seconds);
        } else {
            spring.Set(target);
        }
        return (std::clamp)(spring.Value(), 0.0f, 1.0f);
    };
    const float fill = fade(plate.opacity, filled);
    const float accent = fade(plate.accent, accented);
    const int top = static_cast<int>(std::lround(plate.top.Value()));
    const int height = static_cast<int>(std::lround(plate.height.Value()));
    const auto faded = [](cse::ui::Rgba color, float opacity) {
        const Color base = ColorOf(color);
        return Color(base.r(), base.g(), base.b(), static_cast<int>(std::lround(base.a() * opacity)));
    };
    if (fill > 0.0f) {
        Fill(plate.x, top, plate.wide, height, static_cast<float>(Pixels(metrics.rowRadius)),
            faded(cse::ui::Selection, fill));
    }
    if (accent > 0.0f) {
        const int barInset = Pixels(metrics.accentBarInset);
        Fill(plate.x, top + barInset, Pixels(cse::ui::MenuAccentBarWidth), height - barInset - barInset, 0,
            faded(cse::ui::Accent, accent));
    }
}

// Custom dialog shells retain their resource geometry and share the same material.
inline void Decorations(std::initializer_list<Panel*> panels) {
    auto& visibility = cse::ui::ControlsDecorations();
    for (Panel* panel : panels) {
        if (cse::ui::ControlsSmokedGlass()) {
            visibility.emplace(panel, panel->IsVisible());
            panel->SetVisible(false);
        } else {
            const auto original = visibility.find(panel);
            if (original != visibility.end()) {
                panel->SetVisible(original->second);
                visibility.erase(original);
            }
        }
    }
}

// Whether a surface that fills its panel floats above other panels as a window or a popup menu. Frames that only
// display something during play, such as the scoreboard and the tutor's messages, belong to the HUD.
inline bool Floating(Panel* panel, cse::ui::MaterialRole role) {
    const VPANEL handle = panel->GetVPanel();
    if (!ipanel()->IsPopup(handle)) {
        return false;
    }
    if (role == cse::ui::MaterialRole::Menu) {
        return true;
    }
    // The scoreboard takes the mouse while spectating, so its input state does not tell it from a window.
    return role == cse::ui::MaterialRole::Window && ipanel()->IsMouseInputEnabled(handle) &&
        std::strcmp(panel->GetName(), "ClientScoreBoard") != 0;
}

inline void PaintSurface(Panel* panel, const cse::ui::BackdropRect& local, cse::ui::MaterialRole role,
    bool floating) {
    cse::ui::BackdropRect bounds{};
    ipanel()->GetAbsPos(panel->GetVPanel(), bounds.x, bounds.y);
    bounds.x += local.x;
    bounds.y += local.y;
    bounds.width = local.width;
    bounds.height = local.height;
    int right = 0;
    int bottom = 0;
    cse::ui::BackdropRect clip{};
    ipanel()->GetClipRect(panel->GetVPanel(), clip.x, clip.y, right, bottom);
    clip.width = right - clip.x;
    clip.height = bottom - clip.y;
    const auto* style = cse::ui::ControlsStyle();
    // SmokedBackdrop is fully opaque, so popups cover the foreground controls behind them completely.
    static_assert(cse::ui::SmokedBackdrop.opacityTop == 1.0f && cse::ui::SmokedBackdrop.opacityBottom == 1.0f,
        "Smoked surfaces and popup menus rely on an opaque captured-world composite");
    if (floating) {
        // The glass is opaque whatever the panel's colour, so the shadow has one strength, too.
        cse::ui::BeginStyleFloatingSurface(style, bounds, Radius(panel, role));
    }
    const bool drawn = style && style->DrawSurface(&bounds, &clip, &cse::ui::SmokedBackdrop, Radius(panel, role));
    if (!drawn) {
        const Color fallback = ColorOf(cse::ui::SurfaceFallback);
        Fill(local.x, local.y, bounds.width, bounds.height, Radius(panel, role), fallback);
    }
    const Color glaze = ColorOf(cse::ui::GlazeFor(drawn && cse::ui::LiquidGlass(style)));
    Fill(local.x, local.y, bounds.width, bounds.height, Radius(panel, role), glaze);
    Outline(bounds.width, bounds.height, Radius(panel, role),
        ColorOf(floating ? cse::ui::FloatingEdge : cse::ui::Edge), local.x, local.y);
}

// A surface on part of a panel is embedded, as the chat box and the spectator bar are, and casts no shadow.
inline void Surface(Panel* panel, const cse::ui::BackdropRect& local,
    cse::ui::MaterialRole role = cse::ui::MaterialRole::Window) {
    PaintSurface(panel, local, role, false);
}

inline void Surface(Panel* panel, cse::ui::MaterialRole role = cse::ui::MaterialRole::Window) {
    PaintSurface(panel, {0, 0, panel->GetWide(), panel->GetTall()}, role, Floating(panel, role));
}

inline bool Background(Panel* panel, PanelMessageMap* map) {
    if (!cse::ui::ControlsSmokedGlass()) {
        return false;
    }
    const auto role = Role(map);
    const Color color = panel->GetBgColor();
    const bool material = role == cse::ui::MaterialRole::Menu ||
        (role == cse::ui::MaterialRole::Window && color.a() != 0);
    if (material) {
        Surface(panel, role);
        return true;
    }
    if (color.a() != 0) {
        Fill(0, 0, panel->GetWide(), panel->GetTall(),
            (role == cse::ui::MaterialRole::Control || role == cse::ui::MaterialRole::Content)
                ? Radius(panel, role) : 0.0f, color);
    }
    return true;
}

inline bool Border(Panel* panel, PanelMessageMap* map) {
    if (!cse::ui::ControlsSmokedGlass()) {
        return false;
    }
    const auto role = Role(map);
    if (role == cse::ui::MaterialRole::Label ||
        role == cse::ui::MaterialRole::Container || role == cse::ui::MaterialRole::MenuRow ||
        role == cse::ui::MaterialRole::Window || role == cse::ui::MaterialRole::Menu) {
        return true;
    }
    // Lists show focus through their selection; a ring around the whole table would only add weight.
    const char* className = panel->GetClassName();
    const bool list = !std::strcmp(className, "ListPanel") || !std::strcmp(className, "SectionedListPanel");
    const bool focusRing = panel->HasFocus() && panel->IsEnabled() && !GameMenuAction(panel) && !list;
    const auto color = focusRing ? cse::ui::Accent : cse::ui::Edge;
    Outline(panel->GetWide(), panel->GetTall(), Radius(panel, role), ColorOf(color));
    return true;
}

// Message and query boxes as alerts: the message centred under the header, then a row of equal-width actions
// across the content width. The box keeps its centre while it resizes. minimumWidth is in design units.
inline constexpr int MinimumAlertWidth = 360;

template<typename Box, typename Text, typename Action>
inline void LayoutAlert(Box* box, Text* message, std::initializer_list<Action*> actions,
    int minimumWidth = MinimumAlertWidth) {
    constexpr int MinimumActionWidth = 96;
    constexpr int MessageGap = 20;
    const int inset = Pixels(cse::ui::WindowInset);
    const int header = Pixels(cse::ui::WindowHeaderHeight);
    const int gap = Pixels(cse::ui::ContentGap);
    const int actionGap = Pixels(cse::ui::TitleButtonGap);
    const int actionTall = Pixels(cse::ui::ControlHeight);
    const int actionPadding = Pixels(cse::ui::FieldTextInset);
    int actionWide = Pixels(MinimumActionWidth);
    int count = 0;
    for (Action* action : actions) {
        if (!action || !action->IsVisible()) {
            continue;
        }
        int width = 0;
        int height = 0;
        action->GetContentSize(width, height);
        actionWide = (std::max)(actionWide, width + actionPadding + actionPadding);
        ++count;
    }
    int messageWide = 0;
    int messageTall = 0;
    message->GetContentSize(messageWide, messageTall);
    const int rowWide = count * actionWide + (count > 1 ? (count - 1) * actionGap : 0);
    const int wide = (std::max)({Pixels(minimumWidth), messageWide + inset + inset, rowWide + inset + inset});
    const int tall = header + gap + messageTall + Pixels(MessageGap) + actionTall + inset;
    int x = 0;
    int y = 0;
    box->GetPos(x, y);
    if (box->GetWide() != wide || box->GetTall() != tall) {
        box->SetBounds(x + (box->GetWide() - wide) / 2, y + (box->GetTall() - tall) / 2, wide, tall);
    }
    message->SetBounds((wide - messageWide) / 2, header + gap, messageWide, messageTall);
    if (count == 0) {
        return;
    }
    const int span = wide - inset - inset;
    const int buttonWide = (span - (count - 1) * actionGap) / count;
    int left = inset;
    for (Action* action : actions) {
        if (!action || !action->IsVisible()) {
            continue;
        }
        action->SetBounds(left, tall - inset - actionTall, buttonWide, actionTall);
        left += buttonWide + actionGap;
    }
}

// The Original bounds of controls a window lays out differently in Smoked, recorded once its resources are
// applied so that a change back to the Original can put them where the resources did. The controls must be
// owned by the window that keeps this record.
class OriginalBounds {
public:
    void Add(Panel* panel) {
        if (!panel) {
            return;
        }
        Entry entry{panel};
        panel->GetBounds(entry.x, entry.y, entry.wide, entry.tall);
        entries_.push_back(entry);
    }
    void AddChildren(Panel* window) {
        for (int index = 0; index < window->GetChildCount(); ++index) {
            Add(window->GetChild(index));
        }
    }
    void Restore() const {
        for (const Entry& entry : entries_) {
            entry.panel->SetBounds(entry.x, entry.y, entry.wide, entry.tall);
        }
    }

private:
    struct Entry {
        Panel* panel;
        int x = 0;
        int y = 0;
        int wide = 0;
        int tall = 0;
    };
    std::vector<Entry> entries_;
};

} // namespace smoked
} // namespace vgui2

#pragma pop_macro("CreateFont")
#pragma pop_macro("GetClassName")
