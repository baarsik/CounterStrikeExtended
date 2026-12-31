#include "ambient_occlusion.h"
#include "quakedef.h"
#include "conprint.h"
#include "cse_feature_drawing.h"
#include "effect_outcome.h"
#include "render/backend.h"
#include "render/native/ambient_occlusion_renderer.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"
#include "world_effect.h"
#include <memory>
#include <string>

namespace cse {
namespace occlusion {
namespace {

// The scene's color format, as GpuSession creates it.
constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

// What the shade is drawn with. The renderer is a plain pointer because a fatal error exits without StopRenderer, and
// its resources must not be released after the device. The queued work copies this, and StopRenderer waits for it.
struct Target {
    render::GpuSession* session = nullptr;
    render::RenderThread* thread = nullptr;
    // Used only by work of the thread, except while that is idle.
    AmbientOcclusionRenderer* renderer = nullptr;
};
Target target;
// Yes while the renderer has everything. No and OnlyWithoutAntialiasing stay until the renderer stops.
EffectSupport support = EffectSupport::Undecided;

// Belongs to the game's thread.
struct CurrentMap {
    // The rest of the map has no shade.
    bool failed = false;
    std::shared_ptr<EffectOutcome> outcome = std::make_shared<EffectOutcome>();
};
CurrentMap map;

struct CurrentView {
    bool shaded = false;
    OcclusionFrame frame;
};
CurrentView view;

void ReleaseRenderer() {
    if (support == EffectSupport::Yes) {
        support = EffectSupport::Undecided;
        target.thread->Post([to = target]() {
            to.renderer->Release();
        });
    }
}

void Fail(const std::string& reason) {
    ReleaseRenderer();
    map.failed = true;
    Con_Printf("Ambient occlusion unavailable: %s.\n", reason.c_str());
}

// Also notices a failure of the render thread.
bool HasFailed() {
    if (!map.failed && map.outcome->Failed()) {
        Fail(map.outcome->Reason());
    }
    return map.failed;
}

bool HasScene() {
    const render::SceneExtent scene = target.session->Extent();
    return scene.width > 0 && scene.height > 0;
}

OcclusionQuality Quality() {
    return CL_HighEffectQuality() ? OcclusionQuality::High : OcclusionQuality::Low;
}

// On the render thread. The error stays empty if the renderer never could.
EffectSupport Decide(OcclusionQuality quality, std::string& error) {
    const EffectSupport depth = DepthSupport(*target.session);
    if (depth != EffectSupport::Undecided) {
        return depth;
    }
    const render::GpuEffectAccess scene = target.session->EffectAccess();
    return target.renderer->Prepare(scene.device, kSceneFormat, scene.samples, scene.width, scene.height, quality,
        error) ? EffectSupport::Yes : EffectSupport::No;
}

// Runs on the render thread, in order with the scene. A failure leaves the scene as it is, so the game goes on.
void Draw(const Target& to, EffectOutcome& outcome, const OcclusionFrame& frame) {
    if (outcome.Failed()) {
        return;
    }
    std::string error;
    if (!to.renderer->Draw(*to.session, to.session->EffectAccess(), frame, error)) {
        outcome.Fail(error);
    }
}

bool DescribeFrame(OcclusionFrame& frame) {
    if (!DescribeWorldView(target.session->Extent(), frame)) {
        return false;
    }
    frame.quality = Quality();
    return true;
}

} // namespace
} // namespace occlusion
} // namespace cse

using namespace cse::occlusion;

void AmbientOcclusion_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    AmbientOcclusion_StopRenderer();
    target.session = &session;
    target.thread = &thread;
    target.renderer = new AmbientOcclusionRenderer;
    if (HasScene()) {
        thread.Run([]() {
            support = cse::DepthSupport(*target.session);
        });
    }
}

void AmbientOcclusion_StopRenderer() {
    if (!target.thread) {
        return;
    }
    target.thread->Drain();
    target.renderer->Release();
    delete target.renderer;
    target = {};
    support = cse::EffectSupport::Undecided;
    map = {};
    view = {};
}

cse::EffectSupport AmbientOcclusion_Support() {
    if (!target.session || HasFailed()) {
        return cse::EffectSupport::No;
    }
    if (support != cse::EffectSupport::Undecided || !HasScene()) {
        return support;
    }
    // Stays if the render thread has failed and runs nothing.
    support = cse::EffectSupport::No;
    const OcclusionQuality quality = Quality();
    std::string error;
    target.thread->Run([quality, &error]() {
        support = Decide(quality, error);
    });
    if (!error.empty()) {
        // The next map tries again.
        support = cse::EffectSupport::Undecided;
        Fail(error);
        return cse::EffectSupport::No;
    }
    return support;
}

bool AmbientOcclusion_MayDraw() {
    return target.session && !HasFailed() &&
        (support == cse::EffectSupport::Yes || support == cse::EffectSupport::Undecided);
}

void AmbientOcclusion_ClearMap() {
    if (target.session) {
        ReleaseRenderer();
    }
    map = {};
    view.shaded = false;
}

void AmbientOcclusion_BeginView() {
    view.shaded = cse::IsViewForWorldEffects() && AmbientOcclusion_Allowed() &&
        AmbientOcclusion_Support() == cse::EffectSupport::Yes;
    if (view.shaded) {
        view.frame = {};
        view.shaded = DescribeFrame(view.frame);
    }
}

bool AmbientOcclusion_InView() {
    return view.shaded;
}

void AmbientOcclusion_DrawView() {
    if (!view.shaded) {
        return;
    }
    // The shader reads the color of the scene without its samples. Resolving that at the end of these draws saves a
    // pass.
    constexpr bool kResolve = true;
    cse::render::FlushBackend(kResolve);
    target.thread->Post([to = target, outcome = map.outcome, frame = view.frame]() {
        Draw(to, *outcome, frame);
    });
}
