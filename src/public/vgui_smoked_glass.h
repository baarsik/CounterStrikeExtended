#pragma once

#include "vgui_backdrop.h"
#include "vgui_style.h"
#include <cstring>

namespace cse {
namespace ui {

struct Rgba {
    int r;
    int g;
    int b;
    int a;
};

inline constexpr Rgba Text{235, 232, 226, 255};
inline constexpr Rgba SecondaryText{174, 170, 162, 255};
inline constexpr Rgba DisabledText{132, 136, 136, 255};
inline constexpr Rgba Accent{228, 177, 55, 255};
// The default (Enter) button is filled with the accent; its states brighten and sink like the menu rows.
inline constexpr Rgba AccentHover{240, 194, 84, 255};
inline constexpr Rgba AccentPressed{194, 148, 40, 255};
inline constexpr Rgba OnAccentText{30, 24, 14, 255};
// Segmented tab rows: a quiet track with a raised pill for the selected page.
inline constexpr Rgba SegmentSelected{235, 232, 226, 38};
inline constexpr Rgba SegmentHighlight{255, 255, 255, 30};
inline constexpr Rgba SegmentSeparator{235, 232, 226, 28};
// Sliders: a thin track filled with the accent up to a round knob.
inline constexpr Rgba SliderTrack{235, 241, 243, 46};
inline constexpr Rgba SliderKnob{238, 235, 229, 255};
inline constexpr Rgba KnobShadow{0, 0, 0, 96};
inline constexpr Rgba SliderTick{174, 170, 162, 120};
inline constexpr int SliderKnobDiameter = 18;
inline constexpr int SliderTrackHeight = 4;
inline constexpr int SliderTickHeight = 4;
inline constexpr int SliderTickGap = 6;
// Progress bars: a capsule track filled with the accent, like the slider track but thicker.
inline constexpr int ProgressTrackHeight = 6;
// Scroll bars have no arrows: a thin pill thumb that thickens while it is dragged or hovered.
inline constexpr Rgba ScrollThumb{235, 232, 226, 84};
inline constexpr Rgba ScrollThumbActive{235, 232, 226, 150};
inline constexpr int ScrollThumbWidth = 6;
inline constexpr int ScrollThumbActiveWidth = 8;
inline constexpr int ScrollThumbInset = 2;
inline constexpr Rgba Content{38, 35, 30, 160};
inline constexpr Rgba SurfaceFallback{43, 39, 33, 255};
inline constexpr Rgba Field{38, 35, 30, 154};
inline constexpr Rgba Control{235, 241, 243, 12};
inline constexpr Rgba Hover{228, 177, 55, 26};
inline constexpr Rgba Selection{228, 177, 55, 48};
inline constexpr Rgba TextSelection{91, 76, 45, 255};
inline constexpr Rgba TextSelectionInactive{65, 59, 47, 255};
inline constexpr Rgba Edge{232, 224, 208, 48};
inline constexpr Rgba Glaze{68, 62, 53, 112};
inline constexpr Rgba Transparent{0, 0, 0, 0};
inline constexpr int WindowInset = 16;
inline constexpr int WindowHeaderHeight = 48;
inline constexpr int TitleButtonSize = 20;
inline constexpr int TitleButtonGap = 8;
inline constexpr int ScrollbarWidth = 18;
inline constexpr int ControlHeight = 32;
inline constexpr int RadioDotDiameter = 6;
inline constexpr int RadioDiameter = 18;
inline constexpr int RadioTextGap = 10;
inline constexpr int CheckBoxSize = 18;
inline constexpr int CheckBoxRadius = 5;
inline constexpr Rgba CheckBoxEdge{232, 224, 208, 96};
inline constexpr float SurfaceRadius = 14.0f;
inline constexpr float ControlRadius = 8.0f;

// Metrics are authored at 1080 lines and scaled between these bounds by every Smoked painter.
inline constexpr float ReferenceScreenHeight = 1080.0f;
inline constexpr float MinimumPixelScale = 0.75f;
inline constexpr float MaximumPixelScale = 1.0f;

// Replacement text heights at the reference density, and the smallest heights scaling may produce.
inline constexpr int TitleTextHeight = 24;
inline constexpr int FormTextHeight = 20;
inline constexpr int BodyTextHeight = 16;
inline constexpr int SmallTextHeight = 14;
inline constexpr int MinimumTitleTextHeight = 18;
inline constexpr int MinimumBodyTextHeight = 12;
inline constexpr int MinimumSmallTextHeight = 11;

// Shared by both VGUI2 control copies so their menus stay identical.
inline constexpr int MenuRowHeight = 36;
inline constexpr int MenuSeparatorHeight = 12;
inline constexpr int MenuRowTextPadding = 12;
inline constexpr int MenuPadding = 6;
inline constexpr int MenuCascadeGap = 6;
inline constexpr int MenuScreenMargin = 24;
inline constexpr int MenuScrollbarWidth = 14;
inline constexpr int MenuWidthPadding = 40;
inline constexpr int MenuTextInset = 16;
inline constexpr int MenuCheckTextInset = 34;
inline constexpr int MenuTrailingInset = 16;
inline constexpr int MenuCascadeTrailingInset = 30;
inline constexpr int MenuCascadeGutter = 24;
inline constexpr int MenuImageGap = 4;
inline constexpr int MenuRowRadius = 6;
inline constexpr int MenuAccentBarWidth = 3;
inline constexpr int MenuAccentBarInset = 4;
inline constexpr int MenuMinimumWidth = 120;

// Per-menu layout. Dropdowns use the shared menu tokens; the GameUI main menu is a larger step.
struct MenuMetrics {
    int rowHeight;
    int padding;
    int textInset;
    int minimumWidth;
    int rowRadius;
    int accentBarInset;
    int textHeight; // Zero keeps the text size chosen by the item's owner.
    bool quietFocus; // Focus without the cursor shows only the accent bar; the plate follows the cursor.
};

inline constexpr MenuMetrics DropdownMenuMetrics{MenuRowHeight, MenuPadding, MenuTextInset, MenuMinimumWidth,
    MenuRowRadius, MenuAccentBarInset, 0, false};

inline constexpr int GameMenuRowHeight = 48; // Matches the Original game menu's MenuItemHeight.
inline constexpr int GameMenuPadding = 8;
inline constexpr int GameMenuTextInset = 20;
inline constexpr int GameMenuMinimumWidth = 320;
inline constexpr int GameMenuRowRadius = 8;
inline constexpr int GameMenuAccentBarInset = 10;
inline constexpr int GameMenuTextHeight = 22;
inline constexpr MenuMetrics GameMenuMetrics{GameMenuRowHeight, GameMenuPadding, GameMenuTextInset,
    GameMenuMinimumWidth, GameMenuRowRadius, GameMenuAccentBarInset, GameMenuTextHeight, true};

// Right-click menus are compact: body text in short rows, as in a desktop context menu.
inline constexpr int ContextMenuRowHeight = 28;
inline constexpr int ContextMenuTextInset = 12;
inline constexpr int ContextMenuMinimumWidth = 180;
inline constexpr MenuMetrics ContextMenuMetrics{ContextMenuRowHeight, MenuPadding, ContextMenuTextInset,
    ContextMenuMinimumWidth, MenuRowRadius, MenuAccentBarInset, BodyTextHeight, false};

// A combo box list continues its field: compact rows in the field's own font.
inline constexpr MenuMetrics ComboMenuMetrics{ContextMenuRowHeight, MenuPadding, ContextMenuTextInset,
    MenuMinimumWidth, MenuRowRadius, MenuAccentBarInset, 0, false};

// Pressed menu rows sink below the glaze instead of brightening.
inline constexpr Rgba MenuPressed{12, 11, 9, 115};

inline constexpr int ComboButtonSize = 24;
inline constexpr int ComboButtonInset = 4;
inline constexpr int ComboDropDownGap = 4;
inline constexpr int FieldTextInset = 12;
// Space above and below a tooltip's text; its sides use FieldTextInset.
inline constexpr int TooltipTextPadding = 8;

inline constexpr int ContentGap = 12;
inline constexpr int ActionButtonWidth = 88;
inline constexpr int HeaderDividerInset = 20;
// Keeps a window title clear of the close button group at the trailing edge.
inline constexpr int TitleTrailingReserve = 90;
inline constexpr BackdropStyle SmokedBackdrop{1.0f, 1.0f, 0.58f};
// Per-channel ceiling for the darkened backdrop under Glaze. It bounds backdrop luminance near 0.03, so
// SecondaryText keeps at least 4.5:1 and DisabledText 3:1 over bright scenes; dark scenes are unaffected.
inline constexpr float SmokedBackdropCeiling = 48.0f / 255.0f;
inline constexpr int MaximumColor = 255;

inline float PixelScaleForHeight(int screenHeight) {
    return (std::clamp)(screenHeight / ReferenceScreenHeight, MinimumPixelScale, MaximumPixelScale);
}

inline int LegacyAlpha(int alpha) {
    return MaximumColor - (std::clamp)(alpha, 0, MaximumColor);
}

// Pixel-center geometry is shared by the GPU material and the no-blur surface fallback.
inline float RoundedInset(float width, float height, float radius, float y) {
    if (!(width > 0.0f) || !(height > 0.0f) || !std::isfinite(radius) || radius <= 0.0f) {
        return 0.0f;
    }
    constexpr float Half = 0.5f;
    radius = (std::min)(radius, (std::min)(width, height) * Half);
    const float distance = (std::min)(y, height - y);
    if (distance >= radius) {
        return 0.0f;
    }
    const float offset = radius - (std::max)(0.0f, distance);
    return radius - std::sqrt((std::max)(0.0f, radius * radius - offset * offset));
}

inline int RoundedCornerRows(int width, int height, float radius) {
    if (!std::isfinite(radius) || radius <= 0.0f || width <= 0 || height <= 0) {
        return 0;
    }
    constexpr float Half = 0.5f;
    return (std::min)(height / 2, static_cast<int>(std::ceil(
        (std::min)(radius, (std::min)(width, height) * Half))));
}

// Only the rounded corners need scanlines. Straight edges remain a handful of surface draws.
template<typename Paint>
void VisitRoundedFill(int width, int height, float radius, Paint paint) {
    if (width <= 0 || height <= 0) {
        return;
    }
    const int corners = RoundedCornerRows(width, height, radius);
    if (height > corners + corners) {
        paint(0, corners, width, height - corners);
    }
    for (int row = 0; row < corners; ++row) {
        constexpr float PixelCenter = 0.5f;
        const int inset = static_cast<int>(std::ceil(RoundedInset(static_cast<float>(width),
            static_cast<float>(height), radius, row + PixelCenter)));
        if (inset < width - inset) {
            paint(inset, row, width - inset, row + 1);
            paint(inset, height - row - 1, width - inset, height - row);
        }
    }
}

template<typename Paint>
void VisitRoundedOutline(int width, int height, float radius, Paint paint) {
    if (width <= 0 || height <= 0) {
        return;
    }
    constexpr int ThinShape = 2;
    if (width <= ThinShape || height <= ThinShape) {
        VisitRoundedFill(width, height, radius, paint);
        return;
    }
    const int corners = (std::max)(1, RoundedCornerRows(width, height, radius));
    constexpr float PixelCenter = 0.5f;
    const int topInset = static_cast<int>(std::ceil(RoundedInset(static_cast<float>(width),
        static_cast<float>(height), radius, PixelCenter)));
    if (topInset < width - topInset) {
        paint(topInset, 0, width - topInset, 1);
        paint(topInset, height - 1, width - topInset, height);
    }
    for (int row = 1; row < corners; ++row) {
        const int inset = static_cast<int>(std::ceil(RoundedInset(static_cast<float>(width),
            static_cast<float>(height), radius, row + PixelCenter)));
        paint(inset, row, inset + 1, row + 1);
        paint(width - inset - 1, row, width - inset, row + 1);
        paint(inset, height - row - 1, inset + 1, height - row);
        paint(width - inset - 1, height - row - 1, width - inset, height - row);
    }
    if (height > corners + corners) {
        paint(0, corners, 1, height - corners);
        paint(width - 1, corners, width, height - corners);
    }
}

enum class MaterialRole { None, Window, Menu, Container, Content, Control, MenuRow, Label };

struct SpectatorRailLayout {
    BackdropRect surface;
    BackdropRect settings;
    BackdropRect previous;
    BackdropRect player;
    BackdropRect health;
    BackdropRect next;
    BackdropRect camera;
};

// Without a health readout (free look, or a target without details) the player field takes its place.
inline SpectatorRailLayout SpectatorRail(int width, int height, int fontTall, bool withHealth = true) {
    width = (std::max)(0, width);
    height = (std::max)(0, height);
    fontTall = (std::max)(1, fontTall);
    constexpr int MinimumControlHeight = 32;
    constexpr int TextVerticalPadding = 12;
    constexpr int MaximumMargin = 16;
    constexpr int MaximumGap = 8;
    constexpr int SettingsTextCells = 14;
    constexpr int CameraTextCells = 22;
    constexpr int PlayerGroupCells = 32;
    constexpr int HealthTextCells = 10;
    const int margin = (std::min)({MaximumMargin, width / 32, height / 8});
    const int gap = (std::min)(MaximumGap, width / 80);
    const int tall = (std::min)(height - margin - margin,
        (std::max)(MinimumControlHeight, fontTall + TextVerticalPadding));
    const int centerGap = (std::min)(gap * 2, width / 12);
    const int y = (std::max)(0, height - margin - centerGap - tall);
    const int settingsWide = (std::min)(width / 5, fontTall * SettingsTextCells);
    const int cameraWide = (std::min)(width / 4, fontTall * CameraTextCells);
    const int left = margin + settingsWide + gap;
    const int right = (std::max)(left, width - margin - cameraWide - gap);
    const int centerWide = (std::min)(right - left, fontTall * PlayerGroupCells);
    const int center = (std::clamp)((width - centerWide) / 2, left, right - centerWide);
    const int arrowWide = (std::min)(tall, centerWide / 6);
    const int healthWide = withHealth ? (std::min)(fontTall * HealthTextCells, centerWide / 3) : 0;
    const int healthGap = withHealth ? centerGap : 0;
    const int nameWide = (std::max)(0, centerWide - arrowWide - arrowWide - healthWide - centerGap * 2 - healthGap);
    SpectatorRailLayout result{};
    result.surface = {margin, (std::max)(0, y - centerGap), (std::max)(0, width - margin - margin),
        (std::min)(height - margin - (std::max)(0, y - centerGap), tall + centerGap * 2)};
    result.settings = {margin + gap, y, (std::max)(0, settingsWide - gap), tall};
    result.previous = {center, y, arrowWide, tall};
    result.player = {center + arrowWide + centerGap, y, nameWide, tall};
    result.health = {result.player.x + nameWide + healthGap, y, healthWide, tall};
    result.next = {result.health.x + healthWide + centerGap, y, arrowWide, tall};
    result.camera = {width - margin - cameraWide, y, (std::max)(0, cameraWide - gap), tall};
    return result;
}

// Killfeed rows the local player took part in get a glass pill behind the row. Credit is a kill or an
// assist; Death wins for a suicide because the player lost the life. Other rows stay transparent.
enum class KillfeedInvolvement { None, Credit, Death };

inline constexpr int KillfeedPaddingX = 10;
inline constexpr int KillfeedPaddingY = 4;
// Adjacent pills never touch, even when the row pitch is barely taller than the text.
inline constexpr int KillfeedPillSeparation = 2;
inline constexpr int KillfeedCreditEdgeAlpha = 140; // Accent at 55%.
inline constexpr Rgba KillfeedCreditEdge{Accent.r, Accent.g, Accent.b, KillfeedCreditEdgeAlpha};

inline KillfeedInvolvement KillfeedRole(int local, int killer, int victim, int assistant) {
    if (local <= 0) {
        return KillfeedInvolvement::None;
    }
    if (victim == local) {
        return KillfeedInvolvement::Death;
    }
    if (killer == local || assistant == local) {
        return KillfeedInvolvement::Credit;
    }
    return KillfeedInvolvement::None;
}

// The row spans [left, right) horizontally and [top, top + height) vertically; pitch is the distance
// between row tops. Vertical padding shrinks so neighbouring pills keep their separation.
inline BackdropRect KillfeedPill(int left, int top, int right, int height, int pitch, int paddingX, int paddingY) {
    height = (std::max)(0, height);
    paddingX = (std::max)(0, paddingX);
    const int spare = (std::max)(0, pitch - height - KillfeedPillSeparation) / 2;
    paddingY = (std::clamp)(paddingY, 0, spare);
    return {left - paddingX, top - paddingY, (std::max)(0, right - left) + paddingX + paddingX,
        height + paddingY + paddingY};
}

inline MaterialRole SmokedRole(const char* className) {
    if (!className) {
        return MaterialRole::None;
    }
    if (!std::strcmp(className, "Frame")) {
        return MaterialRole::Window;
    }
    if (!std::strcmp(className, "Menu")) {
        return MaterialRole::Menu;
    }
    if (!std::strcmp(className, "MenuItem")) {
        return MaterialRole::MenuRow;
    }
    if (!std::strcmp(className, "Panel") || !std::strcmp(className, "PropertySheet") ||
        !std::strcmp(className, "PropertyPage")) {
        return MaterialRole::Container;
    }
    if (!std::strcmp(className, "Button") || !std::strcmp(className, "ComboBox")) {
        return MaterialRole::Control;
    }
    constexpr const char* ContentClasses[]{"TextEntry", "RichText", "ListPanel", "SectionedListPanel",
        "ScrollBarSlider", "Slider"};
    for (const char* name : ContentClasses) {
        if (!std::strcmp(className, name)) {
            return MaterialRole::Content;
        }
    }
    return !std::strcmp(className, "Label") ? MaterialRole::Label : MaterialRole::None;
}

inline bool SmokedSchemeColor(const char* name, Rgba original, Rgba& result) {
    if (!name) {
        return false;
    }
    struct Entry {
        const char* name;
        Rgba color;
    };
    static constexpr Entry Colors[]{
        {"InGameDesktop/MenuColor", Text}, {"InGameDesktop/ArmedMenuColor", Text},
        {"InGameDesktop/DepressedMenuColor", Accent}, {"InGameDesktop/MenuHintColor", SecondaryText},
        {"InGameDesktop/BlurMenuColor", Transparent}, {"SelectionBG", Selection},
        {"FgColor", Text}, {"BaseText", Text}, {"WindowFgColor", Text}, {"Label.TextColor", Text},
        {"LabelText", Text}, {"LabelFgColor", Text}, {"BrightText", Text},
        {"BrightControlText", Text}, {"BrightBaseText", Text}, {"ControlText", Text},
        {"ButtonFgColor", Text}, {"ButtonArmedFgColor", Text}, {"ButtonDepressedFgColor", Text},
        {"MapDescriptionText", Text}, {"Menu/FgColor", Text}, {"Menu/ArmedFgColor", Text}, {"MenuItem/FgColor", Text},
        {"MenuItem/ArmedFgColor", Text}, {"SelectionFgColor", Text}, {"ListSelectionFgColor", Text},
        {"LabelDimText", SecondaryText}, {"DimBaseText", SecondaryText}, {"DisabledText", DisabledText},
        {"FgColorDim", SecondaryText}, {"DisabledFgColor1", Transparent}, {"DisabledFgColor2", DisabledText},
        {"WindowDisabledFgColor", DisabledText}, {"Label.DisabledFgColor1", Transparent},
        {"Label.DisabledFgColor2", DisabledText}, {"Menu/DisabledFgColor", DisabledText},
        {"ButtonBgColor", Control}, {"ButtonArmedBgColor", Hover}, {"ButtonDepressedBgColor", Selection},
        {"MenuButton/ButtonBgColor", Transparent}, {"MenuButton/ButtonArrowColor", SecondaryText},
        {"MenuButton/ArmedArrowColor", Text},
        {"Menu/BgColor", Transparent}, {"Menu/ArmedBgColor", Selection}, {"MenuItem/BgColor", Transparent},
        {"MenuItem/ArmedBgColor", Selection}, {"WindowBgColor", Field}, {"ListBgColor", Content},
        {"LabelBgColor", Transparent}, {"BuddyListBgColor", Content},
        {"BuddyButton/FgColor1", Text}, {"BuddyButton/FgColor2", SecondaryText},
        {"BuddyButton/ArmedFgColor1", Text}, {"BuddyButton/ArmedFgColor2", Text},
        {"BuddyButton/ArmedBgColor", Selection}, {"SectionTextColor", SecondaryText},
        {"SectionDividerColor", Edge}, {"Slider/SliderFgColor", Accent}, {"SliderTickColor", SecondaryText},
        {"SliderTrackColor", Edge}, {"ScrollBarSlider/ScrollBarSliderFgColor", SecondaryText},
        {"ScrollBarSlider/ScrollBarSliderBgColor", Content}, {"CheckBgColor", Field},
        {"CheckButtonBorder1", Edge}, {"CheckButtonBorder2", Edge}, {"CheckButtonCheck", Accent},
        {"WindowDisabledBgColor", Content}, {"ControlBG", Content}, {"SelectionBgColor", Selection},
        {"SelectionBG2", Hover}, {"TitleBarBgColor", Transparent}, {"TitleBarDisabledBgColor", Transparent},
        {"TitleBarFgColor", Text}, {"TitleBarDisabledFgColor", SecondaryText},
        {"TitleButtonBgColor", Transparent}, {"TitleButtonDisabledBgColor", Transparent},
        {"TitleButtonFgColor", Text}, {"TitleButtonDisabledFgColor", SecondaryText},
        {"BorderBright", Edge}, {"BorderDark", Edge}, {"BorderSelection", Accent},
        {"ButtonFocusBorder", Accent}, {"TextCursorColor", Text},
        {"PropertySheet.SelectedTextColor", Accent}, {"PropertySheet.TextColor", SecondaryText}
    };
    if (!std::strcmp(name, "BgColor")) {
        result = original.a == 0 ? Transparent : Content;
        return true;
    }
    for (const Entry& entry : Colors) {
        if (!std::strcmp(name, entry.name)) {
            result = entry.color;
            return true;
        }
    }
    return false; // Team/status colors and artwork are owned by their original producers.
}

} // namespace ui
} // namespace cse
