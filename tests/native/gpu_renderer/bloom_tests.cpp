// Bloom as the renderer draws it, against the formulas in double precision (../bloom), and what the passes must not do:
// darken a pixel, let anything but the lamps of the world glow, touch pixels outside the view or leave half a picture.
#include "bloom_renderer.h"
#include "session_fixture.h"

#include "bloom_reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using cse::bloom::BloomFrame;
using cse::bloom::BloomRenderer;
using bloom_test::Picture;
using bloom_test::View;

namespace {

constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr std::size_t kChannels = Picture::kChannels;
constexpr std::size_t kColors = 3; // The last channel is alpha.
constexpr std::uint32_t kMultisample = 4;
// Of the pixels that change, 99.9 percent may miss by the first number of levels and none by more than the second.
constexpr double kUsualShare = 0.999;
constexpr int kUsualLimit = 1;
constexpr int kMostLevels = 2;
// The mean of all differences, with their signs, in levels. A glow that is a little too strong everywhere misses few
// pixels by a whole level.
constexpr double kMeanLimit = 0.05;

std::string error;

void Require(bool condition, const std::string& message) {
    if (!condition) {
        Fail(message);
    }
}

// Scenes --------------------------------------------------------------------------------------------------------------

using Color = std::array<float, 4>;

// An even rectangle in pixels from the upper left corner, also between two pixels.
struct Patch {
    double left;
    double top;
    double width;
    double height;
    Color color;
};

constexpr Color kBlack{{0, 0, 0, 1}};
constexpr Color kWhite{{1, 1, 1, 1}};
constexpr Color kYellowLamp{{1, 1, 0.75f, 0.5f}};
constexpr Color kWarmLamp{{1, 0.93f, 0.8f, 0.25f}};
constexpr Color kWall{{0.3f, 0.32f, 0.28f, 0.75f}};
constexpr Color kDark{{0.04f, 0.05f, 0.06f, 1}};

struct Size {
    int width;
    int height;
};

FrameSnapshot DrawPatches(const std::vector<Patch>& patches, Size size, const Color* background) {
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(size.width);
    frame.info.height = static_cast<std::uint32_t>(size.height);
    if (background) {
        frame.events.push_back(MakeClear(kClearColor | kClearDepth, *background));
    }
    for (const Patch& patch : patches) {
        DrawPacket draw = Solid(1, 1, 1);
        draw.raster.viewport = {{0, 0, size.width, size.height}};
        const auto left = static_cast<float>(2 * patch.left / size.width - 1);
        const auto right = static_cast<float>(2 * (patch.left + patch.width) / size.width - 1);
        const auto top = static_cast<float>(1 - 2 * patch.top / size.height);
        const auto bottom = static_cast<float>(1 - 2 * (patch.top + patch.height) / size.height);
        draw.vertices[0].position = {{left, bottom, 0, 1}};
        draw.vertices[1].position = {{right, bottom, 0, 1}};
        draw.vertices[2].position = {{right, top, 0, 1}};
        draw.vertices[3].position = {{left, top, 0, 1}};
        for (auto& vertex : draw.vertices) {
            vertex.color = patch.color;
        }
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(draw);
    }
    return frame;
}

struct Scene {
    Color background = kDark;
    std::vector<Patch> world;
    std::vector<Patch> later; // Models, the weapon and everything else that is no lamp.
};

// A dim room with lamps of several sizes, a bright wall, and things in front of some lamps.
Scene Room(View view) {
    const double unit = view.height / 270.0;
    const auto at = [&](double x, double y, double width, double height, const Color& color) {
        return Patch{view.left + x * view.width, view.top + y * view.height, width * unit, height * unit, color};
    };
    Scene scene;
    scene.world = {at(0.05, 0.5, 150, 80, kWall), at(0.5, 0.05, 90, 40, {{0.84f, 0.84f, 0.8f, 1}}),
        at(0.2, 0.2, 30, 7, kYellowLamp), at(0.45, 0.35, 5, 5, kWhite), at(0.7, 0.4, 2.3, 1.7, kWarmLamp),
        at(0.8, 0.7, 22, 30, kWarmLamp), at(0.3, 0.8, 40, 3.3, kWhite), at(0.55, 0.6, 9, 9, kYellowLamp)};
    scene.later = {at(0.79, 0.76, 60, 60, {{0.2f, 0.25f, 0.2f, 0.5f}}),
        at(0.54, 0.58, 20, 20, {{0.1f, 0.1f, 0.12f, 1}}), at(0.1, 0.9, 20, 10, kWhite),
        at(0.9, 0.1, 25, 25, {{1, 1, 1, 0}})};
    return scene;
}

// Rows from the top.
Picture ReadPicture(GpuSession& session) {
    const auto access = session.EffectAccess();
    Picture picture;
    picture.width = static_cast<int>(access.width);
    picture.height = static_cast<int>(access.height);
    const std::size_t rowBytes = access.width * kChannels;
    std::vector<unsigned char> upsideDown(rowBytes * access.height);
    CHECK(session.ReadPixels(0, 0, picture.width, picture.height, static_cast<unsigned>(kChannels), 1,
        upsideDown.data(), error));
    picture.bytes.resize(upsideDown.size());
    for (std::size_t row = 0; row < access.height; ++row) {
        std::copy_n(upsideDown.data() + (access.height - 1 - row) * rowBytes, rowBytes,
            picture.bytes.data() + row * rowBytes);
    }
    return picture;
}

// Writes the picture if CSE_BLOOM_PICTURES names a folder.
void Save(const Picture& picture, const std::string& name) {
    const char* folder = SDL_getenv("CSE_BLOOM_PICTURES");
    if (!folder || !*folder) {
        return;
    }
    std::vector<unsigned char> opaque = picture.bytes;
    for (std::size_t index = kColors; index < opaque.size(); index += kChannels) {
        opaque[index] = 255;
    }
    SDL_Surface* surface = SDL_CreateSurfaceFrom(picture.width, picture.height, SDL_PIXELFORMAT_RGBA32, opaque.data(),
        picture.width * static_cast<int>(kChannels));
    CHECK(surface);
    CHECK(SDL_SavePNG(surface, (std::string(folder) + "/" + name + ".png").c_str()));
    SDL_DestroySurface(surface);
}

BloomFrame MakeFrame(View view, float strength = 1) {
    BloomFrame frame;
    frame.viewport = {view.left, view.top, view.width, view.height};
    frame.strength = strength;
    return frame;
}

bool Prepare(BloomRenderer& renderer, GpuSession& session) {
    const auto access = session.EffectAccess();
    return renderer.Prepare(access.device, kSceneFormat, access.samples, error);
}

struct Drawn {
    Picture world;
    Picture finished;
    Picture result;
};

// The two steps of a view.
Drawn DrawScene(GpuSession& session, BloomRenderer& renderer, const Scene& scene, Size size, const BloomFrame& frame) {
    Drawn drawn;
    CHECK(session.Render(DrawPatches(scene.world, size, &scene.background), error));
    drawn.world = ReadPicture(session);
    CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, error));
    Require(ReadPicture(session).bytes == drawn.world.bytes, "The search for lamps changed the scene");
    CHECK(session.Render(DrawPatches(scene.later, size, nullptr), error));
    drawn.finished = ReadPicture(session);
    CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
    drawn.result = ReadPicture(session);
    return drawn;
}

// Comparison ----------------------------------------------------------------------------------------------------------

// Compares the picture with the calculated one, and with what no picture may do. Returns the pixels that changed.
std::size_t Compare(const std::string& name, const Drawn& drawn, View view) {
    constexpr std::size_t kLevelCount = 256;
    const bloom_test::Bloom bloom(drawn.world, drawn.finished, view);
    const Picture expected = bloom.Draw();
    std::array<std::size_t, kLevelCount> counts{};
    std::size_t changed = 0;
    std::int64_t sum = 0;
    std::size_t darker = 0;
    std::size_t otherAlpha = 0;
    std::size_t outside = 0;
    for (int row = 0; row < expected.height; ++row) {
        for (int column = 0; column < expected.width; ++column) {
            const std::size_t offset = expected.At(column, row);
            const bool inside = column >= view.left && column < view.left + view.width && row >= view.top &&
                row < view.top + view.height;
            int miss = 0;
            bool isChanged = false;
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                const int before = drawn.finished.bytes[offset + channel];
                const int after = drawn.result.bytes[offset + channel];
                const int wanted = expected.bytes[offset + channel];
                isChanged |= after != before || wanted != before;
                miss = std::max(miss, std::abs(after - wanted));
                sum += after - wanted;
                darker += after < before;
                outside += !inside && after != before;
            }
            otherAlpha += drawn.result.bytes[offset + kColors] != drawn.finished.bytes[offset + kColors];
            if (isChanged) {
                ++changed;
                ++counts[static_cast<std::size_t>(miss)];
            }
        }
    }
    int usual = 0;
    int most = 0;
    for (std::size_t within = counts[0], level = 1; level < kLevelCount; ++level) {
        usual = static_cast<double>(within) < kUsualShare * static_cast<double>(changed) ? static_cast<int>(level) :
            usual;
        most = counts[level] ? static_cast<int>(level) : most;
        within += counts[level];
    }
    const double mean = static_cast<double>(sum) / static_cast<double>(std::max<std::size_t>(changed * kColors, 1));
    std::printf("%s: %zu changed pixels, 99.9 %% within %d levels, most %d, mean %+.4f\n", name.c_str(), changed, usual,
        most, mean);
    Require(darker == 0, name + ": " + std::to_string(darker) + " values got darker");
    Require(otherAlpha == 0, name + ": the alpha of the scene changed");
    Require(outside == 0, name + ": a pixel outside the view changed");
    Require(usual <= kUsualLimit && most <= kMostLevels && std::fabs(mean) <= kMeanLimit,
        name + ": the glow differs from the calculated one");
    return changed;
}

// Cases ---------------------------------------------------------------------------------------------------------------

View Whole(Size size) {
    return {0, 0, size.width, size.height};
}

void ComparePicturesAt(std::uint32_t samples) {
    constexpr std::size_t kLeastChangedPart = 50; // One in so many pixels.
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const Size size : {Size{1366, 768}, Size{1920, 1080}, Size{2560, 1440}}) {
        CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height), samples,
            error));
        CHECK(session.SampleCount() == samples);
        CHECK(Prepare(renderer, session));
        const Drawn drawn = DrawScene(session, renderer, Room(Whole(size)), size, MakeFrame(Whole(size)));
        const std::string name = std::to_string(size.height) + " rows, " + std::to_string(samples) + " samples";
        Save(drawn.finished, "room-" + std::to_string(size.height));
        Save(drawn.result, "room-" + std::to_string(size.height) + "-bloom");
        const std::size_t changed = Compare(name, drawn, Whole(size));
        Require(changed * kLeastChangedPart > drawn.result.bytes.size() / kChannels, name + ": too little glows");
    }
    renderer.Release();
    session.Shutdown();
}

void SinglePicture() {
    ComparePicturesAt(1);
}

void MultisamplePicture() {
    ComparePicturesAt(kMultisample);
}

void OtherSampleCounts() {
    constexpr Size kSize{640, 360};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {2u, 8u}) {
        CHECK(session.Resize(kSize.width, kSize.height, samples, error));
        if (session.SampleCount() != samples) {
            std::printf("%u samples: not available\n", samples);
            continue;
        }
        CHECK(Prepare(renderer, session));
        const Drawn drawn = DrawScene(session, renderer, Room(Whole(kSize)), kSize, MakeFrame(Whole(kSize)));
        Compare(std::to_string(samples) + " samples", drawn, Whole(kSize));
    }
    renderer.Release();
    session.Shutdown();
}

// The smallest view, wide and tall ones, texels of one to eight pixels, and parts of a scene.
void Sizes() {
    struct Case {
        Size scene;
        View view;
    };
    const std::vector<Case> cases{{{64, 64}, {0, 0, 64, 64}}, {{641, 483}, {0, 0, 641, 483}},
        {{1000, 64}, {0, 0, 1000, 64}}, {{65, 900}, {0, 0, 65, 900}}, {{301, 2160}, {0, 0, 301, 2160}},
        {{800, 600}, {123, 45, 600, 401}}, {{800, 600}, {0, 300, 800, 300}}, {{1280, 1201}, {400, 0, 880, 1201}}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Case& test : cases) {
            CHECK(session.Resize(static_cast<std::uint32_t>(test.scene.width),
                static_cast<std::uint32_t>(test.scene.height), samples, error));
            CHECK(Prepare(renderer, session));
            const View view = test.view;
            Scene scene = Room(view);
            const bool isPart = view.width != test.scene.width || view.height != test.scene.height;
            if (isPart) {
                // White around the view, which must not shine into it.
                const double right = view.left + view.width;
                const double bottom = view.top + view.height;
                scene.world.push_back({0, 0, double(view.left), double(test.scene.height), kWhite});
                scene.world.push_back({right, 0, test.scene.width - right, double(test.scene.height), kWhite});
                scene.world.push_back({0, 0, double(test.scene.width), double(view.top), kWhite});
                scene.world.push_back({0, bottom, double(test.scene.width), test.scene.height - bottom, kWhite});
            }
            const Drawn drawn = DrawScene(session, renderer, scene, test.scene, MakeFrame(view));
            Compare(std::to_string(view.width) + "x" + std::to_string(view.height) + ", " +
                std::to_string(samples) + " samples", drawn, view);
            if (isPart) {
                Scene dark = scene;
                dark.world.erase(dark.world.begin(), dark.world.end() - 4);
                dark.later.clear();
                const Drawn frame = DrawScene(session, renderer, dark, test.scene, MakeFrame(view));
                Require(frame.result.bytes == frame.finished.bytes, "Light outside the view shines into it");
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Pictures that stay byte for byte.
void Unchanged() {
    constexpr Size kSize{960, 540};
    const Scene room = Room(Whole(kSize));
    const auto even = [](const Color& color) {
        Scene scene;
        scene.background = color;
        return scene;
    };
    Scene brightWall;
    brightWall.world = {{100, 100, 300, 200, {{0.88f, 0.87f, 0.85f, 1}}}, {600, 50, 4, 4, {{0.88f, 0.87f, 0.85f, 1}}}};
    // Everything bright comes after the world, as sky, players, sprites, flashes and the weapon do.
    Scene brightThings;
    brightThings.world = {{0, 270, 960, 270, kWall}};
    brightThings.later = {{0, 0, 960, 200, kWhite}, {300, 250, 20, 60, kWhite}, {500, 300, 6, 6, kYellowLamp},
        {700, 400, 200, 140, kWhite}};
    Scene hidden;
    hidden.world = {{400, 200, 40, 10, kWhite}, {600, 300, 10, 10, kYellowLamp}};
    hidden.later = {{380, 180, 80, 50, kWall}, {590, 290, 30, 30, kDark}};
    struct Case {
        const char* name;
        Scene scene;
        float strength;
    };
    const std::vector<Case> cases{{"strength 0", room, 0}, {"black", even(kBlack), 1}, {"white", even(kWhite), 1},
        {"grey", even({{200 / 255.0f, 200 / 255.0f, 200 / 255.0f, 1}}), 1}, {"a bright wall", brightWall, 1},
        {"bright things that are no lamps", brightThings, 1}, {"hidden lamps", hidden, 1}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kSize.width, kSize.height, samples, error));
        CHECK(Prepare(renderer, session));
        for (const Case& test : cases) {
            const Drawn drawn = DrawScene(session, renderer, test.scene, kSize,
                MakeFrame(Whole(kSize), test.strength));
            Require(drawn.result.bytes == drawn.finished.bytes, std::string(test.name) + " changed the picture");
        }
    }
    renderer.Release();
    session.Shutdown();
}

// What is drawn after the glow covers it, and two views in one frame keep their own lamps.
void SceneContinues() {
    constexpr Size kSize{800, 300};
    const View left{0, 0, 400, 300};
    const View right{400, 0, 400, 300};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kSize.width, kSize.height, samples, error));
        CHECK(Prepare(renderer, session));
        Scene both = Room(left);
        Scene other = Room(right);
        const auto part = [&](const std::vector<View>& views) {
            CHECK(session.Render(DrawPatches({}, kSize, &both.background), error));
            for (const View& view : views) {
                const Scene& scene = view.left == 0 ? both : other;
                const BloomFrame frame = MakeFrame(view);
                CHECK(session.Render(DrawPatches(scene.world, kSize, nullptr), error));
                CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, error));
                CHECK(session.Render(DrawPatches(scene.later, kSize, nullptr), error));
                CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
            }
            return ReadPicture(session);
        };
        const Picture together = part({left, right});
        const Picture onlyLeft = part({left});
        const Picture onlyRight = part({right});
        for (int row = 0; row < kSize.height; ++row) {
            for (int column = 0; column < kSize.width; ++column) {
                const std::size_t offset = together.At(column, row);
                const Picture& alone = column < right.left ? onlyLeft : onlyRight;
                Require(std::equal(&together.bytes[offset], &together.bytes[offset] + kColors, &alone.bytes[offset]),
                    "Two views disturb each other");
            }
        }
        CHECK(session.Render(DrawPatches({{0, 0, 800, 300, kWhite}}, kSize, nullptr), error));
        const Picture white = ReadPicture(session);
        Require(std::all_of(white.bytes.begin(), white.bytes.end(), [](unsigned char value) { return value == 255; }),
            "The glow shines through what is drawn after it");
    }
    renderer.Release();
    session.Shutdown();
}

struct Activity {
    std::uint64_t passes = 0;
    std::uint64_t copies = 0;
    std::uint64_t effects = 0;
};

Activity ActivityOf(const GpuSession& session) {
    const auto& counters = session.Diagnostics();
    return {counters.renderPasses, counters.copyPasses, counters.effectDraws};
}

// The passes that a view costs.
void Passes() {
    constexpr Size kSize{320, 240};
    constexpr std::uint64_t kDrawPasses = 9;
    const Scene room = Room(Whole(kSize));
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    session.EnableDiagnostics(true);
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kSize.width, kSize.height, samples, error));
        CHECK(Prepare(renderer, session));
        const BloomFrame frame = MakeFrame(Whole(kSize));
        std::vector<Picture> pictures;
        for (const SceneOutput output : {SceneOutput::Deferred, SceneOutput::Resolved}) {
            // A pass that resolves the scene, unless the draws of the scene did.
            const std::uint64_t resolves = samples > 1 && output == SceneOutput::Deferred ? 1 : 0;
            CHECK(session.Render(DrawPatches(room.world, kSize, &room.background), error, output));
            const Activity start = ActivityOf(session);
            CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, error));
            const Activity found = ActivityOf(session);
            CHECK(found.passes - start.passes == 1 + resolves && found.copies == start.copies);
            CHECK(session.Render(DrawPatches(room.later, kSize, nullptr), error, output));
            const Activity before = ActivityOf(session);
            CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
            const Activity after = ActivityOf(session);
            CHECK(after.passes - before.passes == kDrawPasses + resolves && after.copies == before.copies);
            CHECK(after.effects - before.effects == 1);
            pictures.push_back(ReadPicture(session));
        }
        Require(pictures[0].bytes == pictures[1].bytes, "The glow depends on who resolves the scene");
    }
    renderer.Release();
    session.Shutdown();
}

// No texture stays when a view of another shape takes its place, and none after the renderer.
void Memory() {
    constexpr std::size_t kTextures = 9;
    constexpr std::size_t kMostBytes = 4u << 20;
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Size size : {Size{320, 240}, Size{1280, 720}, Size{1920, 1080}, Size{3840, 2160}}) {
            CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height),
                samples, error));
            const Scene room = Room(Whole(size));
            CHECK(session.Render(DrawPatches(room.world, size, &room.background), error));
            trackTextures = true;
            CHECK(Prepare(renderer, session));
            CHECK(renderer.FindLamps(session, session.EffectAccess(), MakeFrame(Whole(size)), error));
            CHECK(renderer.Draw(session, session.EffectAccess(), MakeFrame(Whole(size)), error));
            CHECK(trackedTextures.size() == kTextures);
            std::size_t bytes = 0;
            for (const auto& texture : trackedTextures) {
                bytes += texture.second.bytes;
            }
            std::printf("%dx%d: %zu bytes\n", size.width, size.height, bytes);
            CHECK(bytes <= kMostBytes);
            // Only the last pipeline depends on the format of the scene.
            const auto textures = trackedTextures;
            const auto access = session.EffectAccess();
            CHECK(renderer.Prepare(access.device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, access.samples, error));
            CHECK(renderer.Prepare(access.device, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, access.samples, error));
            CHECK(renderer.Ready() && trackedTextures.size() == textures.size());
            CHECK(Prepare(renderer, session));
            trackTextures = false;
        }
    }
    trackTextures = true;
    renderer.Release();
    CHECK(trackedTextures.empty());
    trackTextures = false;
    session.Shutdown();
}

// Everything that can go wrong before and between frames.
void Lifetime() {
    constexpr Size kSize{200, 150};
    constexpr unsigned kTextures = 9;
    constexpr unsigned kPipelines = 6;
    const Scene room = Room(Whole(kSize));
    const BloomFrame frame = MakeFrame(Whole(kSize));
    const auto refuses = [&](GpuSession& session, const char* what, const std::function<bool()>& step) {
        const Picture before = ReadPicture(session);
        error.clear();
        Require(!step() && !error.empty(), std::string(what) + " should fail with a reason");
        error.clear();
        Require(ReadPicture(session).bytes == before.bytes, std::string(what) + " failed and changed the scene");
    };
    BloomRenderer renderer;
    CHECK(!renderer.Ready());
    renderer.Release();
    CHECK(!renderer.Prepare(nullptr, kSceneFormat, SDL_GPU_SAMPLECOUNT_1, error) && !error.empty());

    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kSize.width, kSize.height, samples, error));
        CHECK(session.Render(DrawPatches(room.world, kSize, &room.background), error));
        renderer.Release();
        refuses(session, "A search without a renderer",
            [&] { return renderer.FindLamps(session, session.EffectAccess(), frame, error); });
        refuses(session, "A draw without a renderer",
            [&] { return renderer.Draw(session, session.EffectAccess(), frame, error); });
        // Every part fails once. Nothing is ready until the last one exists.
        const auto failures = [&](unsigned& untilFailure) {
            unsigned count = 0;
            for (bool complete = false; !complete;) {
                renderer.Release();
                untilFailure = count + 1;
                error.clear();
                complete = Prepare(renderer, session);
                untilFailure = 0;
                CHECK(renderer.Ready() == complete);
                CHECK(complete == error.empty());
                count += complete ? 0 : 1;
            }
            return count;
        };
        CHECK(failures(pipelinesUntilFailure) == kPipelines);
        CHECK(failures(shadersUntilFailure) == 2 * kPipelines);
    }

    const Picture first = DrawScene(session, renderer, room, kSize, frame).result;
    refuses(session, "A second draw with the same lamps",
        [&] { return renderer.Draw(session, session.EffectAccess(), frame, error); });
    const std::vector<std::function<void(BloomFrame&)>> mistakes{
        [](BloomFrame& bad) { bad.viewport.x = 1; }, [](BloomFrame& bad) { bad.viewport.y = -1; },
        [](BloomFrame& bad) { bad.viewport.width = 63; }, [](BloomFrame& bad) { bad.viewport.height = 63; },
        [](BloomFrame& bad) { bad.viewport.height = 151; }, [](BloomFrame& bad) { bad.strength = 1.1f; },
        [](BloomFrame& bad) { bad.strength = -0.1f; }, [](BloomFrame& bad) { bad.strength = std::nanf(""); }};
    for (const auto& mistake : mistakes) {
        BloomFrame bad = frame;
        mistake(bad);
        refuses(session, "An unusable search",
            [&] { return renderer.FindLamps(session, session.EffectAccess(), bad, error); });
        CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, error));
        refuses(session, "An unusable draw",
            [&] { return renderer.Draw(session, session.EffectAccess(), bad, error); });
    }
    // The lamps of a view of another shape do not count.
    BloomFrame narrow = frame;
    narrow.viewport.width /= 2;
    CHECK(renderer.FindLamps(session, session.EffectAccess(), narrow, error));
    refuses(session, "A draw with other lamps",
        [&] { return renderer.Draw(session, session.EffectAccess(), frame, error); });
    Require(DrawScene(session, renderer, room, kSize, frame).result.bytes == first.bytes,
        "A refused frame changed the next one");

    // A view of a new shape cannot make one of its pictures. The next one tries again.
    for (unsigned call = 1; call <= kTextures; ++call) {
        CHECK(renderer.FindLamps(session, session.EffectAccess(), narrow, error));
        presentationProbe = {};
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = call;
        error.clear();
        CHECK(!renderer.FindLamps(session, session.EffectAccess(), frame, error) && !error.empty());
        presentationProbe = {};
        refuses(session, "A draw after a failed search",
            [&] { return renderer.Draw(session, session.EffectAccess(), frame, error); });
        Require(DrawScene(session, renderer, room, kSize, frame).result.bytes == first.bytes,
            "A failed search changed the next frame");
    }

    // Other sizes and sample counts, then the first again; then a new device, as after the driver was reset.
    for (int round = 0; round < 2; ++round) {
        for (const std::uint32_t samples : {1u, kMultisample}) {
            for (const int scale : {2, 1}) {
                const Size size{kSize.width * scale, kSize.height * scale};
                CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height),
                    samples, error));
                const Scene scene = Room(Whole(size));
                const Drawn drawn = DrawScene(session, renderer, scene, size, MakeFrame(Whole(size)));
                Compare("round " + std::to_string(round), drawn, Whole(size));
                Require(samples != kMultisample || scale != 1 || drawn.result.bytes == first.bytes,
                    "A new size changed the picture");
            }
        }
        renderer.Release();
        CHECK(!renderer.Ready());
        session.Shutdown();
        CHECK(OpenSession(session, nullptr, error));
        CHECK(session.Resize(kSize.width, kSize.height, kMultisample, error));
        CHECK(Prepare(renderer, session));
    }
    // A renderer goes back while its last frame is still being drawn.
    CHECK(session.Render(DrawPatches(room.world, kSize, &room.background), error));
    CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, error));
    CHECK(session.Render(DrawPatches(room.later, kSize, nullptr), error));
    CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
    renderer.Release();
    Require(ReadPicture(session).bytes == first.bytes, "Releasing the renderer changed its last frame");
    session.Shutdown();
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 9> kModes{{
    {"single", SinglePicture},
    {"multisample", MultisamplePicture},
    {"sample-counts", OtherSampleCounts},
    {"sizes", Sizes},
    {"unchanged", Unchanged},
    {"scene-continues", SceneContinues},
    {"passes", Passes},
    {"memory", Memory},
    {"lifetime", Lifetime},
}};

}

int main(int argc, char** argv) {
    // A failure ends the program at once, and the lines before it say why.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    poisonUndefinedColor = true;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    const std::string requested = argc == 2 ? argv[1] : "";
    for (const auto& mode : kModes) {
        if (requested == mode.name) {
            mode.run();
            SDL_Quit();
            return 0;
        }
    }
    Fail("Unknown case: " + requested);
}
