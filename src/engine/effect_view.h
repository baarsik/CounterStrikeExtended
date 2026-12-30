#pragma once

// Describes the view that is being drawn to the effects that are laid over the scene.

#include "effect_support.h"
#include "render/native/gpu_effect_view.h"

namespace cse {
namespace render {
class GpuSession;
struct SceneExtent;
}

// Reads the view and its fog from the engine and the recorded drawing state. False if the view does not fit the scene,
// which can happen for a frame while the window changes its size, or if its depths are not usable. The renderers of the
// effects refuse such views too, but there it is a failed draw.
//
// The fog is that of the world, a server's or the game's own. The client decides about the fog of the next view while
// it draws its triangles, so ask before that.
bool DescribeEffectView(const render::SceneExtent& scene, render::EffectView& view);

// On the render thread. Whether an effect can read the depth of the scene, or Undecided if it can.
EffectSupport DepthSupport(const render::GpuSession& session);

} // namespace cse
