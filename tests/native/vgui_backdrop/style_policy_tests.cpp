#include "vgui_background_controls.h"
#include "vgui_glass_optics.h"
#include "vgui_smoked_glass.h"
#include "vgui_style_service.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace {
// WCAG 2 relative luminance and contrast ratio for 8-bit sRGB channels.
constexpr double ByteMaximum = 255.0;
constexpr double LinearThreshold = 0.04045;
constexpr double LinearSlope = 12.92;
constexpr double GammaOffset = 0.055;
constexpr double GammaScale = 1.055;
constexpr double GammaExponent = 2.4;
constexpr double RedWeight = 0.2126;
constexpr double GreenWeight = 0.7152;
constexpr double BlueWeight = 0.0722;
constexpr double ContrastFlare = 0.05;
constexpr double TextContrastFloor = 4.5;
constexpr double DisabledContrastFloor = 3.0;

double Linear(double channel) {
    const double value = std::round(channel) / ByteMaximum;
    return value <= LinearThreshold ? value / LinearSlope
        : std::pow((value + GammaOffset) / GammaScale, GammaExponent);
}

double Luminance(const double rgb[3]) {
    return RedWeight * Linear(rgb[0]) + GreenWeight * Linear(rgb[1]) + BlueWeight * Linear(rgb[2]);
}

double Contrast(cse::ui::Rgba text, const double surface[3]) {
    const double foreground[3]{static_cast<double>(text.r), static_cast<double>(text.g),
        static_cast<double>(text.b)};
    const double first = Luminance(foreground);
    const double second = Luminance(surface);
    return ((std::max)(first, second) + ContrastFlare) / ((std::min)(first, second) + ContrastFlare);
}
} // namespace

int CSE_ABI_CALL Style() { return cse::ui::SmokedTacticalGlassVGuiStyle; }
bool CSE_ABI_CALL Draw(const cse::ui::BackdropRect*, const cse::ui::BackdropRect*,
    const cse::ui::BackdropStyle*, float) { return true; }
int CSE_ABI_CALL Optics() { return cse::ui::LiquidGlassOptics; }
cse::ui::StyleApi api{sizeof(api), cse::ui::StyleApiVersion, Style, Draw};
void* Factory(const char* name, int*) {
    return std::strcmp(name, cse::ui::StyleInterface) == 0 ? &api : nullptr;
}

int main() {
    using namespace cse::ui;
    static_assert(OriginalVGuiStyle == 0 && SmokedTacticalGlassVGuiStyle == 1, "Saved values stay compatible");
    assert(QueryStyle(Factory) == &api && !QueryStyle(nullptr));
    api.size = 0;
    assert(!QueryStyle(Factory));
    api.size = sizeof(api);
    // Engines that predate GlassOptics still bind and keep the flat Glaze.
    api.size = MinimumStyleApiSize;
    assert(QueryStyle(Factory) == &api && !LiquidGlass(&api));
    api.size = sizeof(api);
    assert(!LiquidGlass(&api) && !LiquidGlass(nullptr));
    api.GlassOptics = Optics;
    assert(LiquidGlass(&api));
    api.size = MinimumStyleApiSize;
    assert(!LiquidGlass(&api));
    api.size = sizeof(api);
    assert(RoundedInset(100, 60, 8, 0.5f) > 4.0f);
    assert(RoundedInset(100, 60, 8, 30) == 0.0f);
    assert(RoundedInset(100, 60, 8, 0.5f) == RoundedInset(100, 60, 8, 59.5f));
    assert(RoundedInset(4, 4, 100, 2) == 0.0f);
    assert(RoundedInset(100, 60, std::numeric_limits<float>::quiet_NaN(), 1) == 0.0f);
    assert(RoundedInset(0, 0, 8, 0) == 0.0f);
    Rgba result{};
    assert(SmokedSchemeColor("Label.TextColor", {255, 180, 0, 255}, result));
    assert(result.r == Text.r && result.g == Text.g && result.b == Text.b);
    assert(!SmokedSchemeColor("TeamTerrorist", {255, 0, 0, 255}, result));
    assert(SmokedSchemeColor("BgColor", {0, 0, 0, 0}, result) && result.a == 0);
    assert(LegacyAlpha(255) == 0 && LegacyAlpha(0) == 255);
    // The brightest surface the capped backdrop can produce under Glaze still meets the text contrast floors.
    const double glaze = Glaze.a / ByteMaximum;
    const double ceiling = SmokedBackdropCeiling * ByteMaximum;
    const double brightest[3]{ceiling + (Glaze.r - ceiling) * glaze, ceiling + (Glaze.g - ceiling) * glaze,
        ceiling + (Glaze.b - ceiling) * glaze};
    assert(Contrast(Text, brightest) >= TextContrastFloor);
    assert(Contrast(SecondaryText, brightest) >= TextContrastFloor);
    assert(Contrast(Accent, brightest) >= TextContrastFloor);
    assert(Contrast(DisabledText, brightest) >= DisabledContrastFloor);
    assert(SmokedBackdropCeiling < 1.0f - SmokedBackdrop.darkness);
    static_assert(LiquidGlaze.a < Glaze.a, "Liquid glass paints a thinner Glaze");
    // The thinner liquid Glaze leaves room for a higher ceiling with the same contrast floors.
    const double liquid = LiquidGlaze.a / ByteMaximum;
    const double liquidCeiling = LiquidGlassCeiling * ByteMaximum;
    static_assert(LiquidGlassCeiling > SmokedBackdropCeiling, "Liquid glass lets more of the scene through");
    const double liquidBrightest[3]{liquidCeiling + (LiquidGlaze.r - liquidCeiling) * liquid,
        liquidCeiling + (LiquidGlaze.g - liquidCeiling) * liquid,
        liquidCeiling + (LiquidGlaze.b - liquidCeiling) * liquid};
    assert(Contrast(Text, liquidBrightest) >= TextContrastFloor);
    assert(Contrast(SecondaryText, liquidBrightest) >= TextContrastFloor);
    assert(Contrast(Accent, liquidBrightest) >= TextContrastFloor);
    assert(Contrast(DisabledText, liquidBrightest) >= DisabledContrastFloor);
    assert(GlassCeilingFor(true) == LiquidGlassCeiling && GlassCeilingFor(false) == SmokedBackdropCeiling);
    const BackdropStyle clear = GlassBackdropFor(SmokedBackdrop, true);
    assert(clear.darkness == LiquidGlassDarkness && clear.darkness < SmokedBackdrop.darkness);
    assert(clear.opacityTop == SmokedBackdrop.opacityTop && clear.opacityBottom == SmokedBackdrop.opacityBottom);
    assert(GlassBackdropFor(SmokedBackdrop, false).darkness == SmokedBackdrop.darkness);
    assert(LiquidGlassCeiling < 1.0f - clear.darkness);
    assert(&GlazeFor(true) == &LiquidGlaze && &GlazeFor(false) == &Glaze);
    constexpr int CompactHeight = 480;
    constexpr int ReferenceHeight = 1080;
    constexpr int UltraHighHeight = 2160;
    assert(PixelScaleForHeight(CompactHeight) == MinimumPixelScale);
    assert(PixelScaleForHeight(ReferenceHeight) == 1.0f);
    assert(PixelScaleForHeight(UltraHighHeight) == MaximumPixelScale);
    static_assert(MinimumBodyTextHeight <= BodyTextHeight && MinimumSmallTextHeight <= SmallTextHeight &&
        MinimumTitleTextHeight <= TitleTextHeight, "Minimum text heights stay below their reference heights");
    static_assert(MenuSeparatorHeight < MenuRowHeight && MenuTextInset < MenuCheckTextInset,
        "Menu separators stay thinner than rows and check marks get their own column");
    // Dropdowns keep the shared menu tokens exactly; only registered menus change size or focus treatment.
    static_assert(DropdownMenuMetrics.rowHeight == MenuRowHeight && DropdownMenuMetrics.padding == MenuPadding &&
        DropdownMenuMetrics.textInset == MenuTextInset && DropdownMenuMetrics.minimumWidth == MenuMinimumWidth &&
        DropdownMenuMetrics.rowRadius == MenuRowRadius && DropdownMenuMetrics.accentBarInset == MenuAccentBarInset &&
        DropdownMenuMetrics.textHeight == 0 && !DropdownMenuMetrics.quietFocus, "Dropdown menus are unchanged");
    static_assert(GameMenuMetrics.quietFocus && GameMenuMetrics.rowHeight > MenuRowHeight &&
        GameMenuMetrics.textHeight > BodyTextHeight && GameMenuMetrics.textHeight <= TitleTextHeight,
        "The game menu is one step above dropdowns and no larger than titles");
    static_assert(GameMenuTextHeight + MenuRowTextPadding <= GameMenuRowHeight &&
        GameMenuAccentBarInset * 2 < GameMenuRowHeight, "Game menu text and accent bar fit inside a row");
    static_assert(MenuPressed.a > 0 && MenuPressed.r < Glaze.r, "Pressed rows sink below the glaze");
    {
        int menu = 0;
        ControlsMenuMetrics()[&menu] = &GameMenuMetrics;
        ForgetControlStyle(&menu);
        assert(ControlsMenuMetrics().find(&menu) == ControlsMenuMetrics().end());
    }
    constexpr int LocalPlayer = 3;
    constexpr int OtherPlayer = 5;
    constexpr int ThirdPlayer = 7;
    constexpr int World = 0;
    constexpr int NonPlayerVictim = 255;
    assert(KillfeedRole(LocalPlayer, LocalPlayer, OtherPlayer, World) == KillfeedInvolvement::Credit);
    assert(KillfeedRole(LocalPlayer, OtherPlayer, ThirdPlayer, LocalPlayer) == KillfeedInvolvement::Credit);
    assert(KillfeedRole(LocalPlayer, OtherPlayer, LocalPlayer, ThirdPlayer) == KillfeedInvolvement::Death);
    assert(KillfeedRole(LocalPlayer, LocalPlayer, LocalPlayer, World) == KillfeedInvolvement::Death);
    assert(KillfeedRole(LocalPlayer, World, LocalPlayer, World) == KillfeedInvolvement::Death);
    assert(KillfeedRole(LocalPlayer, LocalPlayer, NonPlayerVictim, World) == KillfeedInvolvement::Credit);
    assert(KillfeedRole(LocalPlayer, OtherPlayer, ThirdPlayer, World) == KillfeedInvolvement::None);
    assert(KillfeedRole(World, World, World, World) == KillfeedInvolvement::None);
    constexpr int RowLeft = 900;
    constexpr int RowTop = 36;
    constexpr int RowRight = 1180;
    constexpr int RowHeight = 18;
    constexpr int RoomyPitch = 36;
    constexpr int TightPitch = 22;
    const auto roomy = KillfeedPill(RowLeft, RowTop, RowRight, RowHeight, RoomyPitch, KillfeedPaddingX,
        KillfeedPaddingY);
    assert(roomy.x == RowLeft - KillfeedPaddingX && roomy.width == RowRight - RowLeft + KillfeedPaddingX * 2);
    assert(roomy.y == RowTop - KillfeedPaddingY && roomy.height == RowHeight + KillfeedPaddingY * 2);
    const auto tight = KillfeedPill(RowLeft, RowTop, RowRight, RowHeight, TightPitch, KillfeedPaddingX,
        KillfeedPaddingY);
    assert(tight.height + KillfeedPillSeparation <= TightPitch && tight.y >= RowTop - KillfeedPaddingY);
    const auto crowded = KillfeedPill(RowLeft, RowTop, RowRight, RowHeight, RowHeight, KillfeedPaddingX,
        KillfeedPaddingY);
    assert(crowded.y == RowTop && crowded.height == RowHeight);
    const auto inverted = KillfeedPill(RowRight, RowTop, RowLeft, -RowHeight, RoomyPitch, -1, -1);
    assert(inverted.width == 0 && inverted.height >= 0);
    for (int width : {320, 640, 1440, 3840}) {
        const auto rail = SpectatorRail(width, 144, 24);
        for (const auto& rect : {rail.surface, rail.settings, rail.player, rail.health, rail.camera,
                 rail.previous, rail.next}) {
            assert(rect.x >= 0 && rect.y >= 0 && rect.width >= 0 && rect.height >= 0);
            assert(rect.x + rect.width <= width && rect.y + rect.height <= 144);
        }
        assert(rail.settings.x + rail.settings.width <= rail.previous.x);
        assert(rail.player.x + rail.player.width <= rail.health.x);
        assert(rail.next.x + rail.next.width <= rail.camera.x);
        // Without health the player field grows into the health slot and the arrows keep their places.
        const auto bare = SpectatorRail(width, 144, 24, false);
        assert(bare.health.width == 0 && bare.player.width >= rail.player.width);
        assert(bare.previous.x == rail.previous.x && bare.next.x == rail.next.x);
        assert(bare.player.x + bare.player.width <= bare.next.x);
    }
    constexpr int RasterWidth = 100;
    constexpr int RasterHeight = 60;
    std::vector<int> coverage(RasterWidth * RasterHeight);
    int rectangles = 0;
    VisitRoundedFill(RasterWidth, RasterHeight, 8.0f, [&](int left, int top, int right, int bottom) {
        ++rectangles;
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) {
                ++coverage[y * RasterWidth + x];
            }
        }
    });
    for (int y = 0; y < RasterHeight; ++y) {
        const int inset = static_cast<int>(std::ceil(RoundedInset(RasterWidth, RasterHeight, 8, y + 0.5f)));
        for (int x = 0; x < RasterWidth; ++x) {
            assert(coverage[y * RasterWidth + x] == (x >= inset && x < RasterWidth - inset ? 1 : 0));
        }
    }
    assert(rectangles < 20);
    rectangles = 0;
    VisitRoundedOutline(400, 800, 8.0f, [&](int, int, int, int) { ++rectangles; });
    assert(rectangles < 40); // Large windows must not submit two immediate-mode draws per scanline.
}
