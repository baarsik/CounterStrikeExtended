#pragma once

#include "hud_scale_api.h"

namespace cse {
namespace hudscale {

// Brackets the client's HUD redraw. The client may pick a canvas scale only between these calls; End puts the
// 2D projection back to one unit per pixel for the console and loading plaque drawn after the HUD.
void BeginHudRedraw();
void EndHudRedraw();

// Screen pixels per HUD canvas unit: above 1 only inside a HUD redraw whose client asked for a larger canvas.
int CanvasScale();

} // namespace hudscale
} // namespace cse
