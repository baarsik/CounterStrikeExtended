#pragma once

#include "../public/vgui_backdrop.h"

namespace cse {
namespace ui {
// Paints the soft shadow of a floating window. bounds are absolute screen pixels; the shadow reaches past them.
void DrawWindowShadow(const BackdropRect& bounds, float radius);
} // namespace ui
} // namespace cse
