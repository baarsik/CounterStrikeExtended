#include "volumetric_fog.h"
#include "quakedef.h"
#include "client.h"
#include "conprint.h"
#include "cse_client_features.h"
#include "cse_feature_drawing.h"
#include "gl_model.h"
#include "glquake.h"
#include "render.h"
#include "sys.h"
#include "volumetric_fog_bake.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"
#include "render/native/volumetric_fog_renderer.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern qboolean envmap;
extern qboolean g_bUserFogOn;

void R_FogParams(float density, int fogSkybox);
void R_RenderFinalFog();
void R_RenderFog(float* color, float start, float end, qboolean on);
void R_SetFogEnabled(qboolean enabled);
void Sys_Sleep(int msec);

namespace cse {
namespace volfog {
namespace {

using cse::fog::Fog;
using cse::fog::Kind;

constexpr int kAxes = 3;

// What the fog is drawn with. The renderer is a plain pointer because a fatal error exits without StopRenderer, and
// its resources must not be released after the device. The queued work copies this, and StopRenderer waits for it.
struct Target {
    render::GpuSession* session = nullptr;
    render::RenderThread* thread = nullptr;
    // Used only by work of the thread, except while that is idle.
    VolumetricFogRenderer* renderer = nullptr;
    bool prepared = false;
};
Target target;

// How the work of the render thread for one map went. Work that is still queued when the map ends keeps its own.
class Outcome {
public:
    void Fail(const std::string& why) {
        const std::lock_guard<std::mutex> lock(mutex);
        reason = why;
        failed = true;
    }

    bool Failed() const {
        return failed;
    }

    std::string Reason() const {
        const std::lock_guard<std::mutex> lock(mutex);
        return reason;
    }

private:
    mutable std::mutex mutex;
    std::string reason;
    std::atomic<bool> failed{false};
};

// Belongs to the game's thread.
struct CurrentMap {
    // The rest of the map has flat fog.
    bool failed = false;
    // The light of the map while it is worked out. A plain pointer because a fatal error exits without ClearMap, and
    // Windows has already ended the threads when the engine library's objects are destroyed.
    FogBake* bake = nullptr;
    // The same when it is ready.
    std::shared_ptr<const FogMap> light;
    std::shared_ptr<Outcome> outcome;
    // The renderer has got the light.
    bool handedOver = false;
    // Free fog has already kept a view waiting.
    bool waited = false;
};
CurrentMap map;

bool viewOpen = false;

// Forgets the map, but not that volumetric fog has failed.
void DropMap() {
    delete map.bake;
    if (map.handedOver && target.thread) {
        // The memory on the graphics card is needed only on maps with fog.
        target.thread->Post([to = target]() {
            std::string error;
            to.renderer->SetMap(*to.session, nullptr, error);
        });
    }
    const bool failed = map.failed;
    map = {};
    map.failed = failed;
}

void Fail(const std::string& reason) {
    DropMap();
    map.failed = true;
    Con_Printf("Volumetric fog unavailable: %s. This map has flat fog.\n", reason.c_str());
}

// Also notices a failure of the render thread.
bool HasFailed() {
    if (!map.failed && map.outcome && map.outcome->Failed()) {
        const std::string reason = map.outcome->Reason();
        Fail(reason);
    }
    return map.failed;
}

// The map -------------------------------------------------------------------------------------------------------------

void CopyNodes(const model_t& world, MapCopy& copy) {
    copy.nodes.reserve(static_cast<std::size_t>(std::max(world.numnodes, 0)));
    for (int index = 0; index < world.numnodes; ++index) {
        const mnode_t& node = world.nodes[index];
        MapNode copied{};
        for (int axis = 0; axis < kAxes; ++axis) {
            copied.normal[axis] = node.plane->normal[axis];
        }
        copied.distance = node.plane->dist;
        for (int side = 0; side < 2; ++side) {
            const mnode_t* const child = node.children[side];
            // Only leaves have contents, and those are negative.
            copied.children[side] = child->contents < 0 ? child->contents : static_cast<int>(child - world.nodes);
        }
        copy.nodes.push_back(copied);
    }
    copy.headNode = world.hulls[0].firstclipnode;
}

// The box stays empty, which FogBake refuses, if the world has no open leaf.
void CopyBounds(const model_t& world, MapCopy& copy) {
    bool found = false;
    // Leaf 0 is the solid one. The leaves of the brushes come after those of the world.
    for (int index = 1; index <= world.numleafs; ++index) {
        const mleaf_t& leaf = world.leafs[index];
        if (leaf.contents == SolidContents || leaf.contents == SkyContents) {
            continue;
        }
        for (int axis = 0; axis < kAxes; ++axis) {
            const float least = leaf.minmaxs[axis];
            const float most = leaf.minmaxs[axis + kAxes];
            copy.mins[axis] = found ? (std::min)(copy.mins[axis], least) : least;
            copy.maxs[axis] = found ? (std::max)(copy.maxs[axis], most) : most;
        }
        found = true;
    }
}

void CopyBrushes(const model_t& world, MapCopy& copy) {
    for (const StaticBrush& brush : ReadStaticBrushes(copy.entities)) {
        if (brush.model >= world.numsubmodels) {
            continue;
        }
        const dmodel_t& model = world.submodels[brush.model];
        if (model.headnode[0] < 0) {
            // It has no planes, so nothing of it is solid.
            continue;
        }
        BrushEntity copied{};
        copied.headNode = model.headnode[0];
        for (int axis = 0; axis < kAxes; ++axis) {
            copied.origin[axis] = brush.origin[axis];
            copied.mins[axis] = model.mins[axis];
            copied.maxs[axis] = model.maxs[axis];
        }
        copy.brushes.push_back(copied);
    }
}

void CopySky(const model_t& world, MapCopy& copy) {
    const auto addVertex = [&copy](const glpoly_t& polygon, int vertex) {
        const float* const place = polygon.verts[vertex];
        copy.skyTriangles.insert(copy.skyTriangles.end(), place, place + kAxes);
    };
    for (int index = 0; index < world.nummodelsurfaces; ++index) {
        const msurface_t& surface = world.surfaces[world.firstmodelsurface + index];
        if (!(surface.flags & SURF_DRAWSKY)) {
            continue;
        }
        for (const glpoly_t* polygon = surface.polys; polygon; polygon = polygon->next) {
            for (int vertex = 2; vertex < polygon->numverts; ++vertex) {
                addVertex(*polygon, 0);
                addVertex(*polygon, vertex - 1);
                addVertex(*polygon, vertex);
            }
        }
    }
}

// Everything by value: the threads that trace must not see the engine's memory.
MapCopy CopyMap(const model_t& world) {
    MapCopy copy;
    copy.entities = world.entities ? world.entities : "";
    CopyNodes(world, copy);
    CopyBounds(world, copy);
    CopyBrushes(world, copy);
    CopySky(world, copy);
    return copy;
}

// The edge of the cubes for sunlight. Only free fog has edges of light that smaller ones would show.
float SunCell(const Fog& fog) {
    constexpr float kFineCell = 16.0f;
    constexpr float kCoarseCell = 32.0f;
    return fog.kind == Kind::Free && CL_HighEffectQuality() ? kFineCell : kCoarseCell;
}

void WaitForLight() {
    constexpr double kLongestWait = 10.0; // Seconds.
    constexpr int kPauseMilliseconds = 1;
    const double end = Sys_FloatTime() + kLongestWait;
    while (!map.bake->Result() && !map.bake->Failed() && Sys_FloatTime() < end) {
        Sys_Sleep(kPauseMilliseconds);
    }
}

// False while the light of the map is not known. Until then flat fog takes the place of matched fog, which hides the
// same. Nothing is equal to free fog, so the first view that needs it waits, but not forever: a map can be built so
// that the work takes very long.
bool HasLight(Kind kind) {
    if (map.light) {
        return true;
    }
    if (!map.bake) {
        return false;
    }
    if (kind == Kind::Free && !map.waited) {
        map.waited = true;
        WaitForLight();
    }
    map.light = map.bake->Result();
    if (!map.light) {
        if (map.bake->Failed()) {
            Fail("the light of the map could not be worked out");
        }
        return false;
    }
    delete map.bake;
    map.bake = nullptr;
    return true;
}

// The view ------------------------------------------------------------------------------------------------------------

// The client library sets the fog at the end of a view for the next one, and the engine turns it on after the world.
// Both are too late in the first view of a map, which would have no fog or that of the last map, and in the first one
// after the eyes have left the water. The values and the rule are those of RenderServerFog in tri.cpp.
void SetFogSwitch(const Fog& fog) {
    constexpr float kFogStart = 100.0f;
    constexpr float kFogEnd = 2000.0f;
    constexpr int kDeepestLevelWithFog = 1;
    // Deeper, the eyes are under water, which has fog of its own.
    constexpr int kDeepestLevelWithLockedFog = 2;
    const cse::fog::FlatFog flat = cse::fog::ToFlatFog(fog);
    std::array<float, 3> color{};
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        color[channel] = static_cast<float>(flat.color[channel]);
    }
    const int deepestLevel = fog.locked ? kDeepestLevelWithLockedFog : kDeepestLevelWithFog;
    R_FogParams(flat.density, FALSE);
    R_RenderFog(color.data(), kFogStart, kFogEnd, cl.waterlevel <= deepestLevel && flat.density > 0.0f);
    if (g_bUserFogOn) {
        R_RenderFinalFog();
    } else {
        R_SetFogEnabled(FALSE);
    }
}

// The client's overview draws no world, the developer's overview is not a perspective view, and the pictures for an
// environment map are for a file.
bool ViewShowsVolumetricFog() {
    return g_bUserFogOn && !r_refdef.onlyClientDraws && !CL_IsDevOverviewMode() && !envmap;
}

// The engine has not set up the view yet, so its own vectors still belong to the one before. False for a view without
// pixels, which the renderer would refuse for the rest of the map.
bool DescribeView(const Fog& fog, FogViewFrame& frame) {
    const render::SceneExtent scene = target.session->Extent();
    const ViewRectangle rectangle = R_ViewRectangle();
    const ViewSpread spread = R_ViewSpread();
    if (scene.width == 0 || scene.height == 0 || rectangle.width <= 0 || rectangle.height <= 0 ||
        !std::isfinite(spread.halfWidth) || !std::isfinite(spread.halfHeight) || !(spread.halfWidth > 0.0) ||
        !(spread.halfHeight > 0.0)) {
        return false;
    }
    frame.fog = fog;
    vec3_t forward;
    vec3_t right;
    vec3_t up;
    AngleVectors(r_refdef.viewangles, forward, right, up);
    for (int axis = 0; axis < kAxes; ++axis) {
        frame.eye[axis] = r_refdef.vieworg[axis];
        frame.forward[axis] = forward[axis];
        frame.right[axis] = right[axis];
        frame.up[axis] = up[axis];
    }
    frame.tanHalfWidth = static_cast<float>(spread.halfWidth);
    frame.tanHalfHeight = static_cast<float>(spread.halfHeight);
    frame.viewport.x = rectangle.x;
    frame.viewport.y = rectangle.y;
    frame.viewport.width = rectangle.width;
    frame.viewport.height = rectangle.height;
    frame.quality = CL_HighEffectQuality() ? FogQualityHigh : FogQualityLow;
    return true;
}

// Runs on the render thread, in order with the scene. After a failure the marked draws have flat fog, so the game goes
// on.
void Fill(const Target& to, Outcome& outcome, const std::shared_ptr<const FogMap>& light, const FogViewFrame& frame) {
    if (outcome.Failed()) {
        return;
    }
    std::string error;
    if (!to.renderer->SetMap(*to.session, light, error) || !to.renderer->Fill(*to.session, frame, error)) {
        std::string ignored;
        to.renderer->SetMap(*to.session, nullptr, ignored);
        outcome.Fail(error);
    }
}

} // namespace
} // namespace volfog
} // namespace cse

using namespace cse::volfog;

void VolumetricFog_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    VolumetricFog_StopRenderer();
    target.session = &session;
    target.thread = &thread;
    target.renderer = new VolumetricFogRenderer;
}

void VolumetricFog_StopRenderer() {
    if (!target.thread) {
        return;
    }
    target.thread->Drain();
    target.renderer->Release(*target.session);
    delete target.renderer;
    target = {};
    map.handedOver = false;
    viewOpen = false;
}

bool VolumetricFog_CanDraw() {
    if (!VolumetricFog_MayDraw()) {
        return false;
    }
    if (target.prepared) {
        return true;
    }
    std::string error;
    // The work does not run if the render thread has failed.
    target.thread->Run([&error]() {
        target.prepared = target.renderer->Prepare(*target.session, error);
    });
    if (!target.prepared) {
        Fail(error.empty() ? "the renderer has stopped" : error);
    }
    return target.prepared;
}

bool VolumetricFog_MayDraw() {
    return target.session && !HasFailed();
}

void VolumetricFog_NewMap() {
    DropMap();
    const Fog* const fog = CL_CseFog();
    if (!fog || fog->density == 0 || !VolumetricFog_Allowed()) {
        return;
    }
    map.outcome = std::make_shared<Outcome>();
    constexpr unsigned kAutomaticThreads = 0;
    map.bake = new FogBake(CopyMap(*cl.worldmodel), *fog, SunCell(*fog), kAutomaticThreads);
}

void VolumetricFog_ClearMap() {
    DropMap();
    map.failed = false;
}

void VolumetricFog_BeginView() {
    // An error can end the game in the middle of a view.
    VolumetricFog_EndView();
    const Fog* const fog = CL_CseFog();
    if (!fog || !VolumetricFog_Allowed()) {
        return;
    }
    SetFogSwitch(*fog);
    if (!ViewShowsVolumetricFog() || !HasLight(fog->kind)) {
        return;
    }
    FogViewFrame frame;
    if (!DescribeView(*fog, frame)) {
        return;
    }
    // What has been recorded so far, such as another view of this picture, still needs the grid as it is.
    cse::render::FlushBackend();
    map.handedOver = true;
    target.thread->Post([to = target, outcome = map.outcome, light = map.light, frame]() {
        Fill(to, *outcome, light, frame);
    });
    cse::render::SetBackendFogGrid(cse::render::FogGrid::Surface);
    viewOpen = true;
}

void VolumetricFog_EndView() {
    if (viewOpen) {
        cse::render::SetBackendFogGrid(cse::render::FogGrid::None);
        viewOpen = false;
    }
}

bool VolumetricFog_InView() {
    return viewOpen;
}

bool VolumetricFog_IsDrawn() {
    return VolumetricFog_MayDraw() && map.light != nullptr;
}
