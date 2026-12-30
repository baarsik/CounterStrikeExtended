#include "soft_smoke.h"
#include "quakedef.h"
#include "client.h"
#include "conprint.h"
#include "cse_client_features.h"
#include "cse_feature_drawing.h"
#include "gl_model.h"
#include "glquake.h"
#include "render.h"
#include "soft_smoke_api.h"
#include "soft_smoke_shape.h"
#include "volumetric_fog.h"
#include "render/backend.h"
#include "render/native/frame_stream.h"
#include "render/native/gpu_device.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"
#include "render/native/soft_smoke_renderer.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

extern vec3_t r_origin;
extern vec3_t vup;
extern vec3_t vpn;
extern vec3_t vright;
extern qboolean envmap;
extern qboolean g_bUserFogOn;

namespace cse {
namespace softsmoke {
namespace {

// The scene's color format, as GpuSession creates it.
constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr std::size_t kAxes = 3;

// What the smoke is drawn with. The renderer is a plain pointer because a fatal error exits without StopRenderer, and
// its resources must not be released after the device. The queued work copies this, and StopRenderer waits for it.
struct Drawing {
    render::GpuSession* session = nullptr;
    render::RenderThread* thread = nullptr;
    // Used only by work of the thread, except while that is idle.
    SoftSmokeRenderer* renderer = nullptr;
};
Drawing drawing;
// Decided once for each renderer. Written by the game's thread, or by work that it waits for.
SoftSmokeSupport support = SoftSmokeSupport::Undecided;

bool Prepare(const Drawing& target, const render::GpuEffectAccess& scene, std::string& error) {
    if (!scene.depth) {
        error = "the depth of the scene cannot be read";
        return false;
    }
    return target.renderer->Prepare(scene.device, kSceneFormat, scene.samples, scene.width, scene.height, error);
}

bool HasScene() {
    const render::SceneExtent scene = drawing.session->Extent();
    return scene.width > 0 && scene.height > 0;
}

// On the render thread. Undecided if nothing speaks against soft smoke so far.
SoftSmokeSupport DepthSupport() {
    const render::GpuEffectAccess scene = drawing.session->EffectAccess();
    if (scene.depth) {
        return SoftSmokeSupport::Undecided;
    }
    const bool antialiased = scene.samples != SDL_GPU_SAMPLECOUNT_1;
    return antialiased && render::SupportsDepthReads(scene.device, drawing.session->Traits(), SDL_GPU_SAMPLECOUNT_1) ?
        SoftSmokeSupport::OnlyWithoutAntialiasing : SoftSmokeSupport::No;
}

// On the render thread. The error stays empty if the renderer never could.
SoftSmokeSupport Decide(std::string& error) {
    const SoftSmokeSupport depth = DepthSupport();
    if (depth != SoftSmokeSupport::Undecided) {
        return depth;
    }
    return Prepare(drawing, drawing.session->EffectAccess(), error) ? SoftSmokeSupport::Yes : SoftSmokeSupport::No;
}

// Runs on the render thread, in order with the scene. A failure ends the game like that of any other scene draw.
void Draw(const Drawing& target, const SoftSmokeFrame& frame) {
    // Resolving and resizing exchange the textures of the scene, so ask for them only now.
    const render::GpuEffectAccess scene = target.session->EffectAccess();
    std::string error;
    if (!Prepare(target, scene, error) || !target.renderer->Draw(*target.session, scene, frame, error)) {
        target.thread->Fail("Soft smoke: " + error);
    }
}

// The pictures of the sprite that the last puffs used, in the form the renderer reads. Kept as long as the engine's
// textures stay the same: a map change can put another sprite, or the same one in new textures, at the same address.
class SpritePictures {
public:
    // False if the sprite has no pictures that soft smoke can use.
    bool Load(const model_s* model, const render::TextureStore& textures) {
        if (!FindFrames(model, textures)) {
            return false;
        }
        // Also remembers a sprite that it refused.
        if (current != wanted) {
            Convert();
            current = wanted;
        }
        return sprite != nullptr;
    }

    const std::shared_ptr<const SmokeSprite>& Sprite() const {
        return sprite;
    }

    const SpriteDensity& Density() const {
        return density;
    }

private:
    // Generation and revision of the texture of each frame.
    using Identity = std::pair<std::uint64_t, std::uint64_t>;

    static constexpr std::size_t kChannels = 4;
    static constexpr std::size_t kAlphaChannel = 3;
    // The renderer puts the frames into the layers of one texture. Every Vulkan device has this many.
    static constexpr int kMostFrames = 256;

    bool FindFrames(const model_s* model, const render::TextureStore& textures) {
        wanted.clear();
        images.clear();
        if (!model || model->type != mod_sprite || !model->cache.data) {
            return false;
        }
        const auto* source = static_cast<const msprite_t*>(model->cache.data);
        if (source->numframes <= 0 || source->numframes > kMostFrames) {
            return false;
        }
        for (int frame = 0; frame < source->numframes; ++frame) {
            const mspriteframedesc_t& description = source->frames[frame];
            if (description.type != SPR_SINGLE || !description.frameptr) {
                return false;
            }
            const auto name = static_cast<std::uint32_t>(description.frameptr->gl_texturenum);
            const auto texture = textures.Find(name & render::kMaximumGeneratedTextureName);
            if (!texture) {
                return false;
            }
            const auto level = texture->levels.find(0);
            if (level == texture->levels.end() || !Usable(*level->second)) {
                return false;
            }
            wanted.emplace_back(texture->generation, texture->revision);
            images.push_back(level->second.get());
        }
        return true;
    }

    // All frames need the size of the first one.
    bool Usable(const render::TextureImage& image) const {
        const std::size_t pixels = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
        return image.defined && pixels > 0 && image.pixels.size() == pixels * kChannels &&
            (images.empty() || (image.width == images.front()->width && image.height == images.front()->height));
    }

    // The renderer reads only the alpha, and the smoke's grey takes the place of the color. That is the same as the
    // picture if its visible pixels are white. The game's sprite has one color for all pixels, the last of its palette,
    // which is white. Every gamma keeps white exactly, and so does a change of the size, so there is no tolerance.
    static bool IsWhite(const render::TextureImage& image) {
        static constexpr std::uint8_t kWhite = 255;
        for (std::size_t pixel = 0; pixel < image.pixels.size(); pixel += kChannels) {
            const std::uint8_t* const rgba = &image.pixels[pixel];
            if (rgba[kAlphaChannel] != 0 && std::any_of(rgba, rgba + kAlphaChannel,
                [](std::uint8_t value) { return value != kWhite; })) {
                return false;
            }
        }
        return true;
    }

    // Leaves no sprite if a frame has a color of its own.
    void Convert() {
        sprite.reset();
        if (!std::all_of(images.begin(), images.end(),
            [](const render::TextureImage* image) { return IsWhite(*image); })) {
            return;
        }
        const render::TextureImage& first = *images.front();
        const std::size_t pixelsPerFrame = first.pixels.size() / kChannels;
        auto converted = std::make_shared<SmokeSprite>();
        converted->width = static_cast<std::uint32_t>(first.width);
        converted->height = static_cast<std::uint32_t>(first.height);
        converted->frames = static_cast<std::uint32_t>(images.size());
        converted->pixels.reserve(pixelsPerFrame * images.size());
        for (const render::TextureImage* image : images) {
            for (std::size_t pixel = 0; pixel < pixelsPerFrame; ++pixel) {
                converted->pixels.push_back(image->pixels[pixel * kChannels + kAlphaChannel]);
            }
        }
        density.Build(converted->pixels.data(), pixelsPerFrame, converted->frames);
        sprite = std::move(converted);
    }

    std::vector<Identity> current;
    // Null if soft smoke cannot use the current textures.
    std::shared_ptr<const SmokeSprite> sprite;
    SpriteDensity density;
    // Valid only during Load.
    std::vector<Identity> wanted;
    std::vector<const render::TextureImage*> images;
};
SpritePictures pictures;

// The view that is being drawn.
struct Collection {
    bool open = false;
    // The sprite of the first puff.
    const model_s* sprite = nullptr;
    // The last sprite that soft smoke cannot use, so that only its first puff looks at all frames.
    const model_s* refused = nullptr;
    SoftSmokeFrame frame;
};
Collection collection;
TileLists tileLists;

// The client's overview has no depth of the world, the developer's overview is not a perspective view, and the pictures
// for an environment map are for a file.
bool ViewShowsSoftSmoke() {
    return !r_refdef.onlyClientDraws && !CL_IsDevOverviewMode() && !envmap;
}

// The fog that the world of this view has, a server's or the game's own. The client decides about the fog of the next
// view while it draws its triangles, so ask before that.
SmokeFog DescribeFog(const render::RasterState& raster) {
    // Deeper, the eyes are under water, whose own fog leaves the smoke alone.
    constexpr int kDeepestLevelWithFog = 2;
    SmokeFog fog;
    if (!g_bUserFogOn || cl.waterlevel > kDeepestLevelWithFog || !(raster.fogDensity > 0.0f)) {
        return fog;
    }
    constexpr float kWhite = 255.0f;
    for (std::size_t channel = 0; channel < std::size(fog.color); ++channel) {
        fog.color[channel] = raster.fogColor[channel] * kWhite;
    }
    fog.density = raster.fogDensity;
    fog.kind = SmokeFogKind::Flat;
    const cse::fog::Fog* server = CL_CseFog();
    if (server && VolumetricFog_InView()) {
        fog.kind = server->kind == cse::fog::Kind::Free ? SmokeFogKind::Free : SmokeFogKind::Matched;
    }
    return fog;
}

// Reads the view from the engine and the recorded drawing state. False if it does not fit the scene, which can happen
// for a frame while the window changes its size, or if its depths are not usable. The renderer refuses such views too,
// but there it ends the game.
bool DescribeView(SoftSmokeFrame& frame) {
    const render::FrameRecorder* recorder = render::BackendRecorder();
    if (!recorder) {
        return false;
    }
    const render::SceneExtent scene = drawing.session->Extent();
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
    frame.viewport.x = x;
    frame.viewport.y = static_cast<int>(scene.height) - bottom - height;
    frame.viewport.width = width;
    frame.viewport.height = height;

    // The projection scales a place by the inverse tangents of the half angles.
    constexpr std::size_t kScaleX = 0;
    constexpr std::size_t kScaleY = 5;
    const std::array<float, 16>& projection = recorder->State().Matrix(render::MatrixMode::Projection).values;
    if (!(projection[kScaleX] > 0.0f) || !(projection[kScaleY] > 0.0f)) {
        return false;
    }
    frame.tanHalfWidth = 1.0f / projection[kScaleX];
    frame.tanHalfHeight = 1.0f / projection[kScaleY];
    frame.farPlane = static_cast<float>(R_ServerFarPlane());
    frame.depthRange[0] = static_cast<float>(raster.depthRange[0]);
    frame.depthRange[1] = static_cast<float>(raster.depthRange[1]);
    // The server chooses the far plane, and glFrustum takes one before the near plane.
    if (!(frame.farPlane > frame.nearPlane) || frame.depthRange[0] == frame.depthRange[1]) {
        return false;
    }
    for (std::size_t axis = 0; axis < kAxes; ++axis) {
        frame.eye[axis] = r_origin[axis];
        frame.forward[axis] = vpn[axis];
        frame.right[axis] = vright[axis];
        frame.up[axis] = vup[axis];
    }
    frame.time = static_cast<float>(cl.time);
    frame.quality = CL_HighEffectQuality() ? SmokeQualityHigh : SmokeQualityLow;
    frame.fog = DescribeFog(raster);
    return true;
}

// Also brings the puffs into order. False if none is on the screen.
bool ListTiles(SoftSmokeFrame& frame) {
    if (frame.puffs.empty()) {
        return false;
    }
    if (frame.fog.kind != SmokeFogKind::None) {
        // The client sorts them by their distance to the player, who can be elsewhere than the eye.
        SortFromFar(frame.puffs);
    }
    View view{};
    for (std::size_t axis = 0; axis < kAxes; ++axis) {
        view.forward[axis] = frame.forward[axis];
        view.right[axis] = frame.right[axis];
        view.up[axis] = frame.up[axis];
    }
    view.tanHalfWidth = frame.tanHalfWidth;
    view.tanHalfHeight = frame.tanHalfHeight;
    view.width = frame.viewport.width;
    view.height = frame.viewport.height;
    tileLists.Build(view, frame.puffs.data(), frame.puffs.size());
    const PixelRect bounds = tileLists.Bounds();
    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        return false;
    }
    frame.tiles.words = tileLists.Words();
    frame.tiles.wordsPerTile = tileLists.WordsPerTile();
    frame.tiles.columns = tileLists.Columns();
    frame.tiles.rows = tileLists.Rows();
    frame.tiles.bounds = bounds;
    return true;
}

bool CSE_ABI_CALL Available() {
    return SoftSmoke_Allowed() && SoftSmoke_Support() == SoftSmokeSupport::Yes;
}

bool CSE_ABI_CALL Submit(const DrawnPuff* drawn) {
    if (!collection.open || !drawn) {
        return false;
    }
    SoftSmokeFrame& frame = collection.frame;
    if (!frame.sprite) {
        if (drawn->sprite && drawn->sprite == collection.refused) {
            return false;
        }
        if (!pictures.Load(drawn->sprite, render::BackendRecorder()->Textures())) {
            collection.refused = drawn->sprite;
            return false;
        }
        collection.sprite = drawn->sprite;
        frame.sprite = pictures.Sprite();
    } else if (drawn->sprite != collection.sprite) {
        // All smoke of the game has the same sprite. The client draws puffs with another one itself.
        return false;
    }

    Puff puff{};
    for (std::size_t axis = 0; axis < kAxes; ++axis) {
        puff.origin[axis] = drawn->origin[axis];
    }
    puff.side = drawn->side;
    puff.rollDegrees = drawn->rollDegrees;
    puff.frame = drawn->frame;
    puff.alpha = drawn->alpha;
    puff.grey = drawn->grey;
    PuffConstants constants;
    // An invisible puff is taken too, since nobody has to draw it.
    if (MakePuffConstants(puff, frame.eye, pictures.Density(), constants)) {
        frame.puffs.push_back(constants);
    }
    return true;
}

void CSE_ABI_CALL DrawTaken() {
    SoftSmoke_DrawView();
}

bool CSE_ABI_CALL Pictures(SmokePictures* wanted) {
    // The first puff of a view sets its sprite, and no other sprite is loaded until the next view.
    if (!wanted || !collection.sprite) {
        return false;
    }
    const SmokeSprite& sprite = *pictures.Sprite();
    wanted->alpha = sprite.pixels.data();
    wanted->width = sprite.width;
    wanted->height = sprite.height;
    wanted->frames = sprite.frames;
    return true;
}

SoftSmokeApi api{sizeof(SoftSmokeApi), SoftSmokeVersion, Available, Submit, DrawTaken, Pictures};

void* CreateSoftSmoke() {
    return &api;
}
EXPOSE_INTERFACE_FN(CreateSoftSmoke, SoftSmokeApi, SoftSmokeInterface);

} // namespace
} // namespace softsmoke
} // namespace cse

using namespace cse::softsmoke;

void SoftSmoke_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    SoftSmoke_StopRenderer();
    drawing.session = &session;
    drawing.thread = &thread;
    drawing.renderer = new SoftSmokeRenderer;
    if (HasScene()) {
        thread.Run([]() {
            support = DepthSupport();
        });
    }
}

void SoftSmoke_StopRenderer() {
    if (!drawing.thread) {
        return;
    }
    drawing.thread->Drain();
    drawing.renderer->Release();
    delete drawing.renderer;
    drawing = {};
    support = SoftSmokeSupport::Undecided;
    collection = {};
    // The next renderer counts its textures from the start.
    pictures = {};
}

SoftSmokeSupport SoftSmoke_Support() {
    if (!drawing.session) {
        return SoftSmokeSupport::No;
    }
    if (support != SoftSmokeSupport::Undecided || !HasScene()) {
        return support;
    }
    // Stays if the render thread has failed and runs nothing.
    support = SoftSmokeSupport::No;
    std::string error;
    drawing.thread->Run([&error]() {
        support = Decide(error);
    });
    if (!error.empty()) {
        Con_Printf("Soft smoke unavailable: %s\n", error.c_str());
    }
    return support;
}

bool SoftSmoke_MayDraw() {
    return drawing.session && (support == SoftSmokeSupport::Yes || support == SoftSmokeSupport::Undecided);
}

void SoftSmoke_BeginView() {
    collection.open = false;
    collection.sprite = nullptr;
    if (!ViewShowsSoftSmoke() || !Available()) {
        return;
    }
    collection.refused = nullptr;
    collection.frame = {};
    collection.open = DescribeView(collection.frame);
}

void SoftSmoke_DrawView() {
    if (!collection.open) {
        return;
    }
    collection.open = false;
    if (!ListTiles(collection.frame)) {
        return;
    }
    cse::render::FlushBackend();
    drawing.thread->Post([target = drawing, frame = std::move(collection.frame)]() {
        Draw(target, frame);
    });
}
