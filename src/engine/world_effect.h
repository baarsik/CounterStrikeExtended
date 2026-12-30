#pragma once

// What the effects have in common that are laid over the solid world before anything else is drawn over it.

#include "effect_view.h"

namespace cse {

// Whether the view that is set up now is one for such effects. Each one interrupts the drawing of the scene, so only
// the largest view gets them. The client's overview draws no world, the developer's overview is not a perspective
// view, and the pictures for an environment map are for a file. Deeper water than that over the eyes has a fog of its
// own.
bool IsViewForWorldEffects();

// As DescribeEffectView, with the fog that the solid world is drawn in. Also false if that is not known. Call it
// before the world is drawn.
bool DescribeWorldView(const render::SceneExtent& scene, render::EffectView& view);

} // namespace cse
