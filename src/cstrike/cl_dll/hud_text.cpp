#include "hud_text.h"

#include "hud.h"
#include "cl_util.h"
#include "vgui/ISurface.h"
#include "../../vgui2/controls/controls.h"

#include <cstdint>

namespace cse::hudtext {

namespace {

constexpr float kColorScale = 255.0f;
constexpr int kOpaqueAlpha = 255;
// Not drawable: the engine call only resets the surface viewport, as its own character draws do first.
constexpr int kNoCharacter = 0;
constexpr wchar_t kFirstPrintable = L' ';
constexpr wchar_t kFirstControl = 0x7f;
constexpr wchar_t kLastControl = 0x9f;

bool Drawable(wchar_t character) {
    return character >= kFirstPrintable && (character < kFirstControl || character > kLastControl);
}

std::uint8_t Faded(std::uint8_t component, std::uint8_t alpha) {
    return static_cast<std::uint8_t>(component * alpha / kOpaqueAlpha);
}

} // namespace

int CharWidth(vgui2::HFont font, wchar_t character) {
    // While the HUD canvas is scaled the engine reports text metrics in canvas units.
    const CHudScreenPixels screen;
    int a = 0;
    int b = 0;
    int c = 0;
    vgui2::surface()->GetCharABCwide(font, character, a, b, c);
    return a + b + c;
}

int TextWidth(vgui2::HFont font, const std::wstring& text) {
    if (!font) {
        return 0;
    }
    const CHudScreenPixels screen;
    int width = 0;
    for (const wchar_t character : text) {
        width += CharWidth(font, character);
    }
    return width;
}

int TextTall(vgui2::HFont font) {
    const CHudScreenPixels screen;
    return font ? vgui2::surface()->GetFontTall(font) : 0;
}

void DrawText(vgui2::HFont font, int x, int y, const std::wstring& text, cse::hud::Color color, bool additive) {
    if (!font || text.empty() || color.a == 0) {
        return;
    }
    // Back to the redraw's own canvas; at scale 1, or when the engine refuses, this draws at screen pixels.
    const CHudDrawScale canvas(gHUD.m_iHudScale);
    const int scale = gHUD.m_iCanvasScale;
    // Each call returns the glyph's advance in canvas units, so the engine keeps the font's own spacing.
    int penX = x / scale;
    const int penY = y / scale;
    if (additive) {
        // Additive glyphs add their color to the scene, so a translucent color is a darker one.
        const std::uint8_t r = Faded(color.r, color.a);
        const std::uint8_t g = Faded(color.g, color.a);
        const std::uint8_t b = Faded(color.b, color.a);
        for (const wchar_t character : text) {
            penX += gEngfuncs.pfnVGUI2DrawCharacterAdd(penX, penY, character, r, g, b, font);
        }
        return;
    }
    if (color.a == kOpaqueAlpha) {
        gEngfuncs.pfnDrawSetTextColor(color.r / kColorScale, color.g / kColorScale, color.b / kColorScale);
        for (const wchar_t character : text) {
            penX += gEngfuncs.pfnVGUI2DrawCharacter(penX, penY, character, font);
        }
        return;
    }
    // The engine's text color is always opaque, so translucent glyphs go to the surface it draws with.
    gEngfuncs.pfnVGUI2DrawCharacter(penX, penY, kNoCharacter, font);
    vgui2::ISurface* surface = vgui2::surface();
    surface->DrawSetTextFont(font);
    surface->DrawSetTextColor(color.r, color.g, color.b, color.a);
    for (const wchar_t character : text) {
        if (Drawable(character)) {
            surface->DrawSetTextPos(penX, penY);
            surface->DrawUnicodeChar(character);
            surface->DrawFlushText();
        }
        int a = 0;
        int b = 0;
        int c = 0;
        surface->GetCharABCwide(font, character, a, b, c);
        penX += a + b + c;
    }
}

} // namespace cse::hudtext
