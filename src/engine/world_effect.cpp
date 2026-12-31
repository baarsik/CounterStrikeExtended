#include "world_effect.h"
#include "quakedef.h"
#include "client.h"
#include "glquake.h"
#include "render.h"
#include "render/backend.h"
#include "render/native/frame_stream.h"
#include "render/native/gpu_session.h"
#include <cstddef>

extern qboolean envmap;
extern qboolean gl_texsort;
extern qboolean mirror;

namespace cse {
namespace {

// The game decides about the fog of the next view while it draws a view, but switches it on only after the world. So
// the first view with fog has a world without it, and the first one without fog can still have it in the world. False
// if the world has a fog that is not known, which an effect would take for the color of the walls.
bool MatchFogOfWorld(render::EffectFog& fog) {
    const render::RasterState& raster = render::BackendRecorder()->State().raster;
    if (!raster.enabled[static_cast<std::size_t>(render::Capability::Fog)]) {
        fog = {};
        return true;
    }
    return raster.fogMode == render::FogMode::ExponentialSquared &&
        (fog.kind != render::EffectFogKind::None || !(raster.fogDensity > 0.0f));
}

} // namespace

bool IsViewForWorldEffects() {
    constexpr int kDeepestLevel = 2;
    // The last two draw the world in another order.
    return R_IsMainView() && !r_refdef.onlyClientDraws && !CL_IsDevOverviewMode() && !envmap &&
        cl.waterlevel <= kDeepestLevel && !gl_texsort && !mirror;
}

bool DescribeWorldView(const render::SceneExtent& scene, render::EffectView& view) {
    return DescribeEffectView(scene, view) && MatchFogOfWorld(view.fog);
}

} // namespace cse
