#include "bloom.h"
#include "quakedef.h"
#include "bloom_view.h"
#include "bloom_world.h"
#include "client.h"
#include "conprint.h"
#include "effect_outcome.h"
#include "gl_model.h"
#include "night_vision.h"
#include "render/backend.h"
#include "render/native/bloom_renderer.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"
#include "render/native/volumetric_fog_renderer.h"
#include "sys.h"
#include "volumetric_fog.h"
#include "world_effect.h"
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

namespace cse {
namespace bloom {
namespace {

// The scene's color format, as GpuSession creates it.
constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

// What the glow is drawn with. The renderer is a plain pointer because a fatal error exits without StopRenderer, and
// its resources must not be released after the device. The queued work copies this, and StopRenderer waits for it.
struct Target {
    render::GpuSession* session = nullptr;
    render::RenderThread* thread = nullptr;
    // Used only by work of the thread, except while that is idle.
    BloomRenderer* renderer = nullptr;
};
Target target;
// Yes while the renderer has everything. No and OnlyWithoutAntialiasing stay until the renderer stops.
EffectSupport support = EffectSupport::Undecided;
// Whether the textures that are loaded now belong to the map.
bool remembersTextures = false;

// The last view whose lamps the renderer got.
struct LastView {
    bool exists = false;
    int frame = 0; // Of the game.
    render::EffectView view;
};

// Belongs to the game's thread.
struct CurrentMap {
    // The rest of the map has no glow.
    bool failed = false;
    std::shared_ptr<EffectOutcome> outcome = std::make_shared<EffectOutcome>();
    // Found by the first view that needs them if the feature was not in use when the map started.
    bool hasLamps = false;
    WorldLamps lamps;
    LastView last;
};
CurrentMap map;

struct CurrentView {
    bool glows = false;
    BloomFrame frame;
};
CurrentView view;

// What draws do to the alpha of the scene now.
render::SceneAlpha sceneAlpha = render::SceneAlpha::Usual;

void SetSceneAlpha(render::SceneAlpha mode) {
    if (sceneAlpha != mode) {
        sceneAlpha = mode;
        render::SetBackendSceneAlpha(mode);
    }
}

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
    Con_Printf("Bloom unavailable: %s.\n", reason.c_str());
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

// On the render thread. The error stays empty if the renderer never could.
EffectSupport Decide(std::string& error) {
    const EffectSupport depth = DepthSupport(*target.session);
    if (depth != EffectSupport::Undecided) {
        return depth;
    }
    const render::GpuEffectAccess scene = target.session->EffectAccess();
    return target.renderer->Prepare(scene.device, kSceneFormat, scene.samples, error) ? EffectSupport::Yes :
        EffectSupport::No;
}

const WorldLamps& LampsOfMap() {
    if (!map.hasLamps) {
        map.lamps = FindWorldLamps(*cl.worldmodel);
        map.hasLamps = true;
    }
    return map.lamps;
}

// Whether the view shows the same as the last one with lamps, a picture later. It does not after a picture without a
// glow, for whatever reason, nor when the eye jumps to another place or player. Other views of a frame do not count.
bool FollowsLastView(const render::EffectView& now) {
    // Units. With 32 pictures or more in a second, a fall at the usual limit of speed moves the eye less.
    constexpr float kFarthestStep = 64.0f;
    const render::EffectView& before = map.last.view;
    // The game can draw a frame twice, before it waits.
    if (!map.last.exists || host_framecount - map.last.frame > 1 || now.viewport.x != before.viewport.x ||
        now.viewport.y != before.viewport.y || now.viewport.width != before.viewport.width ||
        now.viewport.height != before.viewport.height) {
        return false;
    }
    return std::hypot(now.eye[0] - before.eye[0], now.eye[1] - before.eye[1], now.eye[2] - before.eye[2]) <=
        kFarthestStep;
}

// Runs a step on the render thread, in order with the scene. A failure leaves the scene as it is, so the game goes on.
template <typename Step>
void Post(Step step) {
    // Both steps read the color of the scene without its samples. Resolving that at the end of the draws before them
    // saves a pass.
    constexpr bool kResolve = true;
    render::FlushBackend(kResolve);
    target.thread->Post([to = target, outcome = map.outcome, step = std::move(step)]() {
        std::string error;
        if (!outcome->Failed() && !step(to, error)) {
            outcome->Fail(error);
        }
    });
}

} // namespace
} // namespace bloom
} // namespace cse

using namespace cse::bloom;

void Bloom_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    Bloom_StopRenderer();
    target.session = &session;
    target.thread = &thread;
    target.renderer = new BloomRenderer;
    if (HasScene()) {
        thread.Run([]() {
            support = cse::DepthSupport(*target.session);
        });
    }
}

void Bloom_StopRenderer() {
    if (!target.thread) {
        return;
    }
    target.thread->Drain();
    target.renderer->Release();
    delete target.renderer;
    target = {};
    sceneAlpha = cse::render::SceneAlpha::Usual;
    support = cse::EffectSupport::Undecided;
    map = {};
    view = {};
}

cse::EffectSupport Bloom_Support() {
    if (!target.session || HasFailed()) {
        return cse::EffectSupport::No;
    }
    if (support != cse::EffectSupport::Undecided || !HasScene()) {
        return support;
    }
    // Stays if the render thread has failed and runs nothing.
    support = cse::EffectSupport::No;
    std::string error;
    target.thread->Run([&error]() {
        support = Decide(error);
    });
    if (!error.empty()) {
        // The next map tries again.
        support = cse::EffectSupport::Undecided;
        Fail(error);
        return cse::EffectSupport::No;
    }
    return support;
}

bool Bloom_MayDraw() {
    return target.session && !HasFailed() &&
        (support == cse::EffectSupport::Yes || support == cse::EffectSupport::Undecided);
}

void Bloom_BeginTextures(bool isMap) {
    // A failure on one map says nothing about the next one, whose textures these can be.
    remembersTextures = isMap && target.session && support != cse::EffectSupport::No &&
        support != cse::EffectSupport::OnlyWithoutAntialiasing;
    if (isMap) {
        ForgetTextures();
    }
}

void Bloom_AddTexture(const texture_s& texture, const std::uint8_t* texels, const std::uint8_t* palette) {
    if (remembersTextures) {
        RememberTexture(texture, texels, palette);
    }
}

void Bloom_NewMap() {
    map.hasLamps = false;
    map.last = {};
    if (Bloom_Allowed()) {
        LampsOfMap();
    }
}

void Bloom_ClearMap() {
    if (target.session) {
        ReleaseRenderer();
    }
    map = {};
    view.glows = false;
}

void Bloom_BeginView() {
    // Night vision shows lamps in its own way.
    view.glows = cse::IsViewForWorldEffects() && Bloom_Allowed() && !cse::nightvision::IsOn() &&
        !LampsOfMap().Empty() && Bloom_Support() == cse::EffectSupport::Yes;
    if (view.glows) {
        view.frame = {};
        view.glows = cse::DescribeWorldView(target.session->Extent(), view.frame.view);
    }
    // An error can have ended the last view before its glow.
    SetSceneAlpha(cse::render::SceneAlpha::Usual);
}

bool Bloom_InView() {
    return view.glows;
}

void Bloom_FindLamps() {
    if (!view.glows) {
        return;
    }
    BloomLamps lamps;
    AddVisibleLamps(map.lamps, lamps);
    if (lamps.lamps.empty()) {
        view.glows = false;
        return;
    }
    view.frame.isNextPicture = FollowsLastView(view.frame.view);
    map.last = {true, host_framecount, view.frame.view};
    const std::vector<cse::render::EffectViewport> parts =
        PartsWithLamps(lamps, view.frame.view, GridOf(view.frame.view.viewport));
    Post([frame = view.frame, lamps = std::move(lamps)](const Target& to, std::string& error) {
        return to.renderer->FindLamps(*to.session, to.session->EffectAccess(), frame, lamps, error);
    });
    // Smoke comes later. It writes there what it lets through, for the second step, which reads only these parts.
    const int height = static_cast<int>(target.session->Extent().height);
    for (const cse::render::EffectViewport& part : parts) {
        cse::render::ClearBackendSceneAlpha({{part.x, height - part.y - part.height, part.width, part.height}});
    }
    SetSceneAlpha(cse::render::SceneAlpha::Kept);
}

bool Bloom_IsSmoke(const model_s& sprite) {
    // The second one is for a client library that thinks it draws without a graphics card.
    return !strcmp(sprite.name, "sprites/gas_puff_01.spr") || !strcmp(sprite.name, "sprites/black_smoke4.spr");
}

void Bloom_MarkSmoke(bool isSmoke) {
    if (view.glows) {
        SetSceneAlpha(isSmoke ? cse::render::SceneAlpha::Smoke : cse::render::SceneAlpha::Kept);
    }
}

void Bloom_DrawView() {
    if (!view.glows) {
        return;
    }
    view.glows = false;
    SetSceneAlpha(cse::render::SceneAlpha::Usual);
    const cse::volfog::VolumetricFogRenderer* fog = VolumetricFog_Renderer();
    Post([frame = view.frame, fog](const Target& to, std::string& error) {
        const cse::render::SceneFog sceneFog = fog ? fog->Current() : cse::render::SceneFog{};
        return to.renderer->Draw(*to.session, to.session->EffectAccess(), frame, sceneFog, error);
    });
}
