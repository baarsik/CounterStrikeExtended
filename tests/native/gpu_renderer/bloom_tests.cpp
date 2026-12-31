// Bloom as the renderer draws it, against the formulas in double precision (../bloom), and what the passes must not do:
// darken a pixel, let anything but the lamps of the world glow, touch pixels outside the view or leave half a picture.
#include "bloom_renderer.h"
#include "depth_read.h"
#include "fog_volumes.h"
#include "session_fixture.h"
#include "smoke_frame.h"
#include "soft_smoke_renderer.h"

#include "bloom_reference.h"
#include "random.h"
#include "sprite.h"
#include "todays_smoke.h"
#include "walk_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using cse::bloom::BloomFrame;
using cse::bloom::BloomLamps;
using cse::bloom::BloomRenderer;
using cse::bloom::Place;
using bloom_test::Picture;

namespace {

constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr std::size_t kChannels = Picture::kChannels;
constexpr std::size_t kColors = 3; // The last channel is alpha.
constexpr std::uint32_t kMultisample = 4;
// Of the pixels that change, 99.9 percent may miss by the first number of levels and none by more than the second.
constexpr double kUsualShare = 0.999;
constexpr int kUsualLimit = 1;
constexpr int kMostLimit = 2;
// The mean of all differences, with their signs, in levels. A glow that is a little too strong everywhere misses few
// pixels by a whole level. Fewer pixels have no useful mean.
constexpr double kMeanLimit = 0.05;
constexpr std::size_t kFewestForMean = 1000;

std::string error;

void Require(bool condition, const std::string& message) {
    if (!condition) {
        Fail(message);
    }
}

// Scenes --------------------------------------------------------------------------------------------------------------

using Color = std::array<float, 4>;

constexpr Color kWhite{{1, 1, 1, 1}};
constexpr Color kYellowLamp{{1, 1, 0.75f, 0.5f}};
constexpr Color kWarmLamp{{1, 0.93f, 0.8f, 0.25f}};
constexpr Color kPaleLamp{{0.75f, 0.72f, 0.7f, 1}}; // Begins to glow and is no full lamp.
constexpr Color kWall{{0.3f, 0.32f, 0.28f, 0.75f}};
constexpr Color kBrightWall{{0.95f, 0.93f, 0.9f, 1}};
constexpr Color kDark{{0.04f, 0.05f, 0.06f, 1}};
constexpr Color kSmoke{{0.65f, 0.65f, 0.65f, 0.6f}};
constexpr Color kThickSmoke{{0.65f, 0.65f, 0.65f, 1}};
constexpr Color kThinSmoke{{0.65f, 0.65f, 0.65f, 0.03f}};
constexpr Color kGlass = kSmoke;
constexpr Color kFlash{{0.8f, 0.7f, 0.4f, 1}};

constexpr float kLampAway = 0.25f; // Units from its wall, so that the depth buffer tells them apart.
constexpr float kFar = 600;
constexpr float kSide = 300;
constexpr float kTop = 150;
constexpr float kBottom = -60;

enum class Look { Solid, Weapon, SeeThrough, Smoke, Added };

struct Thing {
    std::vector<Place> corners;
    Color color;
    Look look = Look::Solid;
};

// A rectangle on the far wall, or parallel to it. y grows to the left.
std::vector<Place> OnWall(float x, float left, float right, float bottom, float top) {
    return {{{x, left, top}}, {{x, right, top}}, {{x, right, bottom}}, {{x, left, bottom}}};
}

// The same on the ceiling, as seen from below.
std::vector<Place> OnCeiling(float z, float nearest, float farthest, float left, float right) {
    return {{{nearest, left, z}}, {{nearest, right, z}}, {{farthest, right, z}}, {{farthest, left, z}}};
}

struct Room {
    std::vector<Thing> world;
    std::vector<Thing> later; // Models, the weapon, sprites, smoke and everything else that is no lamp.
    BloomLamps lamps;

    void AddLamp(const std::vector<Place>& corners, const Color& color) {
        world.push_back({corners, color});
        lamps.AddPolygon(corners.data(), corners.size());
    }
};

Room EmptyRoom() {
    Room room;
    room.world = {{OnWall(kFar, kSide, -kSide, kBottom, kTop), kWall},
        {OnCeiling(kTop, -100, kFar, kSide, -kSide), {{0.2f, 0.2f, 0.22f, 1}}},
        {{{{-100, kSide, kBottom}}, {{kFar, kSide, kBottom}}, {{kFar, -kSide, kBottom}}, {{-100, -kSide, kBottom}}},
            {{0.12f, 0.11f, 0.1f, 1}}}};
    return room;
}

// Lamps of several sizes and directions, a bright wall, and things in front of some lamps.
Room FullRoom() {
    constexpr float kWallLamp = kFar - kLampAway;
    constexpr float kCeilingLamp = kTop - kLampAway;
    Room room = EmptyRoom();
    room.world.push_back({OnWall(kWallLamp, -180, -280, 60, 140), kBrightWall});
    room.AddLamp(OnWall(kWallLamp, 200, 140, 60, 74), kYellowLamp);
    room.AddLamp(OnWall(kWallLamp, 100, 97, -20, 40), kWhite);
    room.AddLamp(OnWall(kWallLamp, 60, 55, 30, 35), kWarmLamp);
    room.AddLamp(OnWall(kWallLamp, 0, -30, -40, -10), kWarmLamp);
    room.AddLamp(OnWall(kWallLamp, -80, -110, 20, 40), kPaleLamp);
    // Two faces of one lamp. The first has a corner where the lower edge of the second one ends.
    std::vector<Place> left = OnWall(kWallLamp, 290, 270, 90, 120);
    left.insert(left.begin() + 2, Place{{kWallLamp, 270, 105}});
    room.AddLamp(left, kWhite);
    room.AddLamp(OnWall(kWallLamp, 270, 250, 105, 120), kWhite);
    room.AddLamp(OnCeiling(kCeilingLamp, 380, 420, 60, -60), kYellowLamp);
    // Reaches behind the eye.
    room.AddLamp(OnCeiling(kCeilingLamp, -60, 300, 200, 180), kWhite);
    // Seen from behind.
    const std::vector<Place> turned = OnWall(400, 260, 240, -20, 0);
    room.AddLamp({turned.rbegin(), turned.rend()}, kWhite);

    room.later = {{OnWall(300, 85, 60, kBottom, 40), {{0.2f, 0.25f, 0.2f, 0.5f}}},
        {OnWall(200, -4, -14, kBottom, -5), {{0.1f, 0.1f, 0.12f, 1}}},
        {OnWall(250, -45, -80, -30, 20), kWhite},
        {OnWall(400, 130, 90, 30, 60), kThinSmoke, Look::Smoke},
        {OnWall(400, -100, -125, -30, 0), kFlash, Look::Added},
        {OnWall(5, -1, -3, -4, -1), {{0.5f, 0.5f, 0.45f, 1}}, Look::Weapon}};
    // Drawn after the solid world, as see-through brush entities at full amount and sprites are.
    const std::vector<Place> late = OnWall(450, -190, -220, -20, -5);
    room.later.push_back({late, {{1, 0.93f, 0.8f, 0.9f}}, Look::SeeThrough});
    room.lamps.AddLatePolygon(late.data(), late.size(), {{1, 0.93f, 0.8f}});
    room.later.push_back({OnWall(350, 176, 164, -6, 6), kYellowLamp, Look::Added});
    room.lamps.AddDisc({{350, 170, 0}}, 5, {{1, 0.9f, 0.6f}});
    return room;
}

struct Size {
    int width;
    int height;
};

// A view in a scene.
struct Camera {
    EffectView view;
    Size scene;
    // Flat fog that the scene itself is drawn in.
    bool isFogged = false;
    // Whether lamps go on from their light in the last view.
    bool isNextPicture = false;
};

Camera LookAhead(Size scene, EffectViewport viewport) {
    constexpr double kYaw = -2;
    constexpr double kPitch = 4;
    Camera camera;
    camera.view = bloom_test::LookFrom({{0, 0, 0}}, kYaw, kPitch, viewport.width, viewport.height);
    camera.view.viewport = viewport;
    camera.scene = scene;
    return camera;
}

Camera LookAhead(Size scene) {
    return LookAhead(scene, {0, 0, scene.width, scene.height});
}

DrawPacket DrawThing(const Thing& thing, const Camera& camera) {
    constexpr double kWeaponDepth = 0.3; // The part of the depth range that belongs to the weapon.
    const EffectView& view = camera.view;
    DrawPacket draw = Solid(1, 1, 1);
    draw.primitive = Primitive::Polygon;
    draw.raster.viewport = {{view.viewport.x, camera.scene.height - view.viewport.y - view.viewport.height,
        view.viewport.width, view.viewport.height}};
    const double nearest = view.depthRange[0];
    const double farthest = view.depthRange[1];
    draw.raster.depthRange = {{nearest, thing.look == Look::Weapon ? nearest + (farthest - nearest) * kWeaponDepth :
        farthest}};
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.depthFunction = nearest < farthest ? Compare::LessEqual : Compare::GreaterEqual;
    if (thing.look == Look::SeeThrough || thing.look == Look::Smoke || thing.look == Look::Added) {
        draw.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
        draw.raster.blendSource = BlendFactor::SourceAlpha;
        draw.raster.blendDestination = thing.look == Look::Added ? BlendFactor::One : BlendFactor::InverseSourceAlpha;
        draw.raster.depthWrite = false;
    }
    if (camera.isFogged) {
        draw.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = true;
        draw.raster.fogMode = FogMode::ExponentialSquared;
        draw.raster.fogDensity = view.fog.density;
        draw.raster.fogColor = {{view.fog.color[0] / 255, view.fog.color[1] / 255, view.fog.color[2] / 255, 1}};
    }
    draw.projection.values = {};
    draw.projection.values[0] = 1 / view.tanHalfWidth;
    draw.projection.values[5] = 1 / view.tanHalfHeight;
    draw.projection.values[10] = -(view.farPlane + view.nearPlane) / (view.farPlane - view.nearPlane);
    draw.projection.values[11] = -1;
    draw.projection.values[14] = -2 * view.farPlane * view.nearPlane / (view.farPlane - view.nearPlane);
    draw.vertices.resize(thing.corners.size());
    for (std::size_t index = 0; index < thing.corners.size(); ++index) {
        const auto along = [&](const float (&direction)[3]) {
            float sum = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                sum += (thing.corners[index][axis] - view.eye[axis]) * direction[axis];
            }
            return sum;
        };
        draw.vertices[index].position = {{along(view.right), along(view.up), -along(view.forward), 1}};
        draw.vertices[index].color = thing.color;
    }
    return draw;
}

FrameSnapshot DrawThings(const std::vector<Thing>& things, const Camera& camera, bool isFirst,
    const Color& background = kDark) {
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(camera.scene.width);
    frame.info.height = static_cast<std::uint32_t>(camera.scene.height);
    if (isFirst) {
        FrameEvent clear = MakeClear(kClearColor | kClearDepth, background);
        clear.clear.depth = camera.view.depthRange[1];
        frame.events.push_back(clear);
    }
    for (const Thing& thing : things) {
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(DrawThing(thing, camera));
    }
    return frame;
}

// Makes the alpha of a part of the scene 1.
FrameEvent ClearAlpha(const EffectViewport& part, const Camera& camera) {
    FrameEvent event = MakeClear(kClearColor, {{0, 0, 0, 1}});
    event.clear.colorWrite = {{false, false, false, true}};
    event.clear.scissor = {{part.x, camera.scene.height - part.y - part.height, part.width, part.height}};
    event.clear.scissorEnabled = true;
    return event;
}

// What follows the search for lamps. It leaves the alpha of the scene to smoke.
FrameSnapshot DrawLater(const Room& room, const Camera& camera) {
    FrameSnapshot frame = DrawThings(room.later, camera, false);
    std::vector<FrameEvent> clears;
    for (const EffectViewport& part : cse::bloom::PartsWithLamps(room.lamps, camera.view,
        cse::bloom::GridOf(camera.view.viewport))) {
        clears.push_back(ClearAlpha(part, camera));
    }
    frame.events.insert(frame.events.begin(), clears.begin(), clears.end());
    for (std::size_t index = 0; index < room.later.size(); ++index) {
        frame.draws[index].raster.sceneAlpha = room.later[index].look == Look::Smoke ? SceneAlpha::Smoke :
            SceneAlpha::Kept;
    }
    return frame;
}

// Pictures ------------------------------------------------------------------------------------------------------------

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

bloom_test::Scene ReadScene(GpuSession& session, const Camera& camera) {
    bloom_test::Scene scene;
    scene.depths = {camera.scene.width, static_cast<int>(kSamplesPerTexel), ReadDepthSamples(session, error)};
    const EffectView& view = camera.view;
    for (float& depth : scene.depths.values) {
        const double share = std::clamp((double(depth) - view.depthRange[0]) /
            (double(view.depthRange[1]) - view.depthRange[0]), 0.0, 1.0);
        const double nearPlane = view.nearPlane;
        const double farPlane = view.farPlane;
        depth = static_cast<float>(farPlane * nearPlane / (farPlane * (1 - share) + nearPlane * share));
    }
    scene.picture = ReadPicture(session);
    return scene;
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

BloomFrame MakeFrame(const Camera& camera, float strength = 1) {
    BloomFrame frame;
    frame.view = camera.view;
    frame.isNextPicture = camera.isNextPicture;
    frame.strength = strength;
    return frame;
}

bool Prepare(BloomRenderer& renderer, GpuSession& session) {
    const auto access = session.EffectAccess();
    return renderer.Prepare(access.device, kSceneFormat, access.samples, error);
}

void Resize(GpuSession& session, Size size, std::uint32_t samples) {
    CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height), samples,
        error));
}

struct Drawn {
    bloom_test::Scene world;
    bloom_test::Scene finished;
    Picture result;
};

// The two steps of a view. drawSmoke draws over everything else.
Drawn DrawView(GpuSession& session, BloomRenderer& renderer, const Room& room, const Camera& camera,
    float strength = 1, const SceneFog& fog = {}, const std::function<void()>& drawSmoke = {}) {
    const BloomFrame frame = MakeFrame(camera, strength);
    Drawn drawn;
    CHECK(session.Render(DrawThings(room.world, camera, true), error));
    drawn.world = ReadScene(session, camera);
    CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, room.lamps, error));
    Require(ReadPicture(session).bytes == drawn.world.picture.bytes, "The search for lamps changed the scene");
    CHECK(session.Render(DrawLater(room, camera), error));
    if (drawSmoke) {
        drawSmoke();
    }
    drawn.finished = ReadScene(session, camera);
    CHECK(renderer.Draw(session, session.EffectAccess(), frame, fog, error));
    drawn.result = ReadPicture(session);
    Require(ReadScene(session, camera).depths.values == drawn.finished.depths.values, "The glow changed the depth");
    return drawn;
}

// Comparison ----------------------------------------------------------------------------------------------------------

// Compares the picture with the calculated one, and with what no picture may do. Returns the pixels that changed.
std::size_t Compare(const std::string& name, const Drawn& drawn, const Room& room, const Camera& camera,
    const bloom_test::HazeAt& haze = {}) {
    constexpr std::size_t kLevelCount = 256;
    const EffectViewport& view = camera.view.viewport;
    const Picture& finished = drawn.finished.picture;
    const Picture expected = bloom_test::Bloom(drawn.world, drawn.finished, room.lamps, camera.view, haze).Draw();
    std::array<std::size_t, kLevelCount> counts{};
    std::size_t changed = 0;
    std::int64_t sum = 0;
    std::size_t darker = 0;
    std::size_t otherAlpha = 0;
    std::size_t outside = 0;
    for (int row = 0; row < expected.height; ++row) {
        for (int column = 0; column < expected.width; ++column) {
            const std::size_t offset = expected.At(column, row);
            const bool inside = column >= view.x && column < view.x + view.width && row >= view.y &&
                row < view.y + view.height;
            int miss = 0;
            bool isChanged = false;
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                const int before = finished.bytes[offset + channel];
                const int after = drawn.result.bytes[offset + channel];
                const int wanted = expected.bytes[offset + channel];
                isChanged |= after != before || wanted != before;
                miss = std::max(miss, std::abs(after - wanted));
                sum += after - wanted;
                darker += after < before;
                outside += !inside && after != before;
            }
            otherAlpha += drawn.result.bytes[offset + kColors] != finished.bytes[offset + kColors];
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
    Require(usual <= kUsualLimit && most <= kMostLimit && (changed < kFewestForMean || std::fabs(mean) <= kMeanLimit),
        name + ": the glow differs from the calculated one");
    return changed;
}

// The mean of what the glow added to the pixels of the view, in levels.
double MeanAdded(const Drawn& drawn) {
    double sum = 0;
    for (std::size_t offset = 0; offset < drawn.result.bytes.size(); ++offset) {
        sum += drawn.result.bytes[offset] - drawn.finished.picture.bytes[offset];
    }
    return sum / static_cast<double>(drawn.result.bytes.size() / kChannels * kColors);
}

// Cases ---------------------------------------------------------------------------------------------------------------

// Calls back with a session and a renderer for one and for four samples.
void ForSampleCounts(Size size, const std::function<void(GpuSession&, BloomRenderer&, std::uint32_t)>& test) {
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        Resize(session, size, samples);
        CHECK(session.SampleCount() == samples);
        CHECK(Prepare(renderer, session));
        test(session, renderer, samples);
    }
    renderer.Release();
    session.Shutdown();
}

void ComparePicturesAt(std::uint32_t samples) {
    constexpr std::size_t kLeastChangedPart = 25; // One in so many pixels.
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    const Room room = FullRoom();
    for (const Size size : {Size{1366, 768}, Size{1920, 1080}, Size{2560, 1440}}) {
        Resize(session, size, samples);
        CHECK(session.SampleCount() == samples);
        CHECK(Prepare(renderer, session));
        const Camera camera = LookAhead(size);
        const Drawn drawn = DrawView(session, renderer, room, camera);
        const std::string name = std::to_string(size.height) + " rows, " + std::to_string(samples) + " samples";
        Save(drawn.finished.picture, "room-" + std::to_string(size.height));
        Save(drawn.result, "room-" + std::to_string(size.height) + "-bloom");
        const std::size_t changed = Compare(name, drawn, room, camera);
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

// The reference knows no more than four samples of a pixel, so nothing may cover a part of a lamp.
void OtherSampleCounts() {
    constexpr Size kSize{640, 360};
    Room room = FullRoom();
    room.later.clear();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    for (const std::uint32_t samples : {2u, 8u}) {
        Resize(session, kSize, samples);
        if (session.SampleCount() != samples || !session.EffectAccess().depth) {
            std::printf("%u samples: not available\n", samples);
            continue;
        }
        CHECK(Prepare(renderer, session));
        const Camera camera = LookAhead(kSize);
        const BloomFrame frame = MakeFrame(camera);
        CHECK(session.Render(DrawThings(room.world, camera, true), error));
        Drawn drawn;
        drawn.finished.picture = ReadPicture(session);
        drawn.finished.depths = {kSize.width, 1, std::vector<float>(static_cast<std::size_t>(kSize.width) *
            kSize.height, camera.view.farPlane)};
        drawn.world = drawn.finished;
        CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, room.lamps, error));
        CHECK(renderer.Draw(session, session.EffectAccess(), frame, {}, error));
        drawn.result = ReadPicture(session);
        Compare(std::to_string(samples) + " samples", drawn, room, camera);
    }
    renderer.Release();
    session.Shutdown();
}

// The smallest view, wide and tall ones, texels of less than a pixel to more than three, and parts of a scene.
void Sizes() {
    struct Case {
        Size scene;
        EffectViewport view;
    };
    const std::vector<Case> cases{{{64, 64}, {0, 0, 64, 64}}, {{641, 483}, {0, 0, 641, 483}},
        {{1000, 64}, {0, 0, 1000, 64}}, {{65, 900}, {0, 0, 65, 900}}, {{301, 2160}, {0, 0, 301, 2160}},
        {{800, 600}, {123, 45, 600, 401}}, {{800, 600}, {0, 300, 800, 300}}, {{1280, 1201}, {400, 0, 880, 1201}}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    const Room room = FullRoom();
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Case& test : cases) {
            Resize(session, test.scene, samples);
            CHECK(Prepare(renderer, session));
            const Camera camera = LookAhead(test.scene, test.view);
            Compare(std::to_string(test.view.width) + "x" + std::to_string(test.view.height) + ", " +
                std::to_string(samples) + " samples", DrawView(session, renderer, room, camera), room, camera);
        }
    }
    renderer.Release();
    session.Shutdown();
}

void DepthRanges() {
    constexpr Size kSize{640, 400};
    const Room room = FullRoom();
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        for (const auto& range : {std::array<float, 2>{{0, 1}}, std::array<float, 2>{{0, 0.5f}},
            std::array<float, 2>{{1, 0.5f}}, std::array<float, 2>{{1, 0}}}) {
            Camera camera = LookAhead(kSize);
            std::copy(range.begin(), range.end(), camera.view.depthRange);
            Compare("depths from " + std::to_string(range[0]) + " to " + std::to_string(range[1]) + ", " +
                std::to_string(samples) + " samples", DrawView(session, renderer, room, camera), room, camera);
        }
    });
}

// What stands before a lamp takes its share of the glow away and gives none itself.
void Covered() {
    constexpr Size kSize{960, 540};
    constexpr float kLampX = kFar - kLampAway;
    const std::vector<Place> lamp = OnWall(kLampX, 40, 0, 20, 40);
    const auto roomWith = [&](const std::vector<Thing>& things) {
        Room room = EmptyRoom();
        room.AddLamp(lamp, kWhite);
        room.later = things;
        return room;
    };
    const auto before = [](float left, float right, const Color& color, Look look) {
        return Thing{OnWall(300, left, right, 0, 30), color, look};
    };
    struct Case {
        const char* name;
        Thing thing;
        double least; // Of the glow of the free lamp.
        double most;
    };
    // The lamp reaches from 20 to 0 at this distance.
    const std::vector<Case> cases{{"a dark player", before(30, -10, kDark, Look::Solid), 0, 0},
        {"a white player", before(30, -10, kWhite, Look::Solid), 0, 0},
        {"half a white player", before(10, -10, kWhite, Look::Solid), 0.4, 0.7},
        {"the weapon", {OnWall(5, 1, -1, -1, 1), kWhite, Look::Weapon}, 0, 0},
        {"grey glass", before(30, -10, kGlass, Look::SeeThrough), 0.1, 0.6},
        {"thick smoke", before(30, -10, kThickSmoke, Look::Smoke), 0, 0},
        {"smoke", before(30, -10, kSmoke, Look::Smoke), 0, 0},
        {"thin smoke", before(30, -10, kThinSmoke, Look::Smoke), 0.3, 0.9},
        {"a flash", before(30, -10, kFlash, Look::Added), 0.3, 1}};
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        const Camera camera = LookAhead(kSize);
        const Room freeRoom = roomWith({});
        const Drawn freeLamp = DrawView(session, renderer, freeRoom, camera);
        Compare("a free lamp, " + std::to_string(samples) + " samples", freeLamp, freeRoom, camera);
        for (const Case& test : cases) {
            const Room room = roomWith({test.thing});
            const Drawn drawn = DrawView(session, renderer, room, camera);
            Compare(test.name, drawn, room, camera);
            // Where the picture is brighter, the same glow adds less to it. So a flash seems to take a share, too.
            const double share = MeanAdded(drawn) / MeanAdded(freeLamp);
            std::printf("%s leaves %.3f of the glow\n", test.name, share);
            Require(share >= test.least && share <= test.most,
                std::string(test.name) + " leaves another share of the glow");
        }
    });
}

// A lamp that fills most of the view, behind things of several sizes: most of it reads fewer depths than its edges do.
// Lamps behind it cost nothing that shows, however many there are.
void LargeLamps() {
    constexpr float kNearest = 100;
    const auto stack = [](int lamps) {
        constexpr float kApart = 4;
        Room room = EmptyRoom();
        for (int index = 0; index < lamps; ++index) {
            const float away = kNearest + kApart * static_cast<float>(index);
            room.AddLamp(OnWall(away, 110, -110, -50, 55), index == 0 ? kWarmLamp : kWhite);
        }
        room.later = {{OnWall(60, 30, 12, kBottom, 20), kDark}, {OnWall(60, -20, -20.4f, kBottom, 50), kDark},
            {OnWall(60, 60, 40, 8, 8.3f), kWhite}, {OnWall(60, -40, -60, -20, 30), kThinSmoke, Look::Smoke}};
        return room;
    };
    for (const Size size : {Size{640, 360}, Size{1920, 1080}, Size{1366, 768}}) {
        ForSampleCounts(size, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
            const Camera camera = LookAhead(size);
            const std::string name = std::to_string(size.height) + " rows, " + std::to_string(samples) + " samples";
            const Room room = stack(1);
            const Drawn alone = DrawView(session, renderer, room, camera);
            Compare("a large lamp, " + name, alone, room, camera);
            const Room two = stack(2);
            Compare("two, " + name, DrawView(session, renderer, two, camera), two, camera);
            Require(DrawView(session, renderer, stack(100), camera).result.bytes == alone.result.bytes,
                "a hundred lamps behind each other: the nearest one looks different, " + name);
        });
    }
}

// Smoke ---------------------------------------------------------------------------------------------------------------

enum class SmokeKind { Soft, Sprites };

constexpr Size kSmokeSize{960, 540};
constexpr float kSmokedLampX = kFar - kLampAway;

constexpr int kCloudPuffs = 48; // Those of a whole grenade. With kFullAlpha nothing shines through them.
constexpr int kFullAlpha = 255;

// Puffs of a grenade between the eye and the far wall, of about this alpha.
std::vector<smoke_test::Puff> PuffsBeforeWall(int count, int alpha) {
    smoke_test::Random random(4711);
    std::vector<smoke_test::Puff> puffs;
    for (int index = 0; index < count; ++index) {
        smoke_test::Puff puff{};
        // From far to near, as they are drawn.
        puff.centre = {330.0 - 4 * index, random.Between(-60, 80), random.Between(-40, 80)};
        puff.side = random.Between(170, 230);
        puff.rollDegrees = random.Between(0, 360);
        puff.frame = random.Below(smoke_test::Sprite::Frames);
        puff.alpha = std::min(static_cast<int>(std::lround(alpha * random.Between(0.5, 1.5))), kFullAlpha);
        puff.grey = 155 + random.Below(21);
        puffs.push_back(puff);
    }
    return puffs;
}

const smoke_test::Sprite& PuffSprite() {
    static const smoke_test::Sprite sprite = smoke_test::MakeSprite();
    return sprite;
}

// Puffs as the game has always drawn them: pictures that face the eye, blended one after another.
FrameSnapshot DrawSprites(const std::vector<smoke_test::Puff>& puffs, const Camera& camera) {
    constexpr int kParts = 16; // Of a picture in each direction. Between their corners its alpha changes evenly.
    constexpr double kPi = 3.14159265358979323846;
    const EffectView& view = camera.view;
    std::vector<Thing> none;
    FrameSnapshot frame = DrawThings(none, camera, true);
    frame.events.clear();
    for (const smoke_test::Puff& puff : puffs) {
        const double angle = puff.rollDegrees * kPi / 180;
        const auto cornerAt = [&](int column, int row) {
            const double x = (double(column) / kParts - 0.5) * puff.side;
            const double y = (double(row) / kParts - 0.5) * puff.side;
            const double across = x * std::cos(angle) - y * std::sin(angle);
            const double upward = x * std::sin(angle) + y * std::cos(angle);
            const double centre[] = {puff.centre.x, puff.centre.y, puff.centre.z};
            Place place{};
            for (std::size_t axis = 0; axis < place.size(); ++axis) {
                place[axis] = static_cast<float>(centre[axis] + across * view.right[axis] + upward * view.up[axis]);
            }
            return place;
        };
        DrawPacket draw = DrawThing({{Place{}}, kSmoke, Look::Smoke}, camera);
        draw.primitive = Primitive::Quads;
        draw.raster.sceneAlpha = SceneAlpha::Smoke;
        draw.vertices.clear();
        for (int part = 0; part < kParts * kParts; ++part) {
            for (const auto& [right, down] : {std::array<int, 2>{{0, 0}}, {{1, 0}}, {{1, 1}}, {{0, 1}}}) {
                const int column = part % kParts + right;
                const int row = part / kParts + down;
                const float light = static_cast<float>(puff.grey) / 255;
                const float alpha = static_cast<float>(PuffSprite().Sample(puff.frame, double(column) / kParts,
                    double(row) / kParts) * puff.alpha / 255);
                draw.vertices.push_back(DrawThing({{cornerAt(column, row)}, {{light, light, light, alpha}}}, camera)
                    .vertices.front());
            }
        }
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(std::move(draw));
    }
    return frame;
}

class SmokeDrawer {
public:
    explicit SmokeDrawer(GpuSession& session) : session_(session) {
        const auto access = session.EffectAccess();
        CHECK(renderer_.Prepare(access.device, kSceneFormat, access.samples, access.width, access.height, error));
    }
    ~SmokeDrawer() {
        renderer_.Release();
    }

    void Draw(SmokeKind kind, const std::vector<smoke_test::Puff>& puffs, const Camera& camera) {
        if (kind == SmokeKind::Sprites) {
            CHECK(session_.Render(DrawSprites(puffs, camera), error));
            return;
        }
        static const auto sprite = smoke_test::MakeRendererSprite(PuffSprite());
        cse::softsmoke::SoftSmokeFrame frame;
        static_cast<EffectView&>(frame) = camera.view;
        frame.sprite = sprite;
        smoke_test::SetPuffs(puffs, frame);
        CHECK(renderer_.Draw(session_, session_.EffectAccess(), frame, error));
    }

private:
    GpuSession& session_;
    cse::softsmoke::SoftSmokeRenderer renderer_;
};

const char* NameOf(SmokeKind kind) {
    return kind == SmokeKind::Soft ? "soft smoke" : "smoke of sprites";
}

int LightAt(const Picture& picture, int column, int row) {
    const unsigned char* pixel = &picture.bytes[picture.At(column, row)];
    return std::max({pixel[0], pixel[1], pixel[2]});
}

// The part of the picture around the lamp of these tests.
struct Part {
    int left;
    int top;
    int right;
    int bottom;
};
constexpr Part kAroundLamp{400, 160, 560, 320};

// Levels by which the brightest place in the part is above the usual one there.
double StandsOut(const Picture& picture) {
    std::vector<int> lights;
    for (int row = kAroundLamp.top; row < kAroundLamp.bottom; ++row) {
        for (int column = kAroundLamp.left; column < kAroundLamp.right; ++column) {
            lights.push_back(LightAt(picture, column, row));
        }
    }
    const int most = *std::max_element(lights.begin(), lights.end());
    const auto middle = lights.begin() + static_cast<std::ptrdiff_t>(lights.size() / 2);
    std::nth_element(lights.begin(), middle, lights.end());
    return most - *middle;
}

// The most light that the smoke lets through in the part.
double MostThrough(const Picture& picture) {
    int most = 0;
    for (int row = kAroundLamp.top; row < kAroundLamp.bottom; ++row) {
        for (int column = kAroundLamp.left; column < kAroundLamp.right; ++column) {
            most = std::max<int>(most, picture.bytes[picture.At(column, row) + kColors]);
        }
    }
    return most / 255.0;
}

// Levels that a figure changes more with the glow than without it, at the place where that is the most.
int FigureChanges(const Drawn& free, const Drawn& covered) {
    int most = 0;
    for (int row = 0; row < free.result.height; ++row) {
        for (int column = 0; column < free.result.width; ++column) {
            const int with = std::abs(LightAt(free.result, column, row) - LightAt(covered.result, column, row));
            const int without = std::abs(LightAt(free.finished.picture, column, row) -
                LightAt(covered.finished.picture, column, row));
            most = std::max(most, with - without);
        }
    }
    return most;
}

Room RoomWithLamp(const Color& lamp, bool hasFigure) {
    Room room = EmptyRoom();
    room.AddLamp(OnWall(kSmokedLampX, 40, 0, 20, 40), lamp);
    if (hasFigure) {
        // Covers the right half of the lamp, behind the smoke.
        room.later.push_back({OnWall(500, 17, -15, kBottom, 45), kDark});
    }
    return room;
}

// Smoke may not hide a lamp less than it does without the glow, nor show who walks in front of the lamp.
void LampsBehindSmoke() {
    constexpr double kMostShare = 1.25;
    constexpr double kMostLevels = 2;
    // Of thinner smoke the lamp itself is still in plain sight.
    constexpr double kThinnest = 0.9;
    struct Lamp {
        const char* name;
        Color color;
    };
    const Lamp lamps[] = {{"white", kWhite}, {"yellow", {{0.98f, 0.86f, 0.45f, 1}}},
        {"dim grey", {{0.68f, 0.68f, 0.66f, 1}}}, {"dark", {{0.62f, 0.6f, 0.52f, 1}}}};
    ForSampleCounts(kSmokeSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        SmokeDrawer drawer(session);
        const Camera camera = LookAhead(kSmokeSize);
        for (const SmokeKind kind : {SmokeKind::Soft, SmokeKind::Sprites}) {
            for (const Lamp& lamp : lamps) {
                int judged = 0;
                double thickest = 1;
                for (const int alpha : {2, 5, 10, 25, 50, 100, 170, kFullAlpha}) {
                    const std::vector<smoke_test::Puff> puffs = PuffsBeforeWall(kCloudPuffs, alpha);
                    Drawn drawn[2];
                    for (const bool hasFigure : {false, true}) {
                        const Room room = RoomWithLamp(lamp.color, hasFigure);
                        drawn[hasFigure] = DrawView(session, renderer, room, camera, 1, {}, [&]() {
                            drawer.Draw(kind, puffs, camera);
                        });
                        Compare(std::string(NameOf(kind)) + " before a " + lamp.name + " lamp", drawn[hasFigure], room,
                            camera);
                    }
                    const double through = MostThrough(drawn[0].finished.picture);
                    const int figure = FigureChanges(drawn[0], drawn[1]);
                    const std::string name = std::string(NameOf(kind)) + " that lets " + std::to_string(through) +
                        " through, a " + lamp.name + " lamp, " + std::to_string(samples) + " samples";
                    for (const Drawn& view : drawn) {
                        const double without = StandsOut(view.finished.picture);
                        const double with = StandsOut(view.result);
                        std::printf("%s%s: stands out by %.0f levels, %.0f with the glow, figure %+d\n", name.c_str(),
                            &view == &drawn[1] ? ", half covered" : "", without, with, figure);
                        Require(through > kThinnest || (with <= without * kMostShare + 1 &&
                            with <= without + kMostLevels), name + ": the glow brings the lamp back");
                    }
                    Require(through > kThinnest || figure <= kMostLevels, name + ": the glow shows a figure");
                    judged += through <= kThinnest ? 1 : 0;
                    thickest = std::min(thickest, through);
                }
                Require(judged >= 4 && thickest < 0.05, "The smoke of the test is too thin");
            }
        }
    });
}

// Smoke that comes slowly takes the glow little by little and never gives any back.
void ThinSmoke() {
    constexpr int kPuffs = 6;
    constexpr int kMostAlpha = 30;
    constexpr double kMostStep = 0.25; // Of the glow without smoke.
    constexpr double kRise = 0.01;     // The same. The glow of a pixel has only whole levels.
    ForSampleCounts(kSmokeSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        SmokeDrawer drawer(session);
        const Camera camera = LookAhead(kSmokeSize);
        const Room room = RoomWithLamp(kWhite, false);
        const double free = MeanAdded(DrawView(session, renderer, room, camera));
        for (const SmokeKind kind : {SmokeKind::Soft, SmokeKind::Sprites}) {
            double before = 1;
            for (int alpha = 0; alpha <= kMostAlpha; ++alpha) {
                const std::vector<smoke_test::Puff> puffs = PuffsBeforeWall(kPuffs, alpha);
                const Drawn drawn = DrawView(session, renderer, room, camera, 1, {}, [&]() {
                    drawer.Draw(kind, puffs, camera);
                });
                const double share = MeanAdded(drawn) / free;
                std::printf("%s, alpha %d, %u samples: %.3f of the glow\n", NameOf(kind), alpha, samples, share);
                Require(alpha > 0 || share == 1, "smoke that hides nothing changes the glow");
                Require(share <= before + kRise && share >= before - kMostStep, "the glow goes in too large steps");
                before = share;
            }
            Require(before == 0, "smoke leaves a part of the glow");
        }
    });
}

// The alpha of the scene says what the smoke lets through: as much as a white wall behind it shows more than a black
// one.
void SmokeAlpha() {
    struct Limits { // In levels.
        int above;
        int below;
    };
    constexpr Limits kSoft{3, 3};
    // After each sprite the scene rounds its color and its alpha. Weak sprites change only the alpha.
    constexpr Limits kSprites{10, 20};
    ForSampleCounts(kSmokeSize, [&](GpuSession& session, BloomRenderer&, std::uint32_t) {
        SmokeDrawer drawer(session);
        const Camera camera = LookAhead(kSmokeSize);
        const auto draw = [&](SmokeKind kind, int alpha, const Color& wall) {
            CHECK(session.Render(DrawThings({}, camera, true, wall), error));
            FrameSnapshot clear = DrawThings({}, camera, false);
            clear.events.push_back(ClearAlpha(camera.view.viewport, camera));
            CHECK(session.Render(clear, error));
            drawer.Draw(kind, PuffsBeforeWall(kCloudPuffs, alpha), camera);
            return ReadPicture(session);
        };
        for (const int alpha : {5, 40, 120, kFullAlpha}) {
            for (const SmokeKind kind : {SmokeKind::Soft, SmokeKind::Sprites}) {
                const Picture white = draw(kind, alpha, kWhite);
                const Picture black = draw(kind, alpha, {{0, 0, 0, 0}});
                int above = 0;
                int below = 0;
                for (int row = 0; row < white.height; ++row) {
                    for (int column = 0; column < white.width; ++column) {
                        const std::size_t offset = white.At(column, row);
                        const int through = white.bytes[offset] - black.bytes[offset];
                        const int alphaOfScene = white.bytes[offset + kColors];
                        above = std::max(above, alphaOfScene - through);
                        below = std::max(below, through - alphaOfScene);
                    }
                }
                std::printf("%s of alpha %d: %d levels too high, %d too low\n", NameOf(kind), alpha, above,
                    below);
                const Limits& limits = kind == SmokeKind::Soft ? kSoft : kSprites;
                Require(above <= limits.above && below <= limits.below,
                    "the alpha of the scene is not what the smoke lets through");
            }
        }
    });
}

// Lamps that come into view ------------------------------------------------------------------------------------------

constexpr Size kTurningSize{960, 540};

// Lamps that nobody sees behind a wall.
struct HiddenLamps {
    const char* name;
    std::size_t corners;
    int there; // In the first view,
    int entering; // and beside it.
    float radius;
    bool mustFade; // Whether they need so much that the lamp in sight cannot keep its light.
};
constexpr HiddenLamps kLargeHiddenLamps{"large lamps", 4, 0, 100, 150, true};

Room RoomWithHidden(const HiddenLamps& hidden) {
    constexpr float kWallEnd = -20;
    constexpr float kHiddenAway = 400;
    constexpr float kHiddenEnd = -558;
    constexpr float kHiddenThere = -150;
    Room room = EmptyRoom();
    room.AddLamp(OnWall(kFar - kLampAway, 60, 0, 20, 60), kWarmLamp);
    room.world.push_back({OnWall(200, kWallEnd, -500, kBottom, kTop), kWall});
    for (int index = 0; index < hidden.there + hidden.entering; ++index) {
        const float away = kHiddenAway + 0.1f * static_cast<float>(index);
        const float middle = (index < hidden.there ? kHiddenThere : kHiddenEnd) - hidden.radius;
        std::vector<Place> corners;
        for (std::size_t corner = 0; corner < hidden.corners; ++corner) {
            const double angle = 2 * 3.14159265358979323846 * (static_cast<double>(corner) + 0.5) /
                static_cast<double>(hidden.corners);
            corners.push_back({away, middle - hidden.radius * static_cast<float>(std::sin(angle)),
                hidden.radius * static_cast<float>(std::cos(angle))});
        }
        room.lamps.AddPolygon(corners.data(), corners.size());
    }
    return room;
}

// A view that turns to the hidden lamps from picture to picture.
Camera TurnedTo(int picture) {
    constexpr double kTurn = 0.05; // Degrees
    constexpr double kFirstYaw = -0.5;
    Camera camera = LookAhead(kTurningSize);
    const EffectViewport viewport = camera.view.viewport;
    camera.view = bloom_test::LookFrom({{0, 0, 0}}, kFirstYaw - kTurn * picture, 0, kTurningSize.width,
        kTurningSize.height);
    camera.view.viewport = viewport;
    camera.isNextPicture = picture > 0;
    return camera;
}

// While the view turns, lamps that nobody sees come into it behind a wall. No pixel of a lamp in sight jumps, neither
// if they need so little that it keeps its light nor if it has to fade.
void Entering() {
    constexpr int kPictures = 200;
    // 2.5 for the change of the light, and as much for the glow that moves with the lamp while the view turns.
    constexpr int kMostLevels = 5;
    for (const HiddenLamps& test : {HiddenLamps{"small lamps", 4, 740, 100, 2, false},
            HiddenLamps{"round lamps", 32, 11, 4, 2, false}, kLargeHiddenLamps}) {
        GpuSession session;
        CHECK(OpenSession(session, nullptr, error));
        BloomRenderer renderer;
        Resize(session, kTurningSize, kMultisample);
        CHECK(Prepare(renderer, session));
        const Room room = RoomWithHidden(test);
        Drawn last;
        double first = 0;
        int most = 0;
        for (int picture = 0; picture < kPictures; ++picture) {
            Drawn now = DrawView(session, renderer, room, TurnedTo(picture));
            if (picture == 0) {
                first = MeanAdded(now);
            }
            for (std::size_t offset = 0; picture > 0 && offset < now.result.bytes.size(); ++offset) {
                // Not where the edge of something moved over the pixel.
                if (last.finished.picture.bytes[offset] == now.finished.picture.bytes[offset]) {
                    most = std::max(most, std::abs(now.result.bytes[offset] - last.result.bytes[offset]));
                }
            }
            last = std::move(now);
        }
        const double left = MeanAdded(last) / first;
        std::printf("%s enter: at most %d levels from picture to picture, %.3f of the glow is left\n", test.name, most,
            left);
        Require(first > 0, std::string(test.name) + ": the lamp in sight has no glow");
        Require(most <= kMostLevels, std::string(test.name) + ": the glow of the lamp in sight jumps");
        Require(test.mustFade ? left < 0.1 : left > 0.9, std::string(test.name) + " leave another share of the glow");
        renderer.Release();
        session.Shutdown();
    }
}

// A lamp that fades keeps nothing of its light when the view is a new one, or when a view without a glow came between.
void NewView() {
    constexpr int kPictures = 130; // Until the lamp in sight has lost a part of its light.
    constexpr int kFewRows = BloomRenderer::kSmallestView - 1;
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    Resize(session, kTurningSize, kMultisample);
    const Room room = RoomWithHidden(kLargeHiddenLamps);
    const Camera next = TurnedTo(kPictures);
    CHECK(Prepare(renderer, session));
    const Drawn anew = DrawView(session, renderer, room, next);

    const auto fade = [&] {
        renderer.Release();
        CHECK(Prepare(renderer, session));
        for (int picture = 0; picture < kPictures; ++picture) {
            DrawView(session, renderer, room, TurnedTo(picture));
        }
    };
    fade();
    const Drawn faded = DrawView(session, renderer, room, next);
    std::printf("the glow adds %.4f levels while it fades, %.4f in a new view\n", MeanAdded(faded), MeanAdded(anew));
    Require(MeanAdded(faded) > MeanAdded(anew) + 0.01, "no lamp fades");

    Camera cut = next;
    cut.isNextPicture = false;
    Require(DrawView(session, renderer, room, cut).result.bytes == anew.result.bytes,
        "a new view remembers the light of the last one");
    fade();
    DrawView(session, renderer, room, next, 0);
    Require(DrawView(session, renderer, room, next).result.bytes == anew.result.bytes,
        "the light is remembered through a view without a glow");
    fade();
    Camera low = next;
    low.view.viewport.height = kFewRows;
    DrawView(session, renderer, room, low);
    Require(DrawView(session, renderer, room, next).result.bytes == anew.result.bytes,
        "the light is remembered through a view that is too small");
    renderer.Release();
    session.Shutdown();
}

// Fog -----------------------------------------------------------------------------------------------------------------

constexpr int kGridColumns = 5;
constexpr int kGridRows = 4;
constexpr int kGridLayers = fog_test::Slices + 1; // The last one is the sky's.
constexpr int kGridFogDensity = 800; // In millionths.

// The sum up to the end of a slice: light from 0 to 255 and the share that is taken. It differs from cell to cell. The
// share of matched fog only follows the depth.
std::array<float, 4> FogInGrid(int column, int row, int layer, bool isFree) {
    const double depth = fog_test::SliceDepth(std::min(layer, fog_test::Slices - 1));
    const double taken = 1 - (isFree ? std::exp(-depth / (600.0 + 150 * column)) :
        fog_test::FlatShare(kGridFogDensity / double(cse::fog::kDensityScale), depth));
    const double light = (120.0 + 20 * row) * taken;
    return {{static_cast<float>(light), static_cast<float>(light * 0.9), static_cast<float>(light * 0.8),
        static_cast<float>(taken)}};
}

// For positive numbers that a half float can hold without a leading zero, and for 0.
std::uint16_t ToHalf(float value) {
    constexpr std::uint32_t kExponentShift = 112u << 23; // Between the two biases.
    constexpr unsigned kDroppedBits = 13;
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits <= kExponentShift ? std::uint16_t{0} : static_cast<std::uint16_t>(
        (bits - kExponentShift + (1u << (kDroppedBits - 1))) >> kDroppedBits);
}

double FromHalf(std::uint16_t half) {
    constexpr int kFractionBits = 10;
    constexpr int kBias = 15;
    return half == 0 ? 0 : std::ldexp(1 + (half & 1023) / 1024.0, (half >> kFractionBits) - kBias);
}

// A grid as VolumetricFogRenderer leaves one for a view, in a map with the same light everywhere.
class TestGrid {
public:
    TestGrid(GpuSession& session, bool isFree) : device_(session.EffectAccess().device), isFree_(isFree) {
        constexpr std::uint8_t kSun = 51;
        constexpr std::uint8_t kSky = 204;
        fog_.kind = isFree ? cse::fog::Kind::Free : cse::fog::Kind::Matched;
        fog_.density = kGridFogDensity;
        map_.sun.usable = true;
        map_.sun.direction[0] = 1.0f;
        map_.sunGrid = EvenLight(kSun);
        map_.skyGrid = EvenLight(kSky);
        for (int layer = 0; layer < kGridLayers; ++layer) {
            for (int row = 0; row < kGridRows; ++row) {
                for (int column = 0; column < kGridColumns; ++column) {
                    for (const float value : FogInGrid(column, row, layer, isFree)) {
                        values_.push_back(ToHalf(value));
                    }
                }
            }
        }
        grid_ = MakeVolume(device_, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, {kGridColumns, kGridRows, kGridLayers},
            values_.data(), values_.size() * sizeof(values_[0]));
        sun_ = MakeVolume(device_, map_.sunGrid);
        sky_ = MakeVolume(device_, map_.skyGrid);
        sampler_ = MakeLinearSampler(device_);
    }
    ~TestGrid() {
        SDL_ReleaseGPUSampler(device_, sampler_);
        for (auto* texture : {grid_, sun_, sky_}) {
            SDL_ReleaseGPUTexture(device_, texture);
        }
    }
    TestGrid(const TestGrid&) = delete;
    TestGrid& operator=(const TestGrid&) = delete;

    SceneFog ForView(const EffectView& view) const {
        const EffectViewport& viewport = view.viewport;
        SceneFog fog;
        fog.grid = grid_;
        fog.sunGrid = sun_;
        fog.skyGrid = sky_;
        fog.sampler = sampler_;
        fog.constants.viewport = {{static_cast<float>(viewport.x), static_cast<float>(viewport.y),
            1.0f / static_cast<float>(viewport.width), 1.0f / static_cast<float>(viewport.height)}};
        fog.fill = MakeFillConstants(fog_, map_, {ToVec(view.eye), ToVec(view.forward),
            ToVec(view.right) * view.tanHalfWidth, ToVec(view.up) * view.tanHalfHeight, kGridColumns, kGridRows});
        return fog;
    }

    // Between the middles of four cells at the last slice in front of the depth, and from there on along the ray.
    bloom_test::Haze Read(double x, double y, double depth, const EffectView& view) const {
        const double across = (x - view.viewport.x) / view.viewport.width;
        const double down = (y - view.viewport.y) / view.viewport.height;
        const double places[] = {across * kGridColumns - 0.5, down * kGridRows - 0.5};
        const int sizes[] = {kGridColumns, kGridRows};
        const int slice = fog_test::SliceBefore(depth);
        std::array<double, 4> sum{};
        for (int corner = 0; corner < 4; ++corner) {
            double weight = 1;
            int texel[2];
            for (int axis = 0; axis < 2; ++axis) {
                const double first = std::floor(places[axis]);
                const int isSecond = corner >> axis & 1;
                weight *= isSecond ? places[axis] - first : 1 - places[axis] + first;
                texel[axis] = std::clamp(static_cast<int>(first) + isSecond, 0, sizes[axis] - 1);
            }
            const std::size_t offset = static_cast<std::size_t>((slice * kGridRows + texel[1]) * kGridColumns +
                texel[0]) * sum.size();
            for (std::size_t channel = 0; channel < sum.size(); ++channel) {
                sum[channel] += weight * FromHalf(values_[offset + channel]);
            }
        }
        const fog_test::Vec toward = ToVec(view.forward) +
            ToVec(view.right) * ((across * 2 - 1) * view.tanHalfWidth) +
            ToVec(view.up) * ((1 - down * 2) * view.tanHalfHeight);
        const double length = smoke_test::Length(toward);
        const fog_test::FogReference reference(fog_, map_);
        const fog_test::Haze haze = reference.AddRest({{sum[0], sum[1], sum[2]}, 1 - sum[3]},
            {ToVec(view.eye), toward * (1 / length), 1 / length}, depth);
        const double thickness = view.fog.density * depth;
        const double share = isFree_ ? haze.share : std::exp(-thickness * thickness);
        const double scale = (isFree_ ? 1 : 1 - share) / 255;
        return {{{haze.light.r * scale, haze.light.g * scale, haze.light.b * scale}}, share};
    }

private:
    static fog_test::Vec ToVec(const float (&values)[3]) {
        return {values[0], values[1], values[2]};
    }

    SDL_GPUDevice* device_;
    bool isFree_;
    cse::fog::Fog fog_;
    cse::volfog::FogMap map_;
    SDL_GPUTexture* grid_ = nullptr;
    SDL_GPUTexture* sun_ = nullptr;
    SDL_GPUTexture* sky_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    std::vector<std::uint16_t> values_;
};

bloom_test::HazeAt FlatHaze(const EffectFog& fog) {
    return [fog](double, double, double depth) {
        const double thickness = fog.density * depth;
        const double share = std::exp(-thickness * thickness);
        return bloom_test::Haze{{{fog.color[0] / 255 * (1 - share), fog.color[1] / 255 * (1 - share),
            fog.color[2] / 255 * (1 - share)}}, share};
    };
}

EffectFog MakeFog(EffectFogKind kind, float light, float density) {
    EffectFog fog;
    fog.kind = kind;
    fog.color[0] = light;
    fog.color[1] = light;
    fog.color[2] = light * 0.9f;
    fog.density = density;
    return fog;
}

// Lamps in fog. It takes its share of their light, and its own brightness never glows.
void Fog() {
    constexpr Size kSize{960, 540};
    const Room room = FullRoom();
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        const std::string count = ", " + std::to_string(samples) + " samples";
        const double without = MeanAdded(DrawView(session, renderer, room, LookAhead(kSize)));
        struct Flat {
            const char* name;
            EffectFog fog;
            double least; // Of the glow without fog.
            double most;
        };
        for (const Flat& test : {Flat{"thin fog", MakeFog(EffectFogKind::Flat, 120, 0.0008f), 0.4, 0.95},
            Flat{"bright fog", MakeFog(EffectFogKind::Flat, 240, 0.0016f), 0.05, 0.8},
            Flat{"thick bright fog", MakeFog(EffectFogKind::Flat, 255, 0.02f), 0, 0}}) {
            Camera camera = LookAhead(kSize);
            camera.view.fog = test.fog;
            camera.isFogged = true;
            Room foggy = room;
            // The lamp over the eye is too near for any fog.
            if (test.most == 0) {
                foggy.lamps = {};
                for (const Thing& thing : room.world) {
                    if (thing.corners[0][0] == kFar - kLampAway) {
                        foggy.lamps.AddPolygon(thing.corners.data(), thing.corners.size());
                    }
                }
            }
            const Drawn drawn = DrawView(session, renderer, foggy, camera);
            Compare(test.name + count, drawn, foggy, camera, FlatHaze(test.fog));
            const double share = MeanAdded(drawn) / without;
            std::printf("%s leaves %.3f of the glow\n", test.name, share);
            Require(share >= test.least && share <= test.most, std::string(test.name) + " has another glow");
        }
        for (const EffectFogKind kind : {EffectFogKind::Matched, EffectFogKind::Free}) {
            const TestGrid grid(session, kind == EffectFogKind::Free);
            for (const EffectViewport& viewport : {EffectViewport{0, 0, 960, 540}, EffectViewport{200, 90, 640, 400}}) {
                Camera camera = LookAhead(kSize, viewport);
                camera.view.fog = MakeFog(kind, 120, kGridFogDensity / static_cast<float>(cse::fog::kDensityScale));
                const char* name = kind == EffectFogKind::Free ? "free fog" : "matched fog";
                Compare(name + count, DrawView(session, renderer, room, camera, 1, grid.ForView(camera.view)), room,
                    camera, [&](double x, double y, double depth) { return grid.Read(x, y, depth, camera.view); });
                // The flat fog that takes the place of a missing grid.
                Compare(std::string(name) + " without a grid" + count, DrawView(session, renderer, room, camera), room,
                    camera, FlatHaze(camera.view.fog));
            }
            CHECK(session.Finish(error));
        }
    });
}

// Each lamp of the room gives light, except for the one that turns its back.
void EveryLamp() {
    constexpr Size kSize{1366, 768};
    constexpr double kLeast = 0.0005; // Levels, for all pixels together.
    const Room full = FullRoom();
    constexpr std::size_t kTurned = 9;
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        const Camera camera = LookAhead(kSize);
        for (std::size_t lamp = 0; lamp < full.lamps.lamps.size(); ++lamp) {
            Room room = full;
            room.lamps.lamps = {full.lamps.lamps[lamp]};
            const std::string name = "lamp " + std::to_string(lamp) + ", " + std::to_string(samples) + " samples";
            const Drawn drawn = DrawView(session, renderer, room, camera);
            Compare(name, drawn, room, camera);
            const double added = MeanAdded(drawn);
            std::printf("%s adds %.4f levels\n", name.c_str(), added);
            Require((added > kLeast) == (lamp != kTurned), name + " gives light or none by mistake");
        }
    });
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

// Pictures that stay byte for byte.
void Unchanged() {
    constexpr Size kSize{960, 540};
    constexpr float kLampX = kFar - kLampAway;
    const Room full = FullRoom();
    // Bright walls, sky, players, sprites, flashes and the weapon are no lamps.
    Room noLamps = full;
    noLamps.lamps = {};
    // The list has lamps, but the view shows none of them.
    Room unseen = EmptyRoom();
    unseen.AddLamp(OnWall(-50, 40, 0, 20, 40), kWhite);
    unseen.AddLamp(OnWall(300, 520, 480, 20, 40), kWhite);
    const std::vector<Place> turned = OnWall(400, 60, 40, -20, 0);
    unseen.AddLamp({turned.rbegin(), turned.rend()}, kWhite);
    unseen.AddLamp(OnWall(kLampX, 40, 39.5f, 0, 60), kWhite);
    // Never drawn, with corners that are no numbers or no polygon.
    const std::vector<Place> broken{{{kFar, std::nanf(""), 0}}, {{kFar, 10, 0}}, {{kFar, 10, 10}}};
    unseen.lamps.AddPolygon(broken.data(), broken.size());
    unseen.lamps.AddPolygon(broken.data() + 1, 2);
    unseen.lamps.AddDisc({{kFar, 0, 0}}, std::nanf(""), {{1, 1, 1}});
    unseen.lamps.AddDisc({{-kFar, 0, 0}}, 10, {{1, 1, 1}});
    // Switched off, so darker than any lamp that gives light.
    Room darkLamps = EmptyRoom();
    darkLamps.AddLamp(OnWall(kLampX, 40, 0, 20, 40), {{0.54f, 0.54f, 0.54f, 1}});
    darkLamps.AddLamp(OnWall(kLampX, -40, -80, 20, 40), {{0.5f, 0.6f, 0.2f, 1}});
    struct Case {
        const char* name;
        const Room& room;
        float strength;
        bool drawsNothing;
    };
    const std::vector<Case> cases{{"strength 0", full, 0, true}, {"no lamps", noLamps, 1, true},
        {"lamps out of sight", unseen, 1, true}, {"dark lamps", darkLamps, 1, false}};
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t) {
        session.EnableDiagnostics(true);
        const Camera camera = LookAhead(kSize);
        for (const Case& test : cases) {
            const Drawn drawn = DrawView(session, renderer, test.room, camera, test.strength);
            Require(drawn.result.bytes == drawn.finished.picture.bytes,
                std::string(test.name) + " changed the picture");
            CHECK(session.Render(DrawThings(test.room.world, camera, true), error));
            const Activity before = ActivityOf(session);
            const BloomFrame frame = MakeFrame(camera, test.strength);
            trackTextures = true;
            const std::size_t textures = trackedTextures.size();
            CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, test.room.lamps, error));
            CHECK(renderer.Draw(session, session.EffectAccess(), frame, {}, error));
            const Activity after = ActivityOf(session);
            Require(!test.drawsNothing || (after.passes == before.passes && after.copies == before.copies &&
                after.effects == before.effects && trackedTextures.size() == textures),
                std::string(test.name) + " cost something");
            trackTextures = false;
        }
        // A view that is too small for a glow is no mistake.
        const Camera small = LookAhead(kSize, {10, 10, 63, 400});
        const Drawn drawn = DrawView(session, renderer, full, small);
        Require(drawn.result.bytes == drawn.finished.picture.bytes, "A small view glows");
    });
}

// What is drawn after the glow covers it, and two views in one frame keep their own lamps.
void SceneContinues() {
    constexpr Size kSize{800, 300};
    const std::array<EffectViewport, 2> views{{{0, 0, 400, 300}, {400, 0, 400, 300}}};
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t) {
        const Room room = FullRoom();
        const auto part = [&](std::size_t first, std::size_t end) {
            CHECK(session.Render(DrawThings({}, LookAhead(kSize), true), error));
            for (std::size_t index = first; index < end; ++index) {
                const Camera camera = LookAhead(kSize, views[index]);
                Room other = room;
                if (index == 1) {
                    other.lamps.lamps.erase(other.lamps.lamps.begin(), other.lamps.lamps.begin() + 4);
                }
                const BloomFrame frame = MakeFrame(camera);
                CHECK(session.Render(DrawThings(other.world, camera, false), error));
                CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, other.lamps, error));
                CHECK(session.Render(DrawLater(other, camera), error));
                CHECK(renderer.Draw(session, session.EffectAccess(), frame, {}, error));
            }
            return ReadPicture(session);
        };
        const Picture together = part(0, 2);
        const Picture onlyLeft = part(0, 1);
        const Picture onlyRight = part(1, 2);
        for (int row = 0; row < kSize.height; ++row) {
            for (int column = 0; column < kSize.width; ++column) {
                const std::size_t offset = together.At(column, row);
                const Picture& alone = column < views[1].x ? onlyLeft : onlyRight;
                Require(std::equal(&together.bytes[offset], &together.bytes[offset] + kColors, &alone.bytes[offset]),
                    "Two views disturb each other");
            }
        }
        const Thing cover{OnWall(4.5f, 20, -20, -20, 20), kWhite, Look::Weapon};
        CHECK(session.Render(DrawThings({cover}, LookAhead(kSize), false), error));
        const Picture white = ReadPicture(session);
        Require(std::all_of(white.bytes.begin(), white.bytes.end(), [](unsigned char value) { return value == 255; }),
            "The glow shines through what is drawn after it");
    });
}

// The passes that a view costs.
void Passes() {
    constexpr Size kSize{320, 240};
    constexpr std::uint64_t kDrawPasses = 10;
    const Room full = FullRoom();
    Room late = EmptyRoom();
    late.lamps.AddDisc({{350, 0, 0}}, 5, {{1, 1, 1}});
    ForSampleCounts(kSize, [&](GpuSession& session, BloomRenderer& renderer, std::uint32_t samples) {
        session.EnableDiagnostics(true);
        const Camera camera = LookAhead(kSize);
        const BloomFrame frame = MakeFrame(camera);
        for (const Room* room : std::array<const Room*, 2>{{&full, &late}}) {
            const bool hasEarlyLamps = room == &full;
            std::vector<Picture> pictures;
            for (const SceneOutput output : {SceneOutput::Deferred, SceneOutput::Resolved}) {
                // A pass that resolves the scene, unless the draws of the scene did.
                const std::uint64_t resolves = samples > 1 && output == SceneOutput::Deferred ? 1 : 0;
                CHECK(session.Render(DrawThings(room->world, camera, true), error, output));
                const Activity start = ActivityOf(session);
                CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, room->lamps, error));
                const Activity found = ActivityOf(session);
                CHECK(found.passes - start.passes == (hasEarlyLamps ? 1 + resolves : 0));
                CHECK(found.copies - start.copies == (hasEarlyLamps ? 1 : 0));
                CHECK(session.Render(DrawLater(full, camera), error, output));
                const Activity before = ActivityOf(session);
                CHECK(renderer.Draw(session, session.EffectAccess(), frame, {}, error));
                const Activity after = ActivityOf(session);
                CHECK(after.passes - before.passes == kDrawPasses + resolves && after.copies == before.copies + 1);
                CHECK(after.effects - before.effects == 1);
                pictures.push_back(ReadPicture(session));
            }
            Require(pictures[0].bytes == pictures[1].bytes, "The glow depends on who resolves the scene");
        }
    });
}

// No texture stays when a view of another shape takes its place, and none after the renderer.
void Memory() {
    constexpr std::size_t kTextures = 11; // The one of the fixed parts among them.
    constexpr double kMostBytes = 11 << 20; // Of a view of the usual shape. A wider one needs more, up to the limit.
    constexpr double kMostBytesOfWide = 32 << 20;
    constexpr double kUsualShape = 16.0 / 9;
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    BloomRenderer renderer;
    const Room room = FullRoom();
    trackTextures = true;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Size size : {Size{320, 240}, Size{1280, 720}, Size{1920, 1080}, Size{3840, 2160},
            Size{3440, 1440}, Size{5120, 1440}, Size{6480, 1080}, Size{8192, 1080}}) {
            trackTextures = false;
            Resize(session, size, samples);
            const Camera camera = LookAhead(size);
            const BloomFrame frame = MakeFrame(camera);
            CHECK(session.Render(DrawThings(room.world, camera, true), error));
            trackTextures = true;
            CHECK(Prepare(renderer, session));
            CHECK(renderer.FindLamps(session, session.EffectAccess(), frame, room.lamps, error));
            CHECK(renderer.Draw(session, session.EffectAccess(), frame, {}, error));
            CHECK(trackedTextures.size() == kTextures);
            std::size_t bytes = 0;
            for (const auto& texture : trackedTextures) {
                bytes += texture.second.bytes;
            }
            std::printf("%dx%d: %zu bytes\n", size.width, size.height, bytes);
            const double shape = static_cast<double>(size.width) / size.height;
            CHECK(bytes <= std::min(kMostBytes * std::max(shape / kUsualShape, 1.0), kMostBytesOfWide));
            // Only pipelines depend on the format of the scene.
            const auto textures = trackedTextures;
            const auto access = session.EffectAccess();
            CHECK(renderer.Prepare(access.device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, access.samples, error));
            CHECK(renderer.Prepare(access.device, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, access.samples, error));
            CHECK(renderer.Ready() && trackedTextures.size() == textures.size());
            CHECK(Prepare(renderer, session));
        }
    }
    renderer.Release();
    CHECK(trackedTextures.empty());
    trackTextures = false;
    session.Shutdown();
}

// Everything that can go wrong before and between frames.
void Lifetime() {
    constexpr Size kSize{200, 150};
    constexpr unsigned kTextures = 10;
    constexpr unsigned kPipelines = 5;
    const Room room = FullRoom();
    const Camera camera = LookAhead(kSize);
    const BloomFrame frame = MakeFrame(camera);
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
    const auto find = [&](const BloomFrame& wanted) {
        return renderer.FindLamps(session, session.EffectAccess(), wanted, room.lamps, error);
    };
    const auto draw = [&](const BloomFrame& wanted) {
        return renderer.Draw(session, session.EffectAccess(), wanted, {}, error);
    };
    for (const std::uint32_t samples : {1u, kMultisample}) {
        Resize(session, kSize, samples);
        CHECK(session.Render(DrawThings(room.world, camera, true), error));
        renderer.Release();
        refuses(session, "A search without a renderer", [&] { return find(frame); });
        refuses(session, "A draw without a renderer", [&] { return draw(frame); });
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

    const Picture first = DrawView(session, renderer, room, camera).result;
    refuses(session, "A second draw with the same lamps", [&] { return draw(frame); });
    const std::vector<std::function<void(BloomFrame&)>> mistakes{
        [](BloomFrame& bad) { bad.view.viewport.x = 1; }, [](BloomFrame& bad) { bad.view.viewport.y = -1; },
        [](BloomFrame& bad) { bad.view.viewport.width = 0; }, [](BloomFrame& bad) { bad.view.viewport.height = 151; },
        [](BloomFrame& bad) { bad.view.tanHalfWidth = 0; },
        [](BloomFrame& bad) { bad.view.tanHalfHeight = std::nanf(""); },
        [](BloomFrame& bad) { bad.view.nearPlane = 0; }, [](BloomFrame& bad) { bad.view.farPlane = 4; },
        [](BloomFrame& bad) { bad.view.depthRange[1] = 0; }, [](BloomFrame& bad) { bad.strength = 1.1f; },
        [](BloomFrame& bad) { bad.strength = -0.1f; }, [](BloomFrame& bad) { bad.strength = std::nanf(""); }};
    for (const auto& mistake : mistakes) {
        BloomFrame bad = frame;
        mistake(bad);
        refuses(session, "An unusable search", [&] { return find(bad); });
        CHECK(find(frame));
        refuses(session, "An unusable draw", [&] { return draw(bad); });
    }
    const auto withoutDepth = [&] {
        auto access = session.EffectAccess();
        access.depth = nullptr;
        return access;
    };
    refuses(session, "A search without depth",
        [&] { return renderer.FindLamps(session, withoutDepth(), frame, room.lamps, error); });
    // The lamps of a view of another shape do not count.
    BloomFrame narrow = frame;
    narrow.view.viewport.width /= 2;
    CHECK(find(narrow));
    refuses(session, "A draw with other lamps", [&] { return draw(frame); });
    Require(DrawView(session, renderer, room, camera).result.bytes == first.bytes,
        "A refused frame changed the next one");

    // A view of a new shape cannot make one of its pictures. The next one tries again.
    for (unsigned call = 1; call <= kTextures; ++call) {
        CHECK(find(narrow));
        presentationProbe = {};
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = call;
        error.clear();
        CHECK(!find(frame) && !error.empty());
        presentationProbe = {};
        refuses(session, "A draw after a failed search", [&] { return draw(frame); });
        Require(DrawView(session, renderer, room, camera).result.bytes == first.bytes,
            "A failed search changed the next frame");
    }

    // Other sizes and sample counts, then the first again; then a new device, as after the driver was reset.
    for (int round = 0; round < 2; ++round) {
        for (const std::uint32_t samples : {1u, kMultisample}) {
            for (const int scale : {2, 1}) {
                const Size size{kSize.width * scale, kSize.height * scale};
                Resize(session, size, samples);
                const Camera other = LookAhead(size);
                const Drawn drawn = DrawView(session, renderer, room, other);
                Compare("round " + std::to_string(round), drawn, room, other);
                Require(samples != kMultisample || scale != 1 || drawn.result.bytes == first.bytes,
                    "A new size changed the picture");
            }
        }
        renderer.Release();
        CHECK(!renderer.Ready());
        session.Shutdown();
        CHECK(OpenSession(session, nullptr, error));
        Resize(session, kSize, kMultisample);
        CHECK(Prepare(renderer, session));
    }
    // A renderer goes back while its last frame is still being drawn.
    CHECK(session.Render(DrawThings(room.world, camera, true), error));
    CHECK(find(frame));
    CHECK(session.Render(DrawLater(room, camera), error));
    CHECK(draw(frame));
    renderer.Release();
    Require(ReadPicture(session).bytes == first.bytes, "Releasing the renderer changed its last frame");
    session.Shutdown();
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 19> kModes{{
    {"single", SinglePicture},
    {"multisample", MultisamplePicture},
    {"sample-counts", OtherSampleCounts},
    {"every-lamp", EveryLamp},
    {"sizes", Sizes},
    {"depth-ranges", DepthRanges},
    {"covered", Covered},
    {"lamps-behind-smoke", LampsBehindSmoke},
    {"thin-smoke", ThinSmoke},
    {"smoke-alpha", SmokeAlpha},
    {"large-lamps", LargeLamps},
    {"entering", Entering},
    {"new-view", NewView},
    {"fog", Fog},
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
