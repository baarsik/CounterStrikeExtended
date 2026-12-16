#include "hud_text.h"

#include "hud.h"
#include "cl_util.h"
#include "vgui/ISurface.h"
#include "../../vgui2/controls/controls.h"

namespace cse::hudtext {

namespace {

constexpr float kColorScale = 255.0f;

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
    if (!font || text.empty()) {
        return;
    }
    // Back to the redraw's own canvas; at scale 1, or when the engine refuses, this draws at screen pixels.
    const CHudDrawScale canvas(gHUD.m_iHudScale);
    const int scale = gHUD.m_iCanvasScale;
    gEngfuncs.pfnDrawSetTextColor(color.r / kColorScale, color.g / kColorScale, color.b / kColorScale);
    // Each call returns the glyph's advance in canvas units, so the engine keeps the font's own spacing.
    int penX = x / scale;
    const int penY = y / scale;
    for (const wchar_t character : text) {
        if (additive) {
            penX += gEngfuncs.pfnVGUI2DrawCharacterAdd(penX, penY, character, color.r, color.g, color.b, font);
        } else {
            penX += gEngfuncs.pfnVGUI2DrawCharacter(penX, penY, character, font);
        }
    }
}

} // namespace cse::hudtext
