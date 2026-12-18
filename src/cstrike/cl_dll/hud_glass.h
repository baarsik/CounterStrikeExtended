#pragma once

#include "../../public/vgui_smoked_glass.h"

// Whether HUD panels should use Smoked Tactical Glass: the style is selected and its service is available.
bool HudGlassAvailable();

// Draws a Smoked Tactical Glass panel behind HUD content: the blurred scene, the glaze and a rounded edge. The
// rectangle is in units of the current HUD canvas and the radius in VGUI surface pixels. Returns false, drawing
// nothing, when the Original style is selected or the backdrop cannot be drawn yet.
bool DrawHudGlass(const cse::ui::BackdropRect& rect, int surfaceRadius, cse::ui::Rgba edge);

// Draws only the blurred scene of a Smoked Tactical Glass panel, for callers that paint their own glaze and edge.
// The rectangle and radius are in screen pixels (GetScreenInfo), and opacity fades the whole surface. Returns false,
// drawing nothing, when the Original style is selected or the backdrop cannot be drawn yet.
bool DrawHudGlassBackdrop(const cse::ui::BackdropRect& rect, float radius, float opacity);

// The glaze over a HUD glass backdrop: thinner when the style service composites liquid glass.
cse::ui::Rgba HudGlassGlaze();
