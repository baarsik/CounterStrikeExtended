#pragma once

#include "../../public/cse_server_hud.h"
#include "vgui/VGUI.h"

#include <string>

namespace cse::hudtext {

// Text for HUD elements laid out in screen pixels, with fonts made at their size in screen pixels. Sizes are in
// screen pixels whatever the HUD canvas is when they are asked for.

int CharWidth(vgui2::HFont font, wchar_t character);
int TextWidth(vgui2::HFont font, const std::wstring& text);
int TextTall(vgui2::HFont font);

// Draws text with its top left at screen pixel (x, y). On a scaled HUD canvas the glyphs go through the canvas,
// where the engine draws each one from the font at its own size; glyph quads drawn at screen pixels in the middle
// of a scaled HUD redraw land at scaled positions. A glyph may then sit up to one canvas unit from (x, y).
// The color's alpha fades the text; additive text fades by darkening its color.
void DrawText(vgui2::HFont font, int x, int y, const std::wstring& text, cse::hud::Color color, bool additive);

} // namespace cse::hudtext
