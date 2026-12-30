#include "effect_view.h"
#include "quakedef.h"
#include "client.h"
#include "cse_client_features.h"
#include "glquake.h"
#include "render.h"
#include "volumetric_fog.h"
#include "render/backend.h"
#include "render/native/frame_stream.h"
#include "render/native/gpu_device.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

extern vec3_t r_origin;
extern vec3_t vup;
extern vec3_t vpn;
extern vec3_t vright;
extern qboolean g_bUserFogOn;

namespace cse {
namespace {

render::EffectFog DescribeFog(const render::RasterState& raster) {
    // Deeper, the eyes are under water, whose own fog leaves the effects alone.
    constexpr int kDeepestLevelWithFog = 2;
    render::EffectFog fog;
    if (!g_bUserFogOn || cl.waterlevel > kDeepestLevelWithFog || !(raster.fogDensity > 0.0f)) {
        return fog;
    }
    constexpr float kWhite = 255.0f;
    for (std::size_t channel = 0; channel < std::size(fog.color); ++channel) {
        fog.color[channel] = raster.fogColor[channel] * kWhite;
    }
    fog.density = raster.fogDensity;
    fog.kind = render::EffectFogKind::Flat;
    const fog::Fog* server = CL_CseFog();
    if (server && VolumetricFog_InView()) {
        fog.kind = server->kind == fog::Kind::Free ? render::EffectFogKind::Free : render::EffectFogKind::Matched;
    }
    return fog;
}

} // namespace

bool DescribeEffectView(const render::SceneExtent& scene, render::EffectView& view) {
    const render::FrameRecorder* recorder = render::BackendRecorder();
    if (!recorder) {
        return false;
    }
    const render::RasterState& raster = recorder->State().raster;
    const int x = raster.viewport[0];
    const int bottom = raster.viewport[1];
    const int width = raster.viewport[2];
    const int height = raster.viewport[3];
    if (x < 0 || bottom < 0 || width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(x) + static_cast<unsigned>(width) > scene.width ||
        static_cast<std::uint64_t>(bottom) + static_cast<unsigned>(height) > scene.height) {
        return false;
    }
    view.viewport.x = x;
    view.viewport.y = static_cast<int>(scene.height) - bottom - height;
    view.viewport.width = width;
    view.viewport.height = height;

    // The projection scales a place by the inverse tangents of the half angles.
    constexpr std::size_t kScaleX = 0;
    constexpr std::size_t kScaleY = 5;
    const std::array<float, 16>& projection = recorder->State().Matrix(render::MatrixMode::Projection).values;
    if (!(projection[kScaleX] > 0.0f) || !(projection[kScaleY] > 0.0f)) {
        return false;
    }
    view.tanHalfWidth = 1.0f / projection[kScaleX];
    view.tanHalfHeight = 1.0f / projection[kScaleY];
    view.farPlane = static_cast<float>(R_ServerFarPlane());
    view.depthRange[0] = static_cast<float>(raster.depthRange[0]);
    view.depthRange[1] = static_cast<float>(raster.depthRange[1]);
    // The server chooses the far plane, and glFrustum takes one before the near plane.
    if (!(view.farPlane > view.nearPlane) || view.depthRange[0] == view.depthRange[1]) {
        return false;
    }
    for (std::size_t axis = 0; axis < std::size(view.eye); ++axis) {
        view.eye[axis] = r_origin[axis];
        view.forward[axis] = vpn[axis];
        view.right[axis] = vright[axis];
        view.up[axis] = vup[axis];
    }
    view.fog = DescribeFog(raster);
    return true;
}

EffectSupport DepthSupport(const render::GpuSession& session) {
    const render::GpuEffectAccess scene = session.EffectAccess();
    if (scene.depth) {
        return EffectSupport::Undecided;
    }
    const bool antialiased = scene.samples != SDL_GPU_SAMPLECOUNT_1;
    return antialiased && render::SupportsDepthReads(scene.device, session.Traits(), SDL_GPU_SAMPLECOUNT_1) ?
        EffectSupport::OnlyWithoutAntialiasing : EffectSupport::No;
}

} // namespace cse
