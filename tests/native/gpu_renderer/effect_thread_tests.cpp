// The radar, Smoked glass and night vision effects with their GPU work on a render thread, posted as backend.cpp does.
// The same calls without the thread are the reference.
#include "gpu_session.h"
#include "night_vision_policy.h"
#include "radar_renderer_gpu.h"
#include "render_thread.h"
#include "test_support.h"
#include "vgui_backdrop_regions.h"
#include "vgui_glass_optics.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace cse::render;
using cse::render::fixture::Original;

namespace {

constexpr int kSide = 64;
constexpr int kHalf = kSide / 2;
constexpr std::uint64_t kEpoch = 5;
constexpr std::size_t kChannels = 4;
constexpr unsigned kSingleSample = 1;
constexpr unsigned kMultisample = 4;
constexpr std::uint8_t kFull = 255;
constexpr std::size_t kTextureStorage = 1024 * 1024;

using Color = std::array<std::uint8_t, 3>;
constexpr Color kRed{{kFull, 0, 0}};
constexpr Color kGreen{{0, kFull, 0}};
constexpr Color kBlue{{0, 0, kFull}};
constexpr Color kYellow{{kFull, kFull, 0}};
constexpr Color kBlack{{0, 0, 0}};
constexpr Color kWhite{{kFull, kFull, kFull}};

// Counts the renderer's GPU textures and fails its SDL calls. The render thread uses it too, so the main thread
// touches it only while that thread is idle.
struct GpuProbe {
    std::size_t liveTextures = 0;
    // Fail the given upcoming call while nonzero.
    unsigned texturesUntilFailure = 0;
    unsigned buffersUntilFailure = 0;
    unsigned passesUntilFailure = 0;
    bool failEveryTexture = false;
    unsigned failures = 0;
    unsigned passes = 0;
    std::thread::id failedThread;

    bool Fails(unsigned& untilFailure) {
        const bool counted = untilFailure > 0 && --untilFailure == 0;
        return counted && RecordFailure();
    }

    bool RecordFailure() {
        ++failures;
        failedThread = std::this_thread::get_id();
        SDL_SetError("fixture GPU failure");
        return true;
    }
};
GpuProbe probe;

void Check(bool condition, const std::string& message) {
    if (!condition) {
        fixture::Fail("FAIL effect thread: " + message);
    }
}

enum class Mode {
    // The render thread is not started, as with -norenderthread.
    Inline,
    // The render thread works while the main thread records.
    Threaded,
    // The render thread starts on a frame only when the main thread has recorded all of it, which is the longest
    // delay that a queued call can see.
    Held
};

constexpr std::array<Mode, 3> kModes{{Mode::Inline, Mode::Threaded, Mode::Held}};

std::string Name(Mode mode) {
    switch (mode) {
    case Mode::Inline:
        return "inline";
    case Mode::Threaded:
        return "threaded";
    case Mode::Held:
        return "held";
    }
    return "unknown";
}

class Gate {
public:
    void Open() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            open_ = true;
        }
        condition_.notify_all();
    }

    void Wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this]() {
            return open_;
        });
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool open_ = false;
};

struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bytes;

    // Readback rows run bottom-up; x and y are HUD coordinates with y down.
    Color At(int x, int y) const {
        const auto row = static_cast<std::size_t>(height - 1 - y);
        const std::size_t offset = (row * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * kChannels;
        return {{bytes[offset], bytes[offset + 1], bytes[offset + 2]}};
    }

    bool operator==(const Image& other) const {
        return width == other.width && height == other.height && bytes == other.bytes;
    }

    bool operator!=(const Image& other) const {
        return !(*this == other);
    }
};

std::string Describe(const Color& color) {
    return "(" + std::to_string(color[0]) + ", " + std::to_string(color[1]) + ", " + std::to_string(color[2]) + ")";
}

void CheckColor(const Image& image, int x, int y, const Color& expected, const std::string& message) {
    // The map shader's brightness factor and its inverse round separately.
    constexpr int kTolerance = 1;
    const Color actual = image.At(x, y);
    for (std::size_t channel = 0; channel < actual.size(); ++channel) {
        Check(std::abs(int(actual[channel]) - int(expected[channel])) <= kTolerance,
            message + ": got " + Describe(actual) + ", expected " + Describe(expected));
    }
}

std::shared_ptr<const SharedPalette> currentPalette;

std::shared_ptr<const SharedPalette> ProvidePalette(std::uint32_t) {
    return currentPalette;
}

// A session whose work goes through a render thread in the way of backend.cpp.
class Renderer {
public:
    Renderer(Mode mode, int width, int height, unsigned samples) : mode_(mode), samples_(samples) {
        std::string error;
        Check(fixture::OpenSession(session, nullptr, error), "open session: " + error);
        session.SetEffectThread(&thread);
        if (mode_ != Mode::Inline) {
            Check(thread.Start(), "start the render thread");
        }
        Resize(width, height);
        Effects();
    }

    ~Renderer() {
        Release();
        Finish();
        session.SetEffectThread(nullptr);
        thread.Stop();
        session.Shutdown();
        Check(probe.liveTextures == 0, Name(mode_) + ": shutdown releases every GPU texture");
    }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool Threaded() const {
        return thread.Started();
    }

    int Width() const {
        return width_;
    }

    int Height() const {
        return height_;
    }

    RadarRendererGpu& Effects(std::uint64_t epoch = kEpoch) {
        auto& effects = session.RadarEffects(epoch);
        effects.SetTextureSource(&store, &state, ProvidePalette);
        return effects;
    }

    RasterState Raster() const {
        RasterState raster;
        raster.viewport = {{0, 0, width_, height_}};
        return raster;
    }

    void Submit(FrameSnapshot snapshot) {
        const auto frame = std::make_shared<FrameSnapshot>(std::move(snapshot));
        lastWork_ = thread.Post([this, frame]() {
            std::string error;
            if (!session.Render(*frame, error)) {
                thread.Fail(error);
            }
        });
    }

    void Resize(int width, int height) {
        const bool held = gate_ != nullptr;
        Release();
        thread.Run([&]() {
            std::string error;
            Check(session.Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), samples_,
                error), "resize: " + error);
        });
        width_ = width;
        height_ = height;
        if (held) {
            Hold();
        }
    }

    // Keeps the thread from starting on the work that follows. Does nothing in the other modes.
    void Hold() {
        if (mode_ == Mode::Held && !gate_) {
            gate_ = std::make_shared<Gate>();
            thread.Post([gate = gate_]() {
                gate->Wait();
            });
        }
    }

    void Release() {
        if (gate_) {
            gate_->Open();
            gate_.reset();
        }
    }

    // For another thread, which opens the gate while this one waits.
    std::shared_ptr<Gate> TakeGate() {
        return std::exchange(gate_, nullptr);
    }

    // The effect's map build waits for the thread, so a held thread has to run first.
    CseRadarResult BuildMapImage(const CseRadarMapImageBuild& build, CseRadarTexture& image) {
        const bool held = gate_ != nullptr;
        Release();
        const auto result = Effects().BuildMapImage(build, image);
        if (held) {
            Hold();
        }
        return result;
    }

    void Drain() {
        Release();
        thread.Drain();
        std::string reason;
        Check(!thread.Failed(reason), Name(mode_) + ": the renderer failed: " + reason);
    }

    // Reads the scene in order with the recorded work, without waiting for it.
    std::shared_ptr<const Image> Capture() {
        auto image = std::make_shared<Image>();
        image->width = width_;
        image->height = height_;
        image->bytes.resize(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * kChannels);
        lastWork_ = thread.Post([this, image]() {
            std::string error;
            Check(session.ReadPixels(0, 0, image->width, image->height, static_cast<unsigned>(kChannels), 1,
                image->bytes.data(), error), "read the scene: " + error);
        });
        return image;
    }

    Image Read() {
        const auto image = Capture();
        Drain();
        return *image;
    }

    // Lets the thread run and leaves at most this frame unfinished.
    void EndFrame() {
        Release();
        thread.Wait(previousFrame_);
        previousFrame_ = lastWork_;
    }

    // A command buffer belongs to the thread that began it, so this submits an open one there.
    void Finish() {
        thread.Run([this]() {
            std::string error;
            Check(session.Finish(error), "finish: " + error);
        });
    }

    // Destroyed after the thread and the session, which can still hold textures.
    TextureStore store{kTextureStorage};
    LegacyState state;
    GpuSession session;
    RenderThread thread;

private:
    const Mode mode_;
    const unsigned samples_;
    int width_ = 0;
    int height_ = 0;
    std::shared_ptr<Gate> gate_;
    RenderThread::Ticket lastWork_ = 0;
    RenderThread::Ticket previousFrame_ = 0;
};

FrameSnapshot EmptyFrame(const Renderer& renderer) {
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(renderer.Width());
    frame.info.height = static_cast<std::uint32_t>(renderer.Height());
    return frame;
}

float Unit(std::uint8_t value) {
    return static_cast<float>(value) / kFull;
}

FrameSnapshot ClearFrame(const Renderer& renderer, const Color& color) {
    auto frame = EmptyFrame(renderer);
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor | kClearDepth;
    clear.clear.color = {{Unit(color[0]), Unit(color[1]), Unit(color[2]), 1}};
    frame.events.push_back(clear);
    return frame;
}

// The corner colors run from the first to the second color, so blurs and refraction have something to change.
void AddQuad(FrameSnapshot& frame, const cse::ui::BackdropRect& area, const Color& from, const Color& to,
    std::shared_ptr<const TextureObject> texture = nullptr) {
    const auto width = static_cast<float>(frame.info.width);
    const auto height = static_cast<float>(frame.info.height);
    const float left = 2 * area.x / width - 1;
    const float right = 2 * (area.x + area.width) / width - 1;
    const float top = 1 - 2 * area.y / height;
    const float bottom = 1 - 2 * (area.y + area.height) / height;
    DrawPacket draw;
    draw.primitive = Primitive::Quads;
    draw.raster.viewport = {{0, 0, static_cast<int>(frame.info.width), static_cast<int>(frame.info.height)}};
    draw.vertices.resize(4);
    draw.vertices[0].position = {{left, bottom, 0, 1}};
    draw.vertices[1].position = {{right, bottom, 0, 1}};
    draw.vertices[2].position = {{right, top, 0, 1}};
    draw.vertices[3].position = {{left, top, 0, 1}};
    for (std::size_t corner = 0; corner < draw.vertices.size(); ++corner) {
        const Color& color = corner == 0 || corner == 3 ? from : to;
        draw.vertices[corner].color = {{Unit(color[0]), Unit(color[1]), Unit(color[2]), 1}};
    }
    for (auto& matrix : draw.textureMatrices) {
        matrix = Matrix4::Identity();
    }
    if (texture) {
        draw.textures[0].environment = EnvironmentMode::Replace;
        draw.textures[0].enabled2D = true;
        draw.resources[0].texture2D = std::move(texture);
    }
    FrameEvent event;
    event.kind = FrameEventKind::Draw;
    event.drawIndex = frame.draws.size();
    frame.draws.push_back(std::move(draw));
    frame.events.push_back(event);
}

constexpr int kTextureSide = 2;
constexpr std::size_t kTexels = kTextureSide * kTextureSide;

std::vector<std::uint8_t> SolidPixels(const Color& color) {
    std::vector<std::uint8_t> pixels;
    for (std::size_t texel = 0; texel < kTexels; ++texel) {
        pixels.insert(pixels.end(), color.begin(), color.end());
        pixels.push_back(kFull);
    }
    return pixels;
}

// A texture outside the store, which lives as long as somebody holds it.
std::shared_ptr<TextureObject> LooseTexture(const Color& color) {
    auto image = std::make_shared<TextureImage>();
    image->width = kTextureSide;
    image->height = kTextureSide;
    image->defined = true;
    image->pixels = SolidPixels(color);
    auto object = std::make_shared<TextureObject>();
    object->generation = 1;
    object->sampler.minification = Filter::Nearest;
    object->sampler.magnification = Filter::Nearest;
    object->levels[0] = std::move(image);
    return object;
}

void UploadImage(Renderer& renderer, std::uint32_t name, const TextureUpload& upload) {
    auto& store = renderer.store;
    auto& state = renderer.state;
    PixelStoreState tightRows;
    tightRows.unpackAlignment = 1;
    Check(store.Bind(state, TextureTarget::Texture2D, name) == Status::Ok &&
        store.Upload(state, TextureTarget::Texture2D, upload, tightRows, false) == Status::Ok &&
        store.Parameter(state, TextureTarget::Texture2D, TextureParameter::MinFilter,
            static_cast<int>(Filter::Nearest)) == Status::Ok, "upload a texture");
}

void UploadColor(Renderer& renderer, std::uint32_t name, const Color& color) {
    TextureUpload upload;
    upload.width = kTextureSide;
    upload.height = kTextureSide;
    upload.bytes = SolidPixels(color);
    UploadImage(renderer, name, upload);
}

CseRadarTexture Register(Renderer& renderer, std::uint32_t name, RadarRendererGpu::TextureRole role) {
    const auto handle = renderer.Effects().RegisterTexture(name, role, renderer.store.Find(name), nullptr);
    Check(handle.serial != 0, "register a texture");
    return handle;
}

CseRadarHudSpace Hud(const Renderer& renderer) {
    return {static_cast<float>(renderer.Width()), static_cast<float>(renderer.Height())};
}

void SetArea(CseRadarMapTextureDraw& tile, const cse::ui::BackdropRect& area) {
    const auto left = static_cast<float>(area.x);
    const auto top = static_cast<float>(area.y);
    const auto right = static_cast<float>(area.x + area.width);
    const auto bottom = static_cast<float>(area.y + area.height);
    tile.vertexCount = 4;
    tile.vertices[0] = {{left, top}, {0, 0}};
    tile.vertices[1] = {{right, top}, {1, 0}};
    tile.vertices[2] = {{right, bottom}, {1, 1}};
    tile.vertices[3] = {{left, bottom}, {0, 1}};
}

CseRadarMapTextureDraw SpriteTile(const Renderer& renderer, CseRadarTexture texture,
    const cse::ui::BackdropRect& area) {
    CseRadarMapTextureDraw tile{};
    tile.size = sizeof(tile);
    tile.rendererEpoch = kEpoch;
    tile.hud = Hud(renderer);
    tile.texture = texture;
    tile.mode = CSE_RADAR_MAP_PLAIN_OVERVIEW;
    std::fill(std::begin(tile.modulation), std::end(tile.modulation), 1.0f);
    SetArea(tile, area);
    return tile;
}

// Shows a map image with its own colors: the mask's edge is far away, and the modulation undoes the shader's
// brightness at the center.
CseRadarMapTextureDraw ImageTile(const Renderer& renderer, CseRadarTexture image, const cse::ui::BackdropRect& area) {
    constexpr float kCenterBrightness = 1.15f;
    constexpr float kFarEdge = 1.0e6f;
    auto tile = SpriteTile(renderer, image, area);
    tile.mode = CSE_RADAR_MAP_PREMULTIPLIED_IMAGE;
    tile.mask = {{kHalf, kHalf}, kFarEdge, 1, CSE_RADAR_SHAPE_SQUARE, 0};
    std::fill(tile.modulation, tile.modulation + 3, 1 / kCenterBrightness);
    return tile;
}

using QuadVertices = std::array<CseRadarPrimitiveVertex, 4>;

QuadVertices PrimitiveQuad(const cse::ui::BackdropRect& area, unsigned shape, const Color& color, float alpha) {
    constexpr float kAntialias = 1.2f;
    constexpr std::array<std::array<float, 2>, 4> kCorners{{{{0, 0}}, {{1, 0}}, {{1, 1}}, {{0, 1}}}};
    QuadVertices vertices{};
    for (std::size_t corner = 0; corner < vertices.size(); ++corner) {
        auto& vertex = vertices[corner];
        vertex.position[0] = area.x + kCorners[corner][0] * area.width;
        vertex.position[1] = area.y + kCorners[corner][1] * area.height;
        vertex.shape[0] = static_cast<float>(shape);
        for (std::size_t channel = 0; channel < color.size(); ++channel) {
            vertex.color[channel] = Unit(color[channel]);
        }
        vertex.color[3] = alpha;
        if (shape == CSE_RADAR_PRIMITIVE_GLYPH) {
            vertex.triangle[0] = kCorners[corner][0];
            vertex.triangle[1] = kCorners[corner][1];
        } else {
            vertex.shape[1] = kAntialias;
            vertex.shape[2] = area.width * 0.4f;
            vertex.center[0] = area.x + area.width * 0.5f;
            vertex.center[1] = area.y + area.height * 0.5f;
        }
    }
    return vertices;
}

// The vertices are the caller's and die with this call, which must be enough.
CseRadarResult DrawQuad(Renderer& renderer, const QuadVertices& quad, CseRadarTexture atlas) {
    auto vertices = std::make_unique<QuadVertices>(quad);
    CseRadarPrimitiveBatch batch{};
    batch.size = sizeof(batch);
    batch.rendererEpoch = kEpoch;
    batch.hud = Hud(renderer);
    batch.atlas = atlas;
    batch.quadCount = 1;
    batch.vertices = vertices->data();
    const auto result = renderer.Effects().DrawPrimitiveQuads(batch, renderer.Raster());
    // Freed memory can keep its contents, so make a late reader visible.
    vertices->fill({});
    return result;
}

CseRadarResult DrawBackdrop(Renderer& renderer, float x, float y, float extent, const RasterState& raster) {
    CseRadarBackdropDraw backdrop{};
    backdrop.size = sizeof(backdrop);
    backdrop.rendererEpoch = kEpoch;
    backdrop.hud = Hud(renderer);
    backdrop.x = x;
    backdrop.y = y;
    backdrop.extent = extent;
    backdrop.darken = 0.5f;
    backdrop.opacity = 1;
    backdrop.shape = CSE_RADAR_SHAPE_SQUARE;
    return renderer.Effects().DrawRadarBackdrop(backdrop, raster);
}

CseRadarResult DrawBackdrop(Renderer& renderer, float x, float y, float extent) {
    return DrawBackdrop(renderer, x, y, extent, renderer.Raster());
}

CseRadarResult DrawRing(Renderer& renderer, float radius, const Color& color) {
    CseRadarMaskRingDraw ring{};
    ring.size = sizeof(ring);
    ring.rendererEpoch = kEpoch;
    ring.hud = Hud(renderer);
    ring.outer = {{kHalf, kHalf}, radius, 1, CSE_RADAR_SHAPE_CIRCLE, 0};
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        ring.color[channel] = Unit(color[channel]);
    }
    ring.color[3] = 1;
    return renderer.Effects().DrawMaskRing(ring, renderer.Raster());
}

bool DrawPanel(Renderer& renderer, const cse::ui::BackdropRect& panel, bool liquid, float radius = 0) {
    // On the stack: the effect must copy it.
    const auto material = cse::ui::GlassMaterialFor(liquid, static_cast<float>(panel.width),
        static_cast<float>(panel.height), renderer.Height());
    const cse::ui::BackdropStyle style{1, 1, 0.5f};
    return renderer.Effects().DrawSmoked(panel, panel, renderer.Width(), renderer.Height(), style, radius,
        renderer.Raster(), 0, &material);
}

bool DrawNightVision(Renderer& renderer, float grainSeed = 0) {
    cse::nightvision::Frame frame{};
    frame.style = cse::nightvision::Style::GreenPhosphor;
    frame.brightenWeight = 0.4f;
    frame.darkenWeight = 0.3f;
    frame.grainSeed = grainSeed;
    frame.grainScale = 1;
    return renderer.Effects().DrawNightVision(frame, 0, 0, renderer.Width(), renderer.Height());
}

// A map of one square whose vertices have the color, over the optional base texture. The caller's arrays die with this
// call.
CseRadarResult BuildSquare(Renderer& renderer, const Color& color, CseRadarTexture base, CseRadarTexture& image) {
    constexpr std::array<std::uint32_t, 6> kIndices{{0, 1, 2, 0, 2, 3}};
    constexpr std::array<std::array<float, 2>, 4> kCorners{{{{0, 0}}, {{1, 0}}, {{1, 1}}, {{0, 1}}}};
    std::array<CseRadarMapVertex, 4> vertices{};
    for (std::size_t corner = 0; corner < vertices.size(); ++corner) {
        auto& vertex = vertices[corner];
        std::copy(kCorners[corner].begin(), kCorners[corner].end(), vertex.position);
        std::copy(kCorners[corner].begin(), kCorners[corner].end(), vertex.baseUv);
        vertex.position[2] = 1;
        for (std::size_t channel = 0; channel < color.size(); ++channel) {
            vertex.color[channel] = Unit(color[channel]);
        }
        vertex.color[3] = 1;
    }
    CseRadarMapDraw draw{};
    draw.indexCount = static_cast<std::uint32_t>(kIndices.size());
    draw.base = base;
    draw.textureFlags = base.serial ? CSE_RADAR_MAP_USE_BASE : 0;
    const CseRadarMapPass pass{0, 0, 1, 1, 0, 2, 0, 1, CSE_RADAR_DEPTH_TOPMOST, 1};
    CseRadarMapImageBuild build{};
    build.size = sizeof(build);
    build.rendererEpoch = kEpoch;
    build.tone = CSE_RADAR_TONE_FLAT;
    build.vertexCount = static_cast<std::uint32_t>(vertices.size());
    build.indexCount = static_cast<std::uint32_t>(kIndices.size());
    build.drawCount = 1;
    build.passCount = 1;
    build.vertices = vertices.data();
    build.indices = kIndices.data();
    build.draws = &draw;
    build.passes = &pass;
    return renderer.BuildMapImage(build, image);
}

constexpr cse::ui::BackdropRect kWhole{0, 0, kSide, kSide};
constexpr cse::ui::BackdropRect kLeft{0, 0, kHalf, kSide};
constexpr cse::ui::BackdropRect kRight{kHalf, 0, kHalf, kSide};
constexpr int kMiddle = kSide / 2;
constexpr int kLeftX = kSide / 4;
constexpr int kRightX = 3 * kSide / 4;

void CheckHalves(const Image& image, const Color& left, const Color& right, const std::string& message) {
    CheckColor(image, kLeftX, kMiddle, left, message + ", left half");
    CheckColor(image, kRightX, kMiddle, right, message + ", right half");
}

enum Effect : unsigned {
    NightVision,
    Backdrop,
    Sprite,
    MapImage,
    Ring,
    Disc,
    Glyph,
    FlatPanel,
    LiquidPanel,
    LastScene,
    EffectCount
};
constexpr unsigned kNoEffect = EffectCount;

struct Recording {
    // What the effects returned to the recording thread.
    std::vector<int> results;
    std::vector<Image> frames;
};

constexpr int kSequenceWidth = 96;
constexpr int kSequenceHeight = 80;

// Frames in the engine's order, whose textures change right after they were drawn.
Recording RecordSequence(Mode mode, unsigned samples, unsigned omitted) {
    constexpr unsigned kFrames = 8;
    constexpr unsigned kMapRebuildPeriod = 3;
    constexpr std::uint32_t kSprite = 1;
    constexpr std::uint32_t kAtlas = 2;
    constexpr std::uint32_t kWorld = 3;
    constexpr std::array<Color, 5> kColors{{kRed, kGreen, kYellow, kBlue, kWhite}};
    const cse::ui::BackdropRect whole{0, 0, kSequenceWidth, kSequenceHeight};
    Renderer renderer(mode, kSequenceWidth, kSequenceHeight, samples);
    Recording recording;
    std::vector<std::shared_ptr<const Image>> captures;
    CseRadarTexture map{};
    UploadColor(renderer, kSprite, kRed);
    UploadColor(renderer, kAtlas, kWhite);
    UploadColor(renderer, kWorld, kYellow);
    const auto draws = [omitted](Effect effect) {
        return effect != omitted;
    };
    for (unsigned index = 0; index < kFrames; ++index) {
        const Color& color = kColors[index % kColors.size()];
        const Color& other = kColors[(index + 1) % kColors.size()];
        const int step = static_cast<int>(index);
        renderer.Hold();
        renderer.Effects().BeginSmokedFrame();
        auto world = ClearFrame(renderer, kBlack);
        AddQuad(world, whole, color, other);
        AddQuad(world, {8 + step, 8, 16, 40}, kWhite, kWhite, renderer.store.Find(kWorld));
        renderer.Submit(std::move(world));
        UploadColor(renderer, kWorld, other);
        if (draws(NightVision)) {
            recording.results.push_back(DrawNightVision(renderer, static_cast<float>(index)));
        }
        const bool requested = renderer.Effects().SmokedCaptureRequested();
        recording.results.push_back(requested);
        recording.results.push_back(renderer.Effects().CaptureSmoked(0, 0, kSequenceWidth, kSequenceHeight));
        auto hud = EmptyFrame(renderer);
        AddQuad(hud, {4, 60, 30, 12}, other, kBlack);
        renderer.Submit(std::move(hud));
        if (draws(Backdrop)) {
            recording.results.push_back(DrawBackdrop(renderer, 2, 2, static_cast<float>(40 + index % 2)));
        }
        if (draws(Sprite)) {
            const auto handle = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
            const auto tile = SpriteTile(renderer, handle, {6, 20 + step, 14, 10});
            recording.results.push_back(renderer.Effects().DrawMapTexture(tile, renderer.Raster()));
            UploadColor(renderer, kSprite, color);
        }
        if (draws(MapImage)) {
            if (index % kMapRebuildPeriod == 0) {
                recording.results.push_back(renderer.Effects().ReleaseImage(map));
                const auto base = Register(renderer, kWorld, RadarRendererGpu::TextureRole::World);
                recording.results.push_back(BuildSquare(renderer, kWhite, base, map));
            }
            const auto tile = ImageTile(renderer, map, {22, 20, 14, 10 + step});
            recording.results.push_back(renderer.Effects().DrawMapTexture(tile, renderer.Raster()));
        }
        if (draws(Ring)) {
            recording.results.push_back(DrawRing(renderer, static_cast<float>(10 + index), other));
        }
        if (draws(Disc)) {
            const auto quad = PrimitiveQuad({30, 4, 20, 20}, CSE_RADAR_PRIMITIVE_DISC, color, 0.75f);
            recording.results.push_back(DrawQuad(renderer, quad, {}));
        }
        if (draws(Glyph)) {
            const auto atlas = Register(renderer, kAtlas, RadarRendererGpu::TextureRole::Glyph);
            const auto quad = PrimitiveQuad({30, 40, 10, 10}, CSE_RADAR_PRIMITIVE_GLYPH, other, 1);
            recording.results.push_back(DrawQuad(renderer, quad, atlas));
            // The baked shadow of a black atlas darkens the next frame's glyph.
            UploadColor(renderer, kAtlas, index % 2 ? kWhite : kBlack);
        }
        if (draws(FlatPanel)) {
            recording.results.push_back(DrawPanel(renderer, {52, 4 + step, 40, 24}, false, 6));
        }
        if (draws(LiquidPanel)) {
            recording.results.push_back(DrawPanel(renderer, {52, 40, 40, 30}, true, 8));
        }
        auto last = EmptyFrame(renderer);
        if (draws(LastScene)) {
            AddQuad(last, {60, 34, 20, 10}, color, other);
        }
        renderer.Submit(std::move(last));
        captures.push_back(renderer.Capture());
        renderer.EndFrame();
    }
    renderer.Drain();
    for (const auto& capture : captures) {
        recording.frames.push_back(*capture);
    }
    return recording;
}

void Sequence() {
    for (const unsigned samples : {kSingleSample, kMultisample}) {
        const auto expected = RecordSequence(Mode::Inline, samples, kNoEffect);
        for (const Mode mode : {Mode::Threaded, Mode::Held}) {
            const auto recording = RecordSequence(mode, samples, kNoEffect);
            const auto label = Name(mode) + " with " + std::to_string(samples) + " samples";
            Check(recording.results == expected.results, label + ": the calls return what they return inline");
            Check(recording.frames.size() == expected.frames.size(), label + ": every frame was read");
            for (std::size_t frame = 0; frame < expected.frames.size(); ++frame) {
                Check(recording.frames[frame] == expected.frames[frame],
                    label + ": frame " + std::to_string(frame) + " differs from the inline one");
            }
        }
        // The comparison proves something only for effects that the frames show.
        for (unsigned effect = 0; effect < EffectCount; ++effect) {
            const auto without = RecordSequence(Mode::Inline, samples, effect);
            Check(without.frames.back() != expected.frames.back(),
                "effect " + std::to_string(effect) + " is visible in the last frame");
        }
    }
}

// Records two draws, with a change of their texture right after the first, and returns the scene.
Image DrawAround(Renderer& renderer, const std::function<void()>& first, const std::function<void()>& change,
    const std::function<void()>& second) {
    renderer.Drain();
    renderer.Hold();
    renderer.Submit(ClearFrame(renderer, kBlue));
    first();
    change();
    second();
    return renderer.Read();
}

void DropLooseTexture(Renderer& renderer, const std::string& label) {
    constexpr std::uint32_t kIdentity = 900;
    auto& effects = renderer.Effects();
    // Without a source the registry itself notices that a texture has gone.
    effects.SetTextureSource(nullptr, nullptr, nullptr);
    const auto live = probe.liveTextures;
    auto object = LooseTexture(kRed);
    const std::weak_ptr<TextureObject> watch = object;
    const auto handle = effects.RegisterTexture(kIdentity, RadarRendererGpu::TextureRole::Sprite, object, nullptr);
    const auto image = DrawAround(renderer, [&]() {
        Check(effects.DrawMapTexture(SpriteTile(renderer, handle, kLeft), renderer.Raster()) == CSE_RADAR_OK,
            label + ": draw a texture that is dropped next");
    }, [&]() {
        object.reset();
        effects.BeginSmokedFrame();
    }, []() {});
    CheckHalves(image, kRed, kBlue, label + ": a dropped texture is still drawn");
    Check(watch.expired(), label + ": finished work holds no texture");
    effects.BeginSmokedFrame();
    renderer.Drain();
    Check(probe.liveTextures == live, label + ": the sweep releases the GPU copy of a dropped texture");
    Check(effects.DrawMapTexture(SpriteTile(renderer, handle, kLeft), renderer.Raster()) == CSE_RADAR_INVALID_TEXTURE,
        label + ": the handle of a dropped texture is invalid");
}

void ReplaceLooseTexture(Renderer& renderer, const std::string& label) {
    constexpr std::uint32_t kIdentity = 901;
    auto& effects = renderer.Effects();
    effects.SetTextureSource(nullptr, nullptr, nullptr);
    auto object = LooseTexture(kRed);
    const auto role = RadarRendererGpu::TextureRole::Sprite;
    const auto handle = effects.RegisterTexture(kIdentity, role, object, nullptr);
    CseRadarTexture replaced{};
    const auto draw = [&](CseRadarTexture texture, const cse::ui::BackdropRect& area) {
        Check(effects.DrawMapTexture(SpriteTile(renderer, texture, area), renderer.Raster()) == CSE_RADAR_OK,
            label + ": draw around a registration");
    };
    const auto image = DrawAround(renderer, [&]() {
        draw(handle, kLeft);
    }, [&]() {
        // The old version has to live until the registry has compared it with the new one.
        const auto next = LooseTexture(kGreen);
        replaced = effects.RegisterTexture(kIdentity, role, next, nullptr);
        object = next;
        Check(replaced.serial == handle.serial, label + ": a new version keeps the handle");
    }, [&]() {
        draw(replaced, kRight);
    });
    CheckHalves(image, kRed, kGreen, label + ": registering a new version leaves the queued draw alone");
}

void TextureVersions(Mode mode) {
    constexpr std::uint32_t kName = 11;
    constexpr std::uint32_t kIndexed = 12;
    constexpr std::uint32_t kAtlas = 13;
    const auto label = Name(mode);
    const auto sprite = RadarRendererGpu::TextureRole::Sprite;
    Renderer renderer(mode, kSide, kSide, kSingleSample);
    renderer.Submit(ClearFrame(renderer, kBlack));
    renderer.Drain();
    const auto drawSprite = [&](CseRadarTexture texture, const cse::ui::BackdropRect& area) {
        const auto tile = SpriteTile(renderer, texture, area);
        Check(renderer.Effects().DrawMapTexture(tile, renderer.Raster()) == CSE_RADAR_OK, label + ": draw a sprite");
    };
    DropLooseTexture(renderer, label);
    ReplaceLooseTexture(renderer, label);
    renderer.Effects().BeginSmokedFrame();
    renderer.Drain();
    const auto live = probe.liveTextures;

    // A new upload into the same name keeps the handle.
    UploadColor(renderer, kName, kRed);
    auto handle = Register(renderer, kName, sprite);
    auto image = DrawAround(renderer, [&]() {
        drawSprite(handle, kLeft);
    }, [&]() {
        UploadColor(renderer, kName, kGreen);
    }, [&]() {
        drawSprite(handle, kRight);
    });
    CheckHalves(image, kRed, kGreen, label + ": an upload leaves the queued draw alone");

    // The same name for a new texture gets a new handle.
    const auto old = handle;
    image = DrawAround(renderer, [&]() {
        drawSprite(old, kLeft);
    }, [&]() {
        renderer.store.Delete(renderer.state, {kName});
        UploadColor(renderer, kName, kYellow);
        handle = Register(renderer, kName, sprite);
        Check(handle.serial != old.serial, label + ": a reused name gets a new handle");
        const auto stale = SpriteTile(renderer, old, kRight);
        Check(renderer.Effects().DrawMapTexture(stale, renderer.Raster()) == CSE_RADAR_INVALID_TEXTURE,
            label + ": the old handle is invalid at once");
    }, [&]() {
        drawSprite(handle, kRight);
    });
    CheckHalves(image, kGreen, kYellow, label + ": reusing a name leaves the queued draw alone");

    // Deleting drops the last reference outside the queue.
    image = DrawAround(renderer, [&]() {
        drawSprite(handle, kWhole);
    }, [&]() {
        renderer.store.Delete(renderer.state, {kName});
        renderer.Effects().BeginSmokedFrame();
    }, []() {});
    CheckHalves(image, kYellow, kYellow, label + ": a deleted texture is still drawn");
    Check(renderer.store.StorageBytes() == 0, label + ": finished work holds no texture storage");
    Check(probe.liveTextures == live, label + ": the GPU copy of a deleted texture is released");

    // An indexed texture changes with its palette alone.
    const auto usePalette = [](const Color& color) {
        auto palette = std::make_shared<SharedPalette>();
        std::copy(color.begin(), color.end(), palette->begin());
        currentPalette = std::move(palette);
    };
    TextureUpload indexed;
    indexed.width = kTextureSide;
    indexed.height = kTextureSide;
    indexed.internal = InternalFormat::ColorIndex8;
    indexed.format = PixelFormat::ColorIndex;
    indexed.bytes.assign(kTexels, 0);
    usePalette(kRed);
    UploadImage(renderer, kIndexed, indexed);
    const auto indexedHandle = renderer.Effects().RegisterTexture(kIndexed, sprite, renderer.store.Find(kIndexed),
        currentPalette);
    image = DrawAround(renderer, [&]() {
        drawSprite(indexedHandle, kLeft);
    }, [&]() {
        usePalette(kGreen);
    }, [&]() {
        drawSprite(indexedHandle, kRight);
    });
    CheckHalves(image, kRed, kGreen, label + ": a new palette leaves the queued draw alone");
    renderer.store.Delete(renderer.state, {kIndexed});
    currentPalette.reset();

    // The baked shadow in a glyph atlas is its red channel.
    UploadColor(renderer, kAtlas, kWhite);
    const auto atlas = Register(renderer, kAtlas, RadarRendererGpu::TextureRole::Glyph);
    const auto drawGlyph = [&](const cse::ui::BackdropRect& area) {
        const auto quad = PrimitiveQuad(area, CSE_RADAR_PRIMITIVE_GLYPH, kRed, 1);
        Check(DrawQuad(renderer, quad, atlas) == CSE_RADAR_OK, label + ": draw a glyph");
    };
    image = DrawAround(renderer, [&]() {
        drawGlyph(kLeft);
    }, [&]() {
        UploadColor(renderer, kAtlas, kBlack);
    }, [&]() {
        drawGlyph(kRight);
    });
    CheckHalves(image, kRed, kBlack, label + ": a new atlas leaves the queued glyph alone");
    renderer.store.Delete(renderer.state, {kAtlas});
    renderer.Effects().BeginSmokedFrame();
    renderer.Drain();
    Check(probe.liveTextures == live, label + ": every replaced GPU copy is released");

    // Scene segments hold their textures too.
    const auto submitTextured = [&](const cse::ui::BackdropRect& area) {
        auto frame = EmptyFrame(renderer);
        AddQuad(frame, area, kWhite, kWhite, renderer.store.Find(kName));
        renderer.Submit(std::move(frame));
    };
    UploadColor(renderer, kName, kRed);
    image = DrawAround(renderer, [&]() {
        submitTextured(kLeft);
    }, [&]() {
        renderer.store.Delete(renderer.state, {kName});
        UploadColor(renderer, kName, kGreen);
    }, [&]() {
        submitTextured(kRight);
    });
    CheckHalves(image, kRed, kGreen, label + ": a reused name leaves the queued segment alone");
}

void MapImages(Mode mode) {
    constexpr unsigned kCycles = 12;
    constexpr std::uint32_t kBase = 21;
    constexpr std::array<Color, 4> kColors{{kRed, kGreen, kYellow, kWhite}};
    const auto label = Name(mode);
    Renderer renderer(mode, kSide, kSide, kSingleSample);
    renderer.Submit(ClearFrame(renderer, kBlack));
    CseRadarTexture kept{};
    Check(BuildSquare(renderer, kYellow, {}, kept) == CSE_RADAR_OK, label + ": build the image that stays");
    renderer.Drain();
    const auto live = probe.liveTextures;
    CseRadarTexture previous = kept;
    std::vector<std::shared_ptr<const Image>> captures;
    for (unsigned cycle = 0; cycle < kCycles; ++cycle) {
        const auto cycleLabel = label + ", cycle " + std::to_string(cycle);
        renderer.Hold();
        renderer.Submit(ClearFrame(renderer, kBlue));
        UploadColor(renderer, kBase, kColors[cycle % kColors.size()]);
        const auto base = Register(renderer, kBase, RadarRendererGpu::TextureRole::World);
        CseRadarTexture image{};
        Check(BuildSquare(renderer, kWhite, base, image) == CSE_RADAR_OK, cycleLabel + ": build an image");
        Check(image.serial > previous.serial, cycleLabel + ": a serial is never used twice");
        previous = image;
        // The build has used the texture, so a change must not reach the image.
        UploadColor(renderer, kBase, kBlack);
        const auto tile = ImageTile(renderer, image, kLeft);
        auto& effects = renderer.Effects();
        Check(effects.DrawMapTexture(tile, renderer.Raster()) == CSE_RADAR_OK, cycleLabel + ": draw the image");
        Check(effects.ReleaseImage(image) == CSE_RADAR_OK, cycleLabel + ": release the image after its draw");
        Check(effects.DrawMapTexture(tile, renderer.Raster()) == CSE_RADAR_INVALID_TEXTURE &&
            effects.ReleaseImage(image) == CSE_RADAR_INVALID_TEXTURE, cycleLabel + ": the released handle is invalid");
        Check(effects.DrawMapTexture(ImageTile(renderer, kept, kRight), renderer.Raster()) == CSE_RADAR_OK,
            cycleLabel + ": draw the image that stays");
        renderer.store.Delete(renderer.state, {kBase});
        effects.BeginSmokedFrame();
        captures.push_back(renderer.Capture());
        renderer.EndFrame();
    }
    renderer.Drain();
    for (std::size_t cycle = 0; cycle < captures.size(); ++cycle) {
        CheckHalves(*captures[cycle], kColors[cycle % kColors.size()], kYellow,
            label + ": image of cycle " + std::to_string(cycle));
    }
    Check(probe.liveTextures == live, label + ": rebuilt images leave no GPU texture behind");
    Check(renderer.Effects().ReleaseImage(kept) == CSE_RADAR_OK, label + ": release the image that stayed");
    renderer.Drain();
    Check(probe.liveTextures == live - 1, label + ": a released image is one GPU texture");
}

// The colors around a panel that covers the left half. Darkness 0.5 halves the captured color.
constexpr Color kHalfRed{{128, 0, 0}};
constexpr Color kHalfGreen{{0, 128, 0}};

Recording RecordSmoked(Mode mode) {
    constexpr int kSmall = 48;
    constexpr int kLarge = 80;
    const auto label = Name(mode) + " smoked";
    Renderer renderer(mode, kSide, kSide, kSingleSample);
    auto& effects = renderer.Effects();
    Recording recording;
    std::vector<std::shared_ptr<const Image>> captures;
    const auto expect = [&](bool actual, bool expected, const std::string& message) {
        Check(actual == expected, label + ": " + message + (expected ? " succeeds" : " is refused"));
        recording.results.push_back(actual);
    };
    const auto begin = [&](const Color& color) {
        renderer.Hold();
        effects.BeginSmokedFrame();
        renderer.Submit(ClearFrame(renderer, color));
    };
    const auto end = [&]() {
        captures.push_back(renderer.Capture());
        renderer.EndFrame();
    };
    const auto capture = [&]() {
        return effects.CaptureSmoked(0, 0, renderer.Width(), renderer.Height());
    };

    begin(kRed);
    expect(effects.SmokedCaptureRequested(), false, "a request before any panel");
    expect(capture(), false, "a capture that no panel requested");
    expect(DrawPanel(renderer, kLeft, false), false, "a panel before the first capture");
    expect(effects.SmokedCaptureRequested(), true, "the request of that panel");
    end();

    // A capture shows the scene of its own moment, not what is drawn afterwards.
    begin(kRed);
    expect(capture(), true, "the requested capture");
    expect(effects.SmokedCaptureRequested(), false, "a request right after a capture");
    renderer.Submit(ClearFrame(renderer, kBlue));
    expect(DrawPanel(renderer, kLeft, false), true, "a panel after the capture");
    const cse::ui::BackdropRect outside{kSide, 0, kHalf, kHalf};
    expect(DrawPanel(renderer, outside, false), true, "a panel outside the screen");
    expect(DrawPanel(renderer, {0, 0, 0, kHalf}, false), false, "an empty panel");
    end();

    begin(kGreen);
    expect(DrawPanel(renderer, kLeft, false), false, "a panel before this frame's capture");
    expect(effects.CaptureSmoked(1, 0, renderer.Width(), renderer.Height()), false, "a capture outside the scene");
    expect(effects.SmokedCaptureRequested(), false, "a request after the refused capture");
    expect(DrawPanel(renderer, kLeft, false), false, "a panel after the refused capture");
    expect(effects.CaptureSmoked(0, 0, 0, kSide), false, "an empty capture");
    expect(DrawPanel(renderer, kLeft, false), false, "a panel after the empty capture");
    end();

    // Resizing invalidates the capture that is still queued for the old size.
    for (const int side : {kSmall, kLarge}) {
        const auto size = std::to_string(side);
        begin(kRed);
        expect(capture(), true, "the capture before the size " + size);
        expect(DrawPanel(renderer, kLeft, false), true, "a panel before the size " + size);
        const int oldSide = renderer.Width();
        renderer.Resize(side, side);
        renderer.Submit(ClearFrame(renderer, kGreen));
        expect(DrawPanel(renderer, kLeft, false), false, "a panel with a capture of the old size at " + size);
        expect(effects.CaptureSmoked(0, 0, oldSide, oldSide), oldSide < side, "a capture of the old area at " + size);
        end();
        begin(kGreen);
        expect(DrawPanel(renderer, kLeft, false), false, "a panel before the capture at " + size);
        expect(capture(), true, "the capture at " + size);
        renderer.Submit(ClearFrame(renderer, kBlue));
        expect(DrawPanel(renderer, kLeft, false), true, "a panel at " + size);
        end();
        CheckColor(renderer.Read(), kLeftX, kLeftX, kHalfGreen, label + ": the panel shows the scene at " + size);
        // The next size starts with a request, as every frame with panels does.
        expect(effects.SmokedCaptureRequested(), true, "the request at " + size);
    }
    renderer.Drain();
    for (const auto& image : captures) {
        recording.frames.push_back(*image);
    }
    CheckHalves(recording.frames[0], kRed, kRed, label + ": no panel without a capture");
    CheckHalves(recording.frames[1], kHalfRed, kBlue, label + ": the panel shows the captured scene");
    CheckHalves(recording.frames[2], kGreen, kGreen, label + ": refused panels draw nothing");
    CheckColor(recording.frames[3], kLeftX, kLeftX, kGreen, label + ": no panel right after a resize");
    return recording;
}

void Smoked() {
    const auto expected = RecordSmoked(Mode::Inline);
    for (const Mode mode : {Mode::Threaded, Mode::Held}) {
        const auto recording = RecordSmoked(mode);
        Check(recording.results == expected.results, Name(mode) + ": panels return what they return inline");
        Check(recording.frames == expected.frames, Name(mode) + ": panels look as they do inline");
    }
}

// The main menu paints its picture after the frame's capture of an empty scene. Its panels must show the picture.
Recording RecordRecapture(Mode mode, unsigned samples) {
    const auto label = Name(mode) + " recapture with " + std::to_string(samples) + " samples";
    Renderer renderer(mode, kSide, kSide, samples);
    auto& effects = renderer.Effects();
    Recording recording;
    std::vector<std::shared_ptr<const Image>> captures;
    const auto expect = [&](bool actual, bool expected, const std::string& message) {
        Check(actual == expected, label + ": " + message + (expected ? " succeeds" : " is refused"));
        recording.results.push_back(actual);
    };
    const auto begin = [&]() {
        renderer.Hold();
        effects.BeginSmokedFrame();
        renderer.Submit(ClearFrame(renderer, kBlack));
    };
    const auto end = [&]() {
        captures.push_back(renderer.Capture());
        renderer.EndFrame();
    };
    const auto capture = [&]() {
        return effects.CaptureSmoked(0, 0, kSide, kSide);
    };
    const auto recapture = [&]() {
        return effects.RecaptureSmoked(0, 0, kSide, kSide);
    };
    // Drawn over the scene, not cleared, as the menu's picture is.
    const auto paint = [&](const Color& color) {
        auto picture = EmptyFrame(renderer);
        AddQuad(picture, kWhole, color, color);
        renderer.Submit(std::move(picture));
    };

    begin();
    expect(capture(), false, "a capture that no panel requested");
    paint(kRed);
    expect(effects.SmokedRecaptureRequested(), false, "a second request before any panel");
    expect(recapture(), false, "a recapture that no panel requested");
    expect(DrawPanel(renderer, kLeft, false), false, "a panel without a capture");
    expect(recapture(), false, "a recapture in the frame of the first panel");
    expect(effects.SmokedCaptureRequested(), true, "the request of that panel");
    end();

    begin();
    expect(capture(), true, "the capture of the empty scene");
    paint(kRed);
    expect(effects.SmokedRecaptureRequested(), true, "the request after that capture");
    expect(recapture(), true, "the recapture of the picture");
    expect(effects.SmokedCaptureRequested(), false, "a request for the next frame before its panels");
    paint(kBlue);
    expect(DrawPanel(renderer, kLeft, false), true, "a panel after the recapture");
    end();

    // A panel between the captures shows the first one, and its request stays for the next frame.
    begin();
    expect(capture(), true, "the capture before the first panel");
    expect(DrawPanel(renderer, kLeft, false), true, "a panel before the picture");
    captures.push_back(renderer.Capture());
    paint(kGreen);
    expect(recapture(), true, "the recapture after the first panel");
    expect(effects.SmokedCaptureRequested(), true, "the request of the first panel");
    paint(kBlue);
    expect(DrawPanel(renderer, kLeft, false), true, "a panel after the picture");
    end();

    // Without a capture before it, the recapture answers the request itself.
    begin();
    paint(kRed);
    expect(recapture(), true, "a recapture alone");
    expect(effects.SmokedCaptureRequested(), false, "a request after the recapture alone");
    end();

    begin();
    expect(capture(), false, "a capture after a frame without panels");
    expect(recapture(), false, "a recapture after a frame without panels");
    end();
    renderer.Drain();
    for (const auto& image : captures) {
        recording.frames.push_back(*image);
    }
    CheckHalves(recording.frames[0], kRed, kRed, label + ": no panel without a capture");
    CheckHalves(recording.frames[1], kHalfRed, kBlue, label + ": the panel shows the picture");
    CheckHalves(recording.frames[2], kBlack, kBlack, label + ": a panel before the picture shows the empty scene");
    CheckHalves(recording.frames[3], kHalfGreen, kBlue, label + ": a panel after the picture shows it");
    return recording;
}

void Recapture() {
    for (const unsigned samples : {kSingleSample, kMultisample}) {
        const auto expected = RecordRecapture(Mode::Inline, samples);
        for (const Mode mode : {Mode::Threaded, Mode::Held}) {
            const auto recording = RecordRecapture(mode, samples);
            Check(recording.results == expected.results, Name(mode) + ": recaptures return what they return inline");
            Check(recording.frames == expected.frames, Name(mode) + ": recaptures look as they do inline");
        }
    }
}

// Two windows as the engine paints them: each captures the surfaces beneath it before it draws its glass.
class Windows {
public:
    explicit Windows(Renderer& renderer) : renderer_(renderer) {}

    // Returns the number of surfaces that were captured for this one.
    std::size_t Begin(const cse::ui::BackdropRect& bounds) {
        const auto beneath = surfaces_.TakeBeneath(bounds);
        if (beneath.count) {
            Check(renderer_.Effects().CaptureSmokedSurfaces(beneath.rects.data(), beneath.count, renderer_.Width(),
                renderer_.Height()), "windows: capture what lies beneath");
        }
        surfaces_.Add(bounds);
        return beneath.count;
    }

private:
    Renderer& renderer_;
    cse::ui::UncapturedSurfaces surfaces_;
};

// A window over another one blurs that window, and everywhere else the scene from before the menu dimmed the screen.
// The scene has hard edges, so that a second blur of it would show.
std::vector<Image> RecordWindows(Mode mode, unsigned samples, int width, int height) {
    constexpr cse::ui::BackdropRect kLower{40, 40, 120, 100};
    constexpr cse::ui::BackdropRect kUpper{80, 30, 150, 130};
    constexpr cse::ui::BackdropRect kEarly{44, 44, 30, 30};
    constexpr cse::ui::BackdropRect kApart{2, 2, 30, 30};
    // Farther from the lower window than the blur reaches.
    constexpr int kOutsideX = 180;
    constexpr int kOverlapX = 100;
    constexpr int kOverlapY = 90;
    const auto label = Name(mode) + " windows on " + std::to_string(width) + " with " + std::to_string(samples) +
        " samples";
    const cse::ui::BackdropRect screen{0, 0, width, height};
    Renderer renderer(mode, width, height, samples);
    auto& effects = renderer.Effects();
    std::vector<std::shared_ptr<const Image>> captures;
    const auto fill = [&](const cse::ui::BackdropRect& area, const Color& color) {
        auto frame = EmptyFrame(renderer);
        AddQuad(frame, area, color, color);
        renderer.Submit(std::move(frame));
    };
    const auto begin = [&]() {
        renderer.Hold();
        effects.BeginSmokedFrame();
        renderer.Submit(ClearFrame(renderer, kRed));
        fill({20, 10, 41, 150}, kWhite);
        fill({187, 0, 11, height}, kBlue);
        fill({170, 77, 60, 9}, kYellow);
        Check(effects.CaptureSmoked(0, 0, width, height), label + ": capture the scene");
    };
    const auto end = [&]() {
        captures.push_back(renderer.Capture());
        renderer.EndFrame();
    };
    const auto draw = [&](const cse::ui::BackdropRect& panel, bool liquid = false) {
        Check(DrawPanel(renderer, panel, liquid), label + ": draw a window");
    };
    renderer.Submit(ClearFrame(renderer, kBlack));
    Check(!DrawPanel(renderer, screen, false), label + ": request a capture");
    Check(!effects.CaptureSmokedSurfaces(&kLower, 1, width, height), label + ": surfaces need a capture to add to");

    begin();
    draw(kEarly);
    draw(kUpper);
    end();

    begin();
    fill(screen, kBlack);
    Windows windows(renderer);
    Check(windows.Begin(kLower) == 0, label + ": nothing beneath the first window");
    fill(kLower, kGreen);
    draw(kEarly);
    Check(windows.Begin(kUpper) == 1, label + ": the lower window is captured");
    draw(kUpper);
    end();

    // Surfaces that nothing overlaps, or that lie off the screen, cost no GPU work.
    begin();
    fill(screen, kBlack);
    Windows apart(renderer);
    apart.Begin(kLower);
    renderer.Drain();
    const auto passes = probe.passes;
    const cse::ui::BackdropRect outside{width, 0, kSide, kSide};
    Check(apart.Begin(kApart) == 0, label + ": windows side by side capture nothing");
    Check(effects.CaptureSmokedSurfaces(&outside, 1, width, height) &&
        effects.CaptureSmokedSurfaces(&kLower, 0, width, height), label + ": nothing to capture is no failure");
    renderer.Drain();
    Check(probe.passes == passes, label + ": no overlap means no GPU work");
    draw(kUpper);
    end();

    // A plain saturated color keeps its look when it is smoothed and gains contrast, so a surface that reaches past the
    // screen, where its edge does not show, is the same as capturing the screen again, in both blur levels.
    const cse::ui::BackdropRect beyond{-kSide, -kSide, width + 2 * kSide, height + 2 * kSide};
    for (const bool surface : {false, true}) {
        begin();
        fill(screen, kGreen);
        Check(surface ? effects.CaptureSmokedSurfaces(&beyond, 1, width, height) :
            effects.RecaptureSmoked(0, 0, width, height), label + ": capture the painted screen");
        draw(screen, true);
        end();
    }
    constexpr std::array<float, 3> kGrays{{cse::ui::CoveredPivot, 0.4f, 0.15f}};
    for (const float gray : kGrays) {
        const auto level = static_cast<unsigned char>(std::lround(gray * 255.0f));
        begin();
        fill(kLower, {level, level, level});
        Check(effects.CaptureSmokedSurfaces(&kLower, 1, width, height), label + ": capture a gray window");
        draw(kUpper);
        end();
    }
    // Lines of one pixel, wherever they fall in a blur texel, become an even gray.
    constexpr int kLineDistance = 4;
    for (int shift = 0; shift < kLineDistance; ++shift) {
        begin();
        fill(kLower, kBlack);
        for (int x = kLower.x + shift; x < kLower.x + kLower.width; x += kLineDistance) {
            fill({x, kLower.y, 1, kLower.height}, kWhite);
        }
        Check(effects.CaptureSmokedSurfaces(&kLower, 1, width, height), label + ": capture a window with lines");
        draw(kUpper);
        end();
    }
    renderer.Drain();
    std::vector<Image> frames;
    for (const auto& capture : captures) {
        frames.push_back(*capture);
    }
    const auto& reference = frames[0];
    const auto& overlapping = frames[1];
    for (int y = kUpper.y; y < kUpper.y + kUpper.height; ++y) {
        for (int x = kOutsideX; x < kUpper.x + kUpper.width; ++x) {
            Check(overlapping.At(x, y) == reference.At(x, y),
                label + ": beside the lower window the glass shows the undimmed scene, blurred once");
        }
    }
    const int earlyX = kEarly.x + kEarly.width / 2;
    const int earlyY = kEarly.y + kEarly.height / 2;
    Check(overlapping.At(earlyX, earlyY) == reference.At(earlyX, earlyY) &&
        reference.At(earlyX, earlyY) != kHalfGreen, label + ": a panel from before the capture keeps its look");
    CheckColor(overlapping, kOverlapX, kOverlapY, kHalfGreen, label + ": the upper window shows the lower one");
    constexpr int kEdgeX = 157;
    constexpr int kVisibleEdge = 20;
    Check(overlapping.At(kEdgeX, kOverlapY)[0] > overlapping.At(kOverlapX, kOverlapY)[0] + kVisibleEdge,
        label + ": the lower window shows its edge");
    for (std::size_t index = 0; index < kGrays.size(); ++index) {
        const float raised = cse::ui::CoveredPivot +
            (kGrays[index] - cse::ui::CoveredPivot) * cse::ui::CoveredContrast;
        const int level = frames[5 + index].At(kOverlapX, kOverlapY)[0];
        // The contrast multiplies the rounding of the filter passes.
        constexpr int kTolerance = 3;
        Check(std::abs(level - static_cast<int>(std::lround(raised * 255.0f / 2.0f))) <= kTolerance,
            label + ": the contents of the lower window gain contrast, not " + std::to_string(level));
    }
    for (int shift = 0; shift < kLineDistance; ++shift) {
        constexpr int kTolerance = 6;
        constexpr int kLineLevel = static_cast<int>((cse::ui::CoveredPivot +
            (1.0f / kLineDistance - cse::ui::CoveredPivot) * cse::ui::CoveredContrast) * 255.0f / 2.0f);
        const auto& lines = frames[5 + kGrays.size() + static_cast<std::size_t>(shift)];
        for (int x = kOverlapX; x < kOverlapX + 2 * kLineDistance; ++x) {
            Check(std::abs(lines.At(x, kOverlapY)[0] - kLineLevel) <= kTolerance,
                label + ": thin lines blur evenly, not " + std::to_string(lines.At(x, kOverlapY)[0]));
        }
    }
    CheckColor(frames[2], kOverlapX, kOverlapY, reference.At(kOverlapX, kOverlapY),
        label + ": the image without overlap stays the captured one");
    Check(frames[3] == frames[4], label + ": a surface as large as the screen matches a capture of it");
    return frames;
}

void OverlappingWindows() {
    // Blur texels are 4 pixels wide. The second size is no multiple of that.
    constexpr std::array<std::array<int, 2>, 2> kSizes{{{{256, 192}}, {{250, 190}}}};
    for (const auto& size : kSizes) {
        for (const unsigned samples : {kSingleSample, kMultisample}) {
            const auto expected = RecordWindows(Mode::Inline, samples, size[0], size[1]);
            for (const Mode mode : {Mode::Threaded, Mode::Held}) {
                Check(RecordWindows(mode, samples, size[0], size[1]) == expected,
                    Name(mode) + ": overlapping windows look as they do inline");
            }
        }
    }
}

// Runs a call whose GPU work fails once, and then twice more. Inline the call itself reports the failure. On a render
// thread the next call does, and the one after it succeeds. Each call starts from a blue scene.
template<typename Result, typename Call>
void FailOnce(Renderer& renderer, const std::string& name, unsigned& untilFailure, Call call, Result success,
    Result failure, bool reportingCallDraws) {
    const std::string label = std::string(renderer.Threaded() ? "threaded " : "inline ") + name;
    const auto run = [&](const std::string& moment, bool failed, bool drawn) {
        renderer.Submit(ClearFrame(renderer, kBlue));
        Check(call() == (failed ? failure : success), label + ": " + moment + (failed ? " reports" : " succeeds"));
        const auto image = renderer.Read();
        Check((image.At(kLeftX, kMiddle) != kBlue) == drawn, label + ": " + moment + (drawn ? " draws" : " is blank"));
    };
    renderer.Drain();
    const auto failures = probe.failures;
    untilFailure = 1;
    run("the call that fails", !renderer.Threaded(), false);
    Check(probe.failures == failures + 1, label + ": the injected failure was used");
    Check((probe.failedThread == std::this_thread::get_id()) != renderer.Threaded(),
        label + ": the failure happened on the right thread");
    run("the next call", renderer.Threaded(), !renderer.Threaded() || reportingCallDraws);
    run("the call after it", false, true);
}

void DrawFailures(Renderer& renderer) {
    constexpr std::uint32_t kSprite = 31;
    constexpr std::uint32_t kAtlas = 32;
    constexpr CseRadarResult kOk = CSE_RADAR_OK;
    constexpr CseRadarResult kNoMemory = CSE_RADAR_OUT_OF_MEMORY;
    constexpr CseRadarResult kLost = CSE_RADAR_DEVICE_LOST;
    auto& textures = probe.texturesUntilFailure;
    // Before any other effect, so the ring has to create the renderer's white texture.
    FailOnce(renderer, "ring", textures, [&]() {
        return DrawRing(renderer, kHalf, kRed);
    }, kOk, kNoMemory, true);
    UploadColor(renderer, kSprite, kRed);
    const auto sprite = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
    FailOnce(renderer, "sprite", textures, [&]() {
        return renderer.Effects().DrawMapTexture(SpriteTile(renderer, sprite, kWhole), renderer.Raster());
    }, kOk, kNoMemory, true);
    UploadColor(renderer, kAtlas, kWhite);
    const auto atlas = Register(renderer, kAtlas, RadarRendererGpu::TextureRole::Glyph);
    FailOnce(renderer, "glyph", textures, [&]() {
        return DrawQuad(renderer, PrimitiveQuad(kWhole, CSE_RADAR_PRIMITIVE_GLYPH, kRed, 1), atlas);
    }, kOk, kNoMemory, true);
    FailOnce(renderer, "backdrop", textures, [&]() {
        return DrawBackdrop(renderer, 0, 0, kSide);
    }, kOk, kLost, true);
    // The recording thread sees this error itself, so the call reports it in both modes.
    auto outside = renderer.Raster();
    outside.viewport[0] = kHalf;
    Check(DrawBackdrop(renderer, 0, 0, kSide, outside) == kLost, "a backdrop outside the scene reports itself");
    Check(DrawBackdrop(renderer, 0, 0, kSide) == kOk, "a refused backdrop is reported once");
    // Unlike the draws above, the night vision call that reports a failure does not draw.
    FailOnce(renderer, "night vision", textures, [&]() {
        return DrawNightVision(renderer);
    }, true, false, false);
}

// On a render thread a panel's failure shows only later. It counts for all panels until a whole frame of them has been
// drawn, so that a panel which fails every time is not hidden by another one that works.
void PanelFailures(Renderer& renderer) {
    auto& effects = renderer.Effects();
    // A size that is not retained yet needs a vertex buffer, whose allocation can fail.
    const auto drawFrame = [&](int newWidth, bool expected, const std::string& step) {
        renderer.Submit(ClearFrame(renderer, kRed));
        Check(effects.CaptureSmoked(0, 0, kSide, kSide), "panels: capture for " + step);
        renderer.Drain();
        const bool first = DrawPanel(renderer, {0, 0, newWidth, kSide}, false);
        renderer.Drain();
        Check(first == expected, "panels: the first panel of " + step);
        const bool second = DrawPanel(renderer, kRight, false);
        renderer.Drain();
        return second;
    };
    const auto failures = probe.failures;
    Check(drawFrame(kHalf, true, "a frame that works"), "panels: nothing failed yet");
    probe.buffersUntilFailure = 1;
    Check(!drawFrame(kHalf + 1, true, "the first frame that fails"), "panels: the next panel reports the failure");
    probe.buffersUntilFailure = 1;
    Check(!drawFrame(kHalf + 1, false, "the second frame that fails"), "panels: the failure lasts for the frame");
    Check(probe.failures == failures + 2, "panels: both frames used the injected failure");
    Check(!drawFrame(kHalf + 1, false, "a frame after the failures"), "panels: the frame before had failed");
    Check(drawFrame(kHalf + 1, true, "the frame after one that works"), "panels: every panel recovers");
}

// A repeated capture must neither hide the panel failures of the frame before nor end their count early.
void RecaptureFailures(Renderer& renderer) {
    auto& effects = renderer.Effects();
    int newWidth = kHalf + 1;
    bool surfaces = false;
    const auto drawFrame = [&](bool failPanel, bool failRecapture, bool expected, const std::string& step) {
        effects.BeginSmokedFrame();
        renderer.Submit(ClearFrame(renderer, kBlack));
        Check(effects.CaptureSmoked(0, 0, kSide, kSide), "recapture: first capture for " + step);
        renderer.Drain();
        probe.passesUntilFailure = failRecapture ? 1 : 0;
        Check(surfaces ? effects.CaptureSmokedSurfaces(&kLeft, 1, kSide, kSide) :
            effects.RecaptureSmoked(0, 0, kSide, kSide), "recapture: second capture for " + step);
        renderer.Drain();
        if (failPanel) {
            // A size that is not retained yet needs a vertex buffer.
            ++newWidth;
            probe.buffersUntilFailure = 1;
        }
        Check(DrawPanel(renderer, {0, 0, newWidth, kSide}, false) == expected, "recapture: the panel of " + step);
        renderer.Drain();
    };
    const auto failures = probe.failures;
    for (const bool parts : {false, true}) {
        surfaces = parts;
        const std::string kind = parts ? " with surfaces" : "";
        drawFrame(false, false, true, "a frame that works" + kind);
        drawFrame(true, false, true, "a frame whose panel fails" + kind);
        drawFrame(false, false, false, "the frame that reports the panel" + kind);
        drawFrame(false, false, true, "the frame after one that works" + kind);
        drawFrame(false, true, false, "a frame whose second capture fails" + kind);
        drawFrame(false, false, false, "the frame that reports the second capture" + kind);
        drawFrame(false, false, true, "the frame after the recovery" + kind);
    }
    Check(probe.failures == failures + 4, "recapture: every injected failure was used");
}

void SmokedFailures(Renderer& renderer) {
    const std::string label = renderer.Threaded() ? "threaded smoked" : "inline smoked";
    auto& effects = renderer.Effects();
    renderer.Submit(ClearFrame(renderer, kRed));
    Check(!DrawPanel(renderer, kLeft, false), label + ": request a capture");
    renderer.Drain();
    probe.texturesUntilFailure = 1;
    const auto failures = probe.failures;
    Check(effects.CaptureSmoked(0, 0, kSide, kSide) == renderer.Threaded(), label + ": capture without memory");
    renderer.Drain();
    Check(probe.failures == failures + 1, label + ": the capture used the injected failure");
    renderer.Submit(ClearFrame(renderer, kBlue));
    Check(!DrawPanel(renderer, kLeft, false), label + ": the next panel reports the failed capture");
    CheckHalves(renderer.Read(), kBlue, kBlue, label + ": no panel shows a failed capture");
    Check(effects.SmokedCaptureRequested(), label + ": the next frame captures again");
    renderer.Submit(ClearFrame(renderer, kRed));
    Check(effects.CaptureSmoked(0, 0, kSide, kSide), label + ": capture again");
    renderer.Drain();
    renderer.Submit(ClearFrame(renderer, kBlue));
    Check(DrawPanel(renderer, kLeft, false), label + ": a panel after the failure");
    CheckHalves(renderer.Read(), kHalfRed, kBlue, label + ": the panel recovers");
    // This capture fails after the last one of the same size succeeded, so an older picture is there to be shown.
    renderer.Submit(ClearFrame(renderer, kGreen));
    renderer.Drain();
    probe.passesUntilFailure = 1;
    Check(effects.CaptureSmoked(0, 0, kSide, kSide) == renderer.Threaded(), label + ": capture without a pass");
    renderer.Drain();
    Check(probe.failures == failures + 2, label + ": the repeated capture used the injected failure");
    renderer.Submit(ClearFrame(renderer, kBlue));
    Check(!DrawPanel(renderer, kLeft, false), label + ": the next panel reports the failed repetition");
    CheckHalves(renderer.Read(), kBlue, kBlue, label + ": no panel shows an older capture");
    renderer.Submit(ClearFrame(renderer, kGreen));
    Check(effects.CaptureSmoked(0, 0, kSide, kSide), label + ": capture after the failed repetition");
    renderer.Drain();
    renderer.Submit(ClearFrame(renderer, kBlue));
    Check(DrawPanel(renderer, kLeft, false), label + ": a panel after the failed repetition");
    CheckHalves(renderer.Read(), kHalfGreen, kBlue, label + ": the panel recovers again");
    if (renderer.Threaded()) {
        PanelFailures(renderer);
        RecaptureFailures(renderer);
        return;
    }
    // A panel of a new size needs a vertex buffer.
    FailOnce(renderer, "panel", probe.buffersUntilFailure, [&]() {
        return DrawPanel(renderer, {0, 0, kHalf + 1, kSide}, false);
    }, true, false, true);
}

void MapFailures(Renderer& renderer) {
    const std::string label = renderer.Threaded() ? "threaded map" : "inline map";
    // The colors before and after the tone pass, and the depth.
    constexpr unsigned kMapTargets = 3;
    CseRadarTexture image{};
    // The first build also creates what later ones share.
    Check(BuildSquare(renderer, kGreen, {}, image) == CSE_RADAR_OK &&
        renderer.Effects().ReleaseImage(image) == CSE_RADAR_OK, label + ": build before the failures");
    renderer.Drain();
    const auto live = probe.liveTextures;
    const auto failBuild = [&](unsigned& untilFailure, unsigned allocation) {
        const auto failures = probe.failures;
        untilFailure = allocation;
        Check(BuildSquare(renderer, kGreen, {}, image) == CSE_RADAR_OUT_OF_MEMORY,
            label + ": the failing build itself reports the failure");
        Check(probe.failures == failures + 1, label + ": the build used the injected failure");
        Check(image.serial == 0 && image.rendererEpoch == 0, label + ": a failed build returns no image");
        renderer.Drain();
        Check(probe.liveTextures == live, label + ": a failed build leaves no GPU texture behind");
    };
    for (unsigned target = 1; target <= kMapTargets; ++target) {
        failBuild(probe.texturesUntilFailure, target);
    }
    failBuild(probe.buffersUntilFailure, 1);
    Check(BuildSquare(renderer, kGreen, {}, image) == CSE_RADAR_OK, label + ": build after the failures");
    renderer.Submit(ClearFrame(renderer, kBlue));
    Check(renderer.Effects().DrawMapTexture(ImageTile(renderer, image, kWhole), renderer.Raster()) == CSE_RADAR_OK,
        label + ": draw after the failures");
    CheckHalves(renderer.Read(), kGreen, kGreen, label + ": the image recovers");
    Check(renderer.Effects().ReleaseImage(image) == CSE_RADAR_OK, label + ": release the image");
}

// Several draws of one frame can fail before a call can report anything.
void FirstFailureOfFrame() {
    constexpr std::uint32_t kSprite = 41;
    Renderer renderer(Mode::Held, kSide, kSide, kSingleSample);
    renderer.Submit(ClearFrame(renderer, kBlue));
    UploadColor(renderer, kSprite, kRed);
    const auto sprite = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
    const auto draw = [&]() {
        return renderer.Effects().DrawMapTexture(SpriteTile(renderer, sprite, kWhole), renderer.Raster());
    };
    renderer.Drain();
    probe.failEveryTexture = true;
    renderer.Hold();
    Check(draw() == CSE_RADAR_OK, "queue the first draw that fails");
    Check(DrawBackdrop(renderer, 0, 0, kSide) == CSE_RADAR_OK, "queue the second draw that fails");
    renderer.Drain();
    probe.failEveryTexture = false;
    Check(draw() == CSE_RADAR_OUT_OF_MEMORY, "the next call reports the first failure");
    renderer.Drain();
    Check(draw() == CSE_RADAR_OK, "a frame's failures are reported once");
    CheckHalves(renderer.Read(), kRed, kRed, "the draws recover");
}

// After a failure of the renderer the engine stops with an error. Until then the effects must not hang or claim images.
void RendererFailure() {
    Renderer renderer(Mode::Threaded, kSide, kSide, kSingleSample);
    renderer.Submit(ClearFrame(renderer, kBlue));
    const auto before = renderer.Read();
    const auto live = probe.liveTextures;
    renderer.thread.Fail("fixture failure");
    CseRadarTexture image{};
    Check(BuildSquare(renderer, kGreen, {}, image) == CSE_RADAR_DEVICE_LOST && image.serial == 0,
        "a build that the failure prevented reports a lost device");
    Check(DrawRing(renderer, kHalf, kRed) == CSE_RADAR_OK && DrawNightVision(renderer), "dropped draws are accepted");
    renderer.thread.Drain();
    Check(probe.liveTextures == live, "dropped work allocates nothing");
    // Stopping forgets the failure, so the same effects continue.
    renderer.thread.Stop();
    Check(renderer.thread.Start(), "start again");
    Check(renderer.Read() == before, "dropped draws leave the scene alone");
    Check(BuildSquare(renderer, kGreen, {}, image) == CSE_RADAR_OK, "build after the restart");
}

void Failures() {
    for (const Mode mode : {Mode::Inline, Mode::Threaded}) {
        Renderer renderer(mode, kSide, kSide, kSingleSample);
        DrawFailures(renderer);
        SmokedFailures(renderer);
        MapFailures(renderer);
    }
    FirstFailureOfFrame();
    RendererFailure();
}

// Queues work of every kind behind a closed gate, ends the effects while another thread opens the gate a little later,
// and checks that all of the work ran first.
void EndEffects(Renderer& renderer, const std::string& label, const std::function<void()>& end) {
    constexpr std::uint32_t kSprite = 51;
    // Only a defect needs the delay: it lets the end return before the work has run.
    constexpr std::chrono::milliseconds kDelay(50);
    UploadColor(renderer, kSprite, kRed);
    const auto sprite = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
    CseRadarTexture map{};
    Check(BuildSquare(renderer, kGreen, {}, map) == CSE_RADAR_OK, label + ": build an image");
    renderer.Drain();
    renderer.Hold();
    auto& effects = renderer.Effects();
    effects.BeginSmokedFrame();
    renderer.Submit(ClearFrame(renderer, kWhite));
    Check(DrawNightVision(renderer), label + ": queue night vision");
    DrawPanel(renderer, kLeft, true);
    Check(effects.CaptureSmoked(0, 0, kSide, kSide), label + ": queue a capture");
    Check(DrawPanel(renderer, kWhole, true), label + ": queue a panel");
    Check(DrawBackdrop(renderer, 0, 0, kSide) == CSE_RADAR_OK, label + ": queue a backdrop");
    Check(effects.DrawMapTexture(SpriteTile(renderer, sprite, kLeft), renderer.Raster()) == CSE_RADAR_OK,
        label + ": queue a sprite");
    Check(effects.DrawMapTexture(ImageTile(renderer, map, kRight), renderer.Raster()) == CSE_RADAR_OK,
        label + ": queue a map image");
    Check(effects.ReleaseImage(map) == CSE_RADAR_OK, label + ": queue the release of the map image");
    std::atomic<bool> finished{false};
    renderer.thread.Post([&finished]() {
        finished = true;
    });
    std::thread opener([gate = renderer.TakeGate(), kDelay]() {
        std::this_thread::sleep_for(kDelay);
        gate->Open();
    });
    end();
    Check(finished, label + ": queued work runs before the effects go");
    opener.join();
    CheckHalves(renderer.Read(), kRed, kGreen, label + ": the queued draws reach the scene");
}

void Teardown() {
    constexpr std::uint64_t kNextEpoch = kEpoch + 1;
    constexpr std::uint32_t kSprite = 61;
    Renderer renderer(Mode::Held, kSide, kSide, kSingleSample);
    renderer.Submit(ClearFrame(renderer, kBlack));
    renderer.Drain();
    const auto live = probe.liveTextures;

    // A new graphics generation replaces the effects.
    UploadColor(renderer, kSprite, kYellow);
    const auto old = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
    EndEffects(renderer, "new epoch", [&]() {
        renderer.Effects(kNextEpoch);
    });
    Check(probe.liveTextures == live, "new epoch: the old effects release their GPU textures");
    auto stale = SpriteTile(renderer, old, kWhole);
    auto& next = renderer.Effects(kNextEpoch);
    Check(next.DrawMapTexture(stale, renderer.Raster()) == CSE_RADAR_STALE_EPOCH, "new epoch: old draws are stale");
    stale.rendererEpoch = kNextEpoch;
    Check(next.DrawMapTexture(stale, renderer.Raster()) == CSE_RADAR_STALE_EPOCH, "new epoch: old handles are stale");
    auto tile = SpriteTile(renderer, next.RegisterTexture(kSprite, RadarRendererGpu::TextureRole::Sprite,
        renderer.store.Find(kSprite), nullptr), kWhole);
    tile.rendererEpoch = kNextEpoch;
    Check(next.DrawMapTexture(tile, renderer.Raster()) == CSE_RADAR_OK, "new epoch: the new effects draw");
    CheckHalves(renderer.Read(), kYellow, kYellow, "new epoch: the new effects reach the scene");

    // Shutdown takes the effects off the thread.
    EndEffects(renderer, "no thread", [&]() {
        renderer.session.SetEffectThread(nullptr);
    });
    Check(probe.liveTextures == live, "no thread: the effects release their GPU textures");
    renderer.Finish();
    Check(renderer.Threaded(), "no thread: the thread itself still runs");
    Check(DrawRing(renderer, kHalf, kRed) == CSE_RADAR_OK, "no thread: new effects draw at once");
    const auto failures = probe.failures;
    UploadColor(renderer, kSprite, kGreen);
    const auto inlineTile = SpriteTile(renderer, Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite),
        kWhole);
    probe.texturesUntilFailure = 1;
    Check(renderer.Effects().DrawMapTexture(inlineTile, renderer.Raster()) == CSE_RADAR_OUT_OF_MEMORY &&
        probe.failures == failures + 1 && probe.failedThread == std::this_thread::get_id(),
        "no thread: a call reports its own failure");
    std::string error;
    Check(renderer.session.Finish(error), "no thread: finish on the main thread: " + error);
}

// The same effects continue when the thread stops and starts, with the GPU copies they have.
void RestartedThread() {
    constexpr std::uint32_t kSprite = 71;
    Renderer renderer(Mode::Threaded, kSide, kSide, kSingleSample);
    UploadColor(renderer, kSprite, kRed);
    const auto sprite = Register(renderer, kSprite, RadarRendererGpu::TextureRole::Sprite);
    const auto draw = [&](const std::string& moment) {
        renderer.Submit(ClearFrame(renderer, kBlue));
        Check(renderer.Effects().DrawMapTexture(SpriteTile(renderer, sprite, kLeft), renderer.Raster()) ==
            CSE_RADAR_OK, moment + ": draw");
        CheckHalves(renderer.Read(), kRed, kBlue, moment + ": pixels");
        renderer.Finish();
    };
    draw("started thread");
    const auto live = probe.liveTextures;
    renderer.thread.Stop();
    draw("stopped thread");
    Check(renderer.thread.Start(), "start the thread again");
    draw("restarted thread");
    Check(probe.liveTextures == live, "one GPU copy serves both threads");
}

void RunCase(const std::string& name) {
    if (name == "sequence") {
        Sequence();
    } else if (name == "texture-versions") {
        for (const Mode mode : kModes) {
            TextureVersions(mode);
        }
    } else if (name == "map-images") {
        for (const Mode mode : kModes) {
            MapImages(mode);
        }
    } else if (name == "smoked") {
        Smoked();
        Recapture();
    } else if (name == "windows") {
        OverlappingWindows();
    } else if (name == "failures") {
        Failures();
    } else if (name == "teardown") {
        Teardown();
        RestartedThread();
    } else {
        Check(false, "unknown case " + name);
    }
}

}

extern "C" SDL_GPUTexture* SDL_CreateGPUTexture(SDL_GPUDevice* device, const SDL_GPUTextureCreateInfo* info) {
    if (probe.Fails(probe.texturesUntilFailure) || (probe.failEveryTexture && probe.RecordFailure())) {
        return nullptr;
    }
    auto* texture = Original<decltype(&SDL_CreateGPUTexture)>("SDL_CreateGPUTexture")(device, info);
    if (texture) {
        ++probe.liveTextures;
    }
    return texture;
}

extern "C" void SDL_ReleaseGPUTexture(SDL_GPUDevice* device, SDL_GPUTexture* texture) {
    Check(probe.liveTextures > 0, "no GPU texture is released twice");
    --probe.liveTextures;
    Original<decltype(&SDL_ReleaseGPUTexture)>("SDL_ReleaseGPUTexture")(device, texture);
}

extern "C" SDL_GPUBuffer* SDL_CreateGPUBuffer(SDL_GPUDevice* device, const SDL_GPUBufferCreateInfo* info) {
    if (probe.Fails(probe.buffersUntilFailure)) {
        return nullptr;
    }
    return Original<decltype(&SDL_CreateGPUBuffer)>("SDL_CreateGPUBuffer")(device, info);
}

extern "C" SDL_GPURenderPass* SDL_BeginGPURenderPass(SDL_GPUCommandBuffer* command,
    const SDL_GPUColorTargetInfo* colors, Uint32 count, const SDL_GPUDepthStencilTargetInfo* depth) {
    if (probe.Fails(probe.passesUntilFailure)) {
        return nullptr;
    }
    ++probe.passes;
    return Original<decltype(&SDL_BeginGPURenderPass)>("SDL_BeginGPURenderPass")(command, colors, count, depth);
}

int main(int argc, char** argv) {
    Check(argc == 2, "name one case");
    Check(SDL_Init(SDL_INIT_VIDEO), "initialize SDL");
    RunCase(argv[1]);
    SDL_Quit();
    std::cout << "effect thread " << argv[1] << " passed\n";
}
