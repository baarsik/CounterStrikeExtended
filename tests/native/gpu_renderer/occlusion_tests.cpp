// Ambient occlusion as the renderer draws it, against the formulas in double precision (../ambient_occlusion), and what
// the passes must not do: brighten a pixel, change the depth, touch pixels outside the view or leave half a picture.
#include "ambient_occlusion_renderer.h"
#include "depth_read.h"
#include "fog_volumes.h"
#include "session_fixture.h"
#include "volumetric_fog_renderer.h"

#include "check.h"
#include "fog_reference.h"
#include "occlusion_reference.h"
#include "scene.h"
#include "test_map.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using cse::occlusion::AmbientOcclusionRenderer;
using cse::occlusion::OcclusionFrame;
using cse::occlusion::OcclusionQuality;
using occlusion_test::Brush;
using occlusion_test::Solids;
using smoke_test::Vec;

namespace {

constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr std::size_t kChannels = 4;
constexpr std::size_t kColors = 3; // The last channel is alpha.
constexpr double kNearPlane = 4;
constexpr double kFarPlane = 4096;
constexpr double kLevels = 255;
constexpr std::uint32_t kMultisample = 4;
constexpr double kLargestShade = 0.35; // No pixel loses more of its light.
constexpr int kUsualWidth = 1366;
constexpr int kUsualHeight = 768;
constexpr double kUsualFieldOfView = 90;
// Of the shaded pixels, 99.9 percent may miss by the first number of levels and none by more than the second. Pixels at
// edges that take their near and far samples for one surface miss by 5 and more.
constexpr double kUsualShare = 0.999;
constexpr int kUsualLimit = 1;
constexpr int kMostLevels = 3;
// The mean of all differences, with their signs, in levels, at the usual strength. A shade that is a little too strong
// everywhere misses few pixels by a whole level.
constexpr double kMeanLimit = 0.03;
constexpr std::array<OcclusionQuality, 2> kQualities{{OcclusionQuality::High, OcclusionQuality::Low}};

std::string error;

using Picture = std::vector<unsigned char>;

const char* NameOf(OcclusionQuality quality) {
    return quality == OcclusionQuality::High ? "high" : "low";
}

// World ---------------------------------------------------------------------------------------------------------------

struct Plane {
    Vec normal;
    double distance = 0;
};

// The part of the polygon behind the plane.
std::vector<Vec> Cut(const std::vector<Vec>& polygon, const Plane& plane) {
    std::vector<Vec> result;
    for (std::size_t index = 0; index < polygon.size(); ++index) {
        const Vec& from = polygon[index];
        const Vec& to = polygon[(index + 1) % polygon.size()];
        const double before = Dot(plane.normal, from) - plane.distance;
        const double after = Dot(plane.normal, to) - plane.distance;
        if (before <= 0) {
            result.push_back(from);
        }
        if ((before < 0 && after > 0) || (before > 0 && after < 0)) {
            result.push_back(from + (to - from) * (before / (before - after)));
        }
    }
    return result;
}

std::vector<std::vector<Vec>> FacesOf(const Brush& brush) {
    constexpr double kHalfWorld = 8000;
    std::vector<Plane> planes{{{1, 0, 0}, brush.high.x}, {{0, 1, 0}, brush.high.y}, {{0, 0, 1}, brush.high.z},
        {{-1, 0, 0}, -brush.low.x}, {{0, -1, 0}, -brush.low.y}, {{0, 0, -1}, -brush.low.z}};
    if (brush.isCut) {
        planes.push_back({brush.cut.normal, brush.cut.distance});
    }
    std::vector<std::vector<Vec>> faces;
    for (std::size_t side = 0; side < planes.size(); ++side) {
        const Vec normal = planes[side].normal;
        const Vec other = std::fabs(normal.z) < 0.9 ? Vec{0, 0, 1} : Vec{1, 0, 0};
        const Vec across = Normalized(Cross(normal, other)) * kHalfWorld;
        const Vec along = Cross(normal, across);
        const Vec middle = normal * planes[side].distance;
        std::vector<Vec> face{middle - across - along, middle + across - along, middle + across + along,
            middle - across + along};
        for (std::size_t cut = 0; cut < planes.size(); ++cut) {
            if (cut != side) {
                face = Cut(face, planes[cut]);
            }
        }
        if (face.size() >= 3) {
            faces.push_back(face);
        }
    }
    return faces;
}

// A long hall without a roof: crates in a corner, stairs, a slope, posts and a fence of pickets thinner than a pixel.
Solids Hall() {
    Solids solids;
    solids.Add(occlusion_test::MakeBox({-416, -400, -16}, {3000, 400, 0}));
    solids.Add(occlusion_test::MakeBox({-416, 400, -16}, {3000, 416, 320}));
    solids.Add(occlusion_test::MakeBox({-416, -416, -16}, {3000, -400, 320}));
    solids.Add(occlusion_test::MakeBox({400, 100, 0}, {416, 400, 320}));
    solids.Add(occlusion_test::MakeBox({330, 330, 0}, {394, 394, 64}));
    solids.Add(occlusion_test::MakeBox({250, 340, 0}, {314, 400, 64}));
    solids.Add(occlusion_test::MakeBox({346, 346, 64}, {378, 378, 96}));
    constexpr int kSteps = 10;
    constexpr double kStep = 16;
    for (int step = 0; step < kSteps; ++step) {
        const double x = 100 + kStep * step;
        solids.Add(occlusion_test::MakeBox({x, -400, 0}, {x + kStep, -260, kStep * (step + 1)}));
    }
    solids.Add(occlusion_test::MakeCutBox({-60, 100, 0}, {140, 220, 100}, {-100, 0, 200}, {-60, 100, 0}));
    constexpr int kPosts = 7;
    for (int post = 0; post < kPosts; ++post) {
        const double x = 180 + 30.0 * post;
        solids.Add(occlusion_test::MakeBox({x, -60.0 + 9 * post, 0}, {x + 3, -57.0 + 9 * post, 120}));
    }
    constexpr int kPickets = 40;
    for (int picket = 0; picket < kPickets; ++picket) {
        const double y = -200 + 7.3 * picket;
        solids.Add(occlusion_test::MakeBox({500, y, 0}, {500.4, y + 0.4, 60}));
    }
    return solids;
}

// View ----------------------------------------------------------------------------------------------------------------

struct Sight {
    const char* name;
    Vec eye;
    Vec target;
    double fieldOfView;
};

const std::vector<Sight> kSights{
    {"hall", {-300, 0, 64}, {400, 60, 40}, kUsualFieldOfView},
    {"crates", {180, 230, 64}, {360, 370, 40}, kUsualFieldOfView},
    {"stairs", {60, -190, 64}, {240, -340, 60}, kUsualFieldOfView},
    {"slope", {-140, 40, 90}, {60, 170, 30}, kUsualFieldOfView},
    {"posts", {60, -80, 40}, {500, 10, 30}, 40},
    {"far", {560, 0, 200}, {2600, 60, 0}, 60},
};

struct Camera {
    occlusion_test::Camera look; // Its view is the viewport.
    // Of the scene, and where the view begins in it.
    int width = 0;
    int height = 0;
    int left = 0;
    int top = 0;
    std::array<double, 2> depthRange{{0, 1}};

    double EyeDepth(double stored) const {
        const double share = std::clamp((stored - depthRange[0]) / (depthRange[1] - depthRange[0]), 0.0, 1.0);
        return kFarPlane * kNearPlane / (kFarPlane * (1 - share) + kNearPlane * share);
    }
};

Camera MakeCamera(const Sight& sight, int width, int height, std::uint32_t samples) {
    Camera camera;
    camera.look = occlusion_test::Look(sight.eye, sight.target, width, height, sight.fieldOfView,
        static_cast<int>(samples));
    camera.width = width;
    camera.height = height;
    return camera;
}

using ColorAt = std::function<std::array<float, 4>(std::size_t brush, const Vec& place)>;

// Bright, because then a level more or less of shade is easy to see. Every brush has another alpha.
std::array<float, 4> BrushColor(std::size_t brush, const Vec&) {
    constexpr std::array<std::array<float, 4>, 4> kBrushColors{{{{1, 1, 1, 0.25f}}, {{0.9f, 0.7f, 0.5f, 1}},
        {{0.3f, 0.6f, 1, 0.5f}}, {{0.05f, 0.04f, 0.03f, 0.75f}}}};
    return kBrushColors[brush % kBrushColors.size()];
}

// How the scene looks.
struct Paint {
    ColorAt colorAt = BrushColor;
    SmoothColor smoothColor = SmoothColor::Off;
    EffectFog fog;
};

DrawPacket DrawFace(const std::vector<Vec>& face, std::size_t brush, const Camera& camera, const Paint& paint) {
    const auto& view = camera.look.view;
    DrawPacket draw = Solid(1, 1, 1);
    draw.primitive = Primitive::Polygon;
    draw.raster.viewport = {{camera.left, camera.height - camera.top - view.height, view.width, view.height}};
    draw.raster.depthRange = camera.depthRange;
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.depthFunction = camera.depthRange[0] < camera.depthRange[1] ? Compare::LessEqual :
        Compare::GreaterEqual;
    draw.raster.smoothColor = paint.smoothColor;
    draw.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = paint.fog.kind != EffectFogKind::None;
    draw.raster.fogMode = FogMode::ExponentialSquared;
    draw.raster.fogDensity = paint.fog.density;
    draw.raster.fogColor = {{0, 0, 0, 1}};
    for (std::size_t channel = 0; channel < kColors; ++channel) {
        draw.raster.fogColor[channel] = static_cast<float>(paint.fog.color[channel] / kLevels);
    }
    draw.raster.fogGrid = paint.fog.kind == EffectFogKind::Matched || paint.fog.kind == EffectFogKind::Free ?
        FogGrid::Surface : FogGrid::None;
    draw.projection.values = {};
    draw.projection.values[0] = static_cast<float>(1 / view.tanHalfWidth);
    draw.projection.values[5] = static_cast<float>(1 / view.tanHalfHeight);
    draw.projection.values[10] = static_cast<float>(-(kFarPlane + kNearPlane) / (kFarPlane - kNearPlane));
    draw.projection.values[11] = -1;
    draw.projection.values[14] = static_cast<float>(-2 * kFarPlane * kNearPlane / (kFarPlane - kNearPlane));
    draw.vertices.resize(face.size());
    for (std::size_t index = 0; index < face.size(); ++index) {
        const Vec line = face[index] - camera.look.eye;
        // As seen from the eye: to the right, up and backward.
        draw.vertices[index].position = {{static_cast<float>(Dot(line, camera.look.axes.right)),
            static_cast<float>(Dot(line, camera.look.axes.up)),
            static_cast<float>(-Dot(line, camera.look.axes.forward)), 1}};
        draw.vertices[index].color = paint.colorAt(brush, face[index]);
    }
    return draw;
}

// Clears only the view, as the engine does.
FrameSnapshot DrawScene(const Solids& solids, const Camera& camera, const Paint& paint = {}) {
    constexpr std::array<float, 4> kSky{{0.45f, 0.62f, 0.85f, 0.4f}};
    const auto& view = camera.look.view;
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(camera.width);
    frame.info.height = static_cast<std::uint32_t>(camera.height);
    FrameEvent clear = MakeClear(kClearColor | kClearDepth, kSky);
    clear.clear.depth = camera.depthRange[1];
    if (view.width != camera.width || view.height != camera.height) {
        clear.clear.scissorEnabled = true;
        clear.clear.scissor = {{camera.left, camera.height - camera.top - view.height, view.width, view.height}};
    }
    frame.events.push_back(clear);
    const auto& brushes = solids.Brushes();
    for (std::size_t brush = 0; brush < brushes.size(); ++brush) {
        for (const auto& face : FacesOf(brushes[brush])) {
            FrameEvent event;
            event.drawIndex = frame.draws.size();
            frame.events.push_back(event);
            frame.draws.push_back(DrawFace(face, brush, camera, paint));
        }
    }
    return frame;
}

// The fog of a view, as the frame gets it and as its reference calculates it.
struct FogOfView {
    EffectFog frame;
    // The fog before a pixel of the view.
    std::function<occlusion_test::FogAt(int column, int row)> before;
};

// How a view is shaded.
struct Shading {
    Shading(OcclusionQuality newQuality) : quality(newQuality) {
    }

    OcclusionQuality quality;
    float strength = cse::occlusion::kOcclusionStrength;
    const FogOfView* fog = nullptr;
};

template<typename View>
void DescribeEye(const Camera& camera, View& view) {
    const auto copy = [](const Vec& from, float (&to)[3]) {
        to[0] = static_cast<float>(from.x);
        to[1] = static_cast<float>(from.y);
        to[2] = static_cast<float>(from.z);
    };
    copy(camera.look.eye, view.eye);
    copy(camera.look.axes.forward, view.forward);
    copy(camera.look.axes.right, view.right);
    copy(camera.look.axes.up, view.up);
    view.tanHalfWidth = static_cast<float>(camera.look.view.tanHalfWidth);
    view.tanHalfHeight = static_cast<float>(camera.look.view.tanHalfHeight);
}

OcclusionFrame MakeFrame(const Camera& camera, const Shading& shading) {
    const auto& view = camera.look.view;
    OcclusionFrame frame;
    DescribeEye(camera, frame);
    frame.nearPlane = static_cast<float>(kNearPlane);
    frame.farPlane = static_cast<float>(kFarPlane);
    frame.depthRange[0] = static_cast<float>(camera.depthRange[0]);
    frame.depthRange[1] = static_cast<float>(camera.depthRange[1]);
    frame.viewport = {camera.left, camera.top, view.width, view.height};
    frame.quality = shading.quality;
    frame.strength = shading.strength;
    if (shading.fog) {
        frame.fog = shading.fog->frame;
    }
    return frame;
}

// Pictures ------------------------------------------------------------------------------------------------------------

// Rows from the top.
Picture ReadPicture(GpuSession& session) {
    const auto access = session.EffectAccess();
    const std::size_t rowBytes = access.width * kChannels;
    Picture upsideDown(rowBytes * access.height);
    CHECK(session.ReadPixels(0, 0, static_cast<int>(access.width), static_cast<int>(access.height),
        static_cast<unsigned>(kChannels), 1, upsideDown.data(), error));
    Picture picture(upsideDown.size());
    for (std::size_t row = 0; row < access.height; ++row) {
        std::copy_n(upsideDown.data() + (access.height - 1 - row) * rowBytes, rowBytes,
            picture.data() + row * rowBytes);
    }
    return picture;
}

// Writes the picture if CSE_OCCLUSION_PICTURES names a folder.
void Save(const Picture& picture, const Camera& camera, const std::string& name) {
    const char* folder = SDL_getenv("CSE_OCCLUSION_PICTURES");
    if (!folder || !*folder) {
        return;
    }
    Picture opaque = picture;
    for (std::size_t index = kColors; index < opaque.size(); index += kChannels) {
        opaque[index] = 255;
    }
    SDL_Surface* surface = SDL_CreateSurfaceFrom(camera.width, camera.height, SDL_PIXELFORMAT_RGBA32, opaque.data(),
        camera.width * static_cast<int>(kChannels));
    CHECK(surface);
    CHECK(SDL_SavePNG(surface, (std::string(folder) + "/" + name + ".png").c_str()));
    SDL_DestroySurface(surface);
}

void Require(bool condition, const std::string& message) {
    if (!condition) {
        Fail(message);
    }
}

bool Prepare(AmbientOcclusionRenderer& renderer, GpuSession& session,
    OcclusionQuality quality = OcclusionQuality::High) {
    const auto access = session.EffectAccess();
    return renderer.Prepare(access.device, kSceneFormat, access.samples, access.width, access.height, quality, error);
}

void Shade(GpuSession& session, AmbientOcclusionRenderer& renderer, const Camera& camera, const Shading& shading) {
    CHECK(renderer.Draw(session, session.EffectAccess(), MakeFrame(camera, shading), error));
}

std::size_t PixelOf(const Camera& camera, int column, int row) {
    return (static_cast<std::size_t>(camera.top + row) * static_cast<std::size_t>(camera.width) +
        static_cast<std::size_t>(camera.left + column)) * kChannels;
}

// What the renderer had when it shaded the scene.
struct Scene {
    std::vector<float> depths;
    Picture picture;
};

Scene ReadScene(GpuSession& session) {
    Scene scene;
    scene.depths = ReadDepthSamples(session, error);
    scene.picture = ReadPicture(session);
    return scene;
}

using CalculateRow = std::function<void(const occlusion_test::Occlusion& occlusion, int row)>;

// Calls back for every row of the view, on several threads.
void Calculate(const Camera& camera, const std::vector<float>& depths, const Shading& shading,
    const CalculateRow& calculateRow) {
    constexpr int kBandRows = 96;
    const auto& view = camera.look.view;
    const occlusion_test::SceneDepth depthAt = [&](int x, int y, int sample) {
        const std::size_t pixel = PixelOf(camera, x, y) / kChannels;
        return camera.EyeDepth(depths[pixel * kSamplesPerTexel + static_cast<std::size_t>(sample)]);
    };
    occlusion_test::Constants constants;
    constants.strength = shading.strength;
    const auto kind = shading.quality == OcclusionQuality::High ? occlusion_test::Quality::High :
        occlusion_test::Quality::Low;
    smoke_test::InParallel((view.height + kBandRows - 1) / kBandRows, [&](int band) {
        const int top = band * kBandRows;
        const int bottom = std::min(top + kBandRows, view.height);
        const occlusion_test::Occlusion occlusion(view, kind, constants, depthAt, {0, top, view.width, bottom});
        for (int row = top; row < bottom; ++row) {
            calculateRow(occlusion, row);
        }
    });
}

struct Difference {
    std::size_t shaded = 0; // Pixels that lose light in the calculated picture.
    int usual = 0;          // Of 99.9 percent of them, in levels.
    int most = 0;
    double mean = 0;        // Positive if the picture is too bright.
    double mostMean = 0;    // How far from 0 it may be.
    std::size_t darkest = 0; // Pixels that lose as much as any pixel may.
};

// Compares the picture with the calculated one, and with what no picture may do.
Difference Compare(const std::string& name, const Camera& camera, const Scene& scene, const Picture& picture,
    const Shading& shading) {
    constexpr int kLevelCount = 256;
    constexpr int kUnshaded = -1;
    const auto& view = camera.look.view;
    // The largest difference of each pixel.
    std::vector<int> misses(static_cast<std::size_t>(view.width) * view.height, kUnshaded);
    std::vector<int> sums(static_cast<std::size_t>(view.height));
    std::vector<std::size_t> darkest(sums.size());
    Calculate(camera, scene.depths, shading, [&](const occlusion_test::Occlusion& occlusion, int row) {
        constexpr double kSameShade = 1e-9;
        for (int column = 0; column < view.width; ++column) {
            const unsigned char* before = &scene.picture[PixelOf(camera, column, row)];
            const unsigned char* after = &picture[PixelOf(camera, column, row)];
            const occlusion_test::Cover cover = occlusion.Composite(column, row,
                {{double(before[0]), double(before[1]), double(before[2])}},
                shading.fog ? shading.fog->before(column, row) : nullptr, camera.left, camera.top);
            int miss = cover.drawn ? 0 : kUnshaded;
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                const int expected = static_cast<int>(Blend(before[channel], cover, static_cast<int>(channel)));
                const int difference = std::abs(after[channel] - expected);
                sums[static_cast<std::size_t>(row)] += cover.drawn ? after[channel] - expected : 0;
                miss = difference > 0 ? std::max(miss, difference) : miss;
            }
            darkest[static_cast<std::size_t>(row)] += occlusion.ShadeOf(column, row) <= 1 - kLargestShade + kSameShade;
            misses[static_cast<std::size_t>(row) * view.width + column] = miss;
        }
    });
    std::array<std::size_t, kLevelCount> counts{};
    Difference difference;
    for (const int miss : misses) {
        if (miss != kUnshaded) {
            ++counts[static_cast<std::size_t>(miss)];
            ++difference.shaded;
            difference.most = std::max(difference.most, miss);
        }
    }
    std::size_t within = counts[0];
    while (static_cast<double>(within) < kUsualShare * static_cast<double>(difference.shaded)) {
        within += counts[static_cast<std::size_t>(++difference.usual)];
    }
    difference.mean = std::accumulate(sums.begin(), sums.end(), 0.0) /
        static_cast<double>(std::max<std::size_t>(difference.shaded * kColors, 1));
    difference.mostMean = kMeanLimit * std::max(1.0f, shading.strength / cse::occlusion::kOcclusionStrength);
    difference.darkest = std::accumulate(darkest.begin(), darkest.end(), std::size_t{0});

    // The light of the fog comes back in a second rounding.
    const int mostGained = shading.fog ? 1 : 0;
    std::size_t brighter = 0;
    std::size_t otherAlpha = 0;
    std::size_t outside = 0;
    for (int row = 0; row < camera.height; ++row) {
        for (int column = 0; column < camera.width; ++column) {
            const std::size_t offset = (static_cast<std::size_t>(row) * camera.width + column) * kChannels;
            const bool inside = column >= camera.left && column < camera.left + view.width && row >= camera.top &&
                row < camera.top + view.height;
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                brighter += picture[offset + channel] > scene.picture[offset + channel] + mostGained;
                outside += !inside && picture[offset + channel] != scene.picture[offset + channel];
            }
            otherAlpha += picture[offset + kColors] != scene.picture[offset + kColors];
        }
    }
    std::printf("%s, %s: %zu shaded pixels, 99.9 %% within %d levels, most %d, mean %+.4f\n", name.c_str(),
        NameOf(shading.quality), difference.shaded, difference.usual, difference.most, difference.mean);
    Require(brighter == 0, name + ": " + std::to_string(brighter) + " values got brighter");
    Require(otherAlpha == 0, name + ": the alpha of the scene changed");
    Require(outside == 0, name + ": a pixel outside the view changed");
    return difference;
}

bool IsClose(const Difference& difference) {
    constexpr std::size_t kEnoughForMean = 1000;
    return difference.usual <= kUsualLimit && difference.most <= kMostLevels &&
        (difference.shaded < kEnoughForMean || std::fabs(difference.mean) <= difference.mostMean);
}

// Cases ---------------------------------------------------------------------------------------------------------------

void ComparePicturesAt(std::uint32_t samples) {
    constexpr std::size_t kLeastShadedPart = 50; // One in so many pixels.
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kUsualWidth, kUsualHeight, samples, error));
    CHECK(session.SampleCount() == samples);
    AmbientOcclusionRenderer renderer;
    CHECK(Prepare(renderer, session));
    const Solids solids = Hall();
    bool close = true;
    for (const Sight& sight : kSights) {
        const Camera camera = MakeCamera(sight, kUsualWidth, kUsualHeight, samples);
        const std::string name = std::to_string(samples) + "x-" + sight.name;
        CHECK(session.Render(DrawScene(solids, camera), error));
        const Scene scene = ReadScene(session);
        Save(scene.picture, camera, name + "-off");
        for (const OcclusionQuality quality : kQualities) {
            CHECK(session.Render(DrawScene(solids, camera), error));
            Shade(session, renderer, camera, quality);
            const Picture picture = ReadPicture(session);
            Save(picture, camera, name + "-" + NameOf(quality));
            const Difference difference = Compare(name, camera, scene, picture, quality);
            Require(difference.shaded * kLeastShadedPart > picture.size() / kChannels,
                name + ": too little is shaded to compare");
            close = IsClose(difference) && close;
        }
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The picture differs too much from the calculated one");
}

void SinglePicture() {
    ComparePicturesAt(1);
}

void MultisamplePicture() {
    ComparePicturesAt(kMultisample);
}

// Two and eight samples, where the backend can read them. Every quality takes the first sample there.
void OtherSampleCounts() {
    constexpr int kWidth = 480;
    constexpr int kHeight = 360;
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    const Solids solids = Hall();
    for (const std::uint32_t samples : {2u, 8u}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        if (session.SampleCount() != samples || !session.EffectAccess().depth) {
            std::printf("%u samples are not available\n", samples);
            continue;
        }
        CHECK(Prepare(renderer, session));
        for (const Sight& sight : kSights) {
            const Camera camera = MakeCamera(sight, kWidth, kHeight, samples);
            CHECK(session.Render(DrawScene(solids, camera), error));
            const Scene scene = ReadScene(session);
            for (const OcclusionQuality quality : kQualities) {
                CHECK(session.Render(DrawScene(solids, camera), error));
                Shade(session, renderer, camera, quality);
                const std::string name = std::to_string(samples) + "x-" + sight.name;
                Require(IsClose(Compare(name, camera, scene, ReadPicture(session), quality)),
                    name + ": the picture is wrong");
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Sizes that the texels do not divide evenly, views with so many rows that the texels grow, and views in a part of the
// scene, one after the other with one renderer.
void Sizes() {
    struct Size {
        int width;
        int height;
        EffectViewport viewport;
        std::size_t sight = 1;
    };
    // The last one looks so far that the search would end within a texel.
    const std::vector<Size> sizes{{1, 1, {0, 0, 1, 1}}, {2, 3, {0, 0, 2, 3}}, {97, 75, {0, 0, 97, 75}},
        {129, 64, {0, 0, 129, 64}}, {641, 483, {0, 0, 641, 483}}, {640, 480, {37, 21, 333, 205}},
        {640, 480, {301, 274, 339, 206}}, {300, 1600, {0, 0, 300, 1600}}, {301, 1603, {0, 0, 301, 1603}},
        {301, 1603, {20, 5, 280, 1598}}, {97, 75, {0, 0, 97, 75}},
        {200, 60, {0, 0, 200, 60}, 5}};
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Size& size : sizes) {
            CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height),
                samples, error));
            if (!renderer.Ready()) {
                CHECK(Prepare(renderer, session));
            }
            // Another view that fills the scene, so that something lies around a smaller one. Later sizes reach the
            // renderer only through Draw.
            const Camera around = MakeCamera(kSights[2], size.width, size.height, samples);
            Camera camera = MakeCamera(kSights[size.sight], size.viewport.width, size.viewport.height,
                samples);
            camera.width = size.width;
            camera.height = size.height;
            camera.left = size.viewport.x;
            camera.top = size.viewport.y;
            const std::string name = std::to_string(samples) + "x-" + std::to_string(size.width) + "x" +
                std::to_string(size.height) + "-at-" + std::to_string(size.viewport.x);
            CHECK(session.Render(DrawScene(solids, around), error));
            CHECK(session.Render(DrawScene(solids, camera), error));
            const Scene scene = ReadScene(session);
            for (const OcclusionQuality quality : kQualities) {
                CHECK(session.Render(DrawScene(solids, around), error));
                CHECK(session.Render(DrawScene(solids, camera), error));
                Shade(session, renderer, camera, quality);
                const Picture picture = ReadPicture(session);
                Save(picture, camera, name + "-" + NameOf(quality));
                Require(IsClose(Compare(name, camera, scene, picture, quality)), name + ": the picture is wrong");
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Every depth range that the engine uses, also a reversed one, gives the same shade.
void DepthRanges() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        for (const OcclusionQuality quality : kQualities) {
            Picture usual;
            const std::vector<std::array<double, 2>> ranges{{{0, 1}}, {{0, 0.49999}}, {{1, 0.5}}, {{0, 0.5}}};
            for (const auto& range : ranges) {
                Camera camera = MakeCamera(kSights[0], kWidth, kHeight, samples);
                camera.depthRange = range;
                CHECK(session.Render(DrawScene(solids, camera), error));
                const Scene scene = ReadScene(session);
                CHECK(session.Render(DrawScene(solids, camera), error));
                Shade(session, renderer, camera, quality);
                const Picture picture = ReadPicture(session);
                const std::string name = std::to_string(samples) + "x, depth range " + std::to_string(range[0]) +
                    " to " + std::to_string(range[1]);
                Require(IsClose(Compare(name, camera, scene, picture, quality)), name + ": the picture is wrong");
                if (usual.empty()) {
                    usual = picture;
                    continue;
                }
                std::size_t different = 0;
                for (std::size_t index = 0; index < picture.size(); ++index) {
                    different += std::abs(int(picture[index]) - int(usual[index])) > 1;
                }
                // Rounding moves a few pixels from one side of a threshold to the other.
                Require(different * 1000 <= picture.size(), name + ": the depth range changes the picture");
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Dark walls whose light changes slowly, where steps would show as lines. The shade must not bring back the steps that
// the noise in the colors of the walls hides.
void Gradient() {
    constexpr int kWidth = 1366;
    constexpr int kHeight = 1024;
    constexpr int kBlurRadius = 12;
    constexpr double kBlurDeviation = 3; // Pixels, about what an eye does.
    constexpr double kMostError = 0.10;
    constexpr double kLeastErrorWithoutNoise = 0.15;
    constexpr double kMostShade = 0.98;  // Pixels that keep more of their light do not count.
    constexpr double kLevel = 8;         // Of the walls in the corner.
    constexpr double kLevelLength = 100; // Units in which the light changes by about a level.
    Solids solids;
    solids.Add(occlusion_test::MakeBox({-200, -200, -16}, {200, 200, 0}));
    solids.Add(occlusion_test::MakeBox({200, -200, -16}, {216, 200, 400}));
    solids.Add(occlusion_test::MakeBox({-200, 200, -16}, {216, 216, 400}));
    const auto levelAt = [](const Vec& place) {
        return kLevel + (place.x - 200 + 0.7 * place.z + 0.2 * place.y) / kLevelLength;
    };
    const ColorAt colorAt = [&](std::size_t, const Vec& place) {
        const float color = static_cast<float>(levelAt(place) / kLevels);
        return std::array<float, 4>{{color, color, color, 1}};
    };
    const Sight sight{"corner", {140, 140, 60}, {200, 200, 0}, kUsualFieldOfView};
    std::vector<double> weights;
    for (int offset = -kBlurRadius; offset <= kBlurRadius; ++offset) {
        weights.push_back(std::exp(-offset * offset / (2 * kBlurDeviation * kBlurDeviation)));
    }
    const double total = std::accumulate(weights.begin(), weights.end(), 0.0);
    const auto indexOf = [](int x, int y) {
        return static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x);
    };
    // Mean size of the error after the blur, over the darker pixels.
    const auto seenError = [&](const std::vector<double>& errors, const std::vector<unsigned char>& darker) {
        std::vector<double> rows(errors.size());
        for (int y = 0; y < kHeight; ++y) {
            for (int x = kBlurRadius; x < kWidth - kBlurRadius; ++x) {
                for (int offset = -kBlurRadius; offset <= kBlurRadius; ++offset) {
                    rows[indexOf(x, y)] += weights[static_cast<std::size_t>(offset + kBlurRadius)] / total *
                        errors[indexOf(x + offset, y)];
                }
            }
        }
        double sum = 0;
        std::size_t count = 0;
        for (int y = kBlurRadius; y < kHeight - kBlurRadius; ++y) {
            for (int x = kBlurRadius; x < kWidth - kBlurRadius; ++x) {
                if (!darker[indexOf(x, y)]) {
                    continue;
                }
                double seen = 0;
                for (int offset = -kBlurRadius; offset <= kBlurRadius; ++offset) {
                    seen += weights[static_cast<std::size_t>(offset + kBlurRadius)] / total *
                        rows[indexOf(x, y + offset)];
                }
                sum += std::fabs(seen);
                ++count;
            }
        }
        return sum / static_cast<double>(count);
    };

    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(sight, kWidth, kHeight, samples);
        const FrameSnapshot walls = DrawScene(solids, camera, {colorAt, SmoothColor::Noise, {}});
        CHECK(session.Render(walls, error));
        const Scene scene = ReadScene(session);
        for (const OcclusionQuality quality : kQualities) {
            CHECK(session.Render(walls, error));
            Shade(session, renderer, camera, quality);
            const Picture picture = ReadPicture(session);
            const std::string name = std::to_string(samples) + "x-gradient";
            Save(picture, camera, name + "-" + NameOf(quality));
            Require(IsClose(Compare(name, camera, scene, picture, quality)), name + ": the picture is wrong");
            std::vector<double> errors(indexOf(0, kHeight));
            std::vector<double> errorsWithoutNoise(errors.size());
            std::vector<unsigned char> darker(errors.size());
            Calculate(camera, scene.depths, quality, [&](const occlusion_test::Occlusion& occlusion, int row) {
                for (int column = 0; column < kWidth; ++column) {
                    const std::size_t pixel = indexOf(column, row);
                    // The light is linear, so the mean of the samples is that in the middle of the pixel.
                    const auto place = [&](double x, double y) {
                        const occlusion_test::Hit hit = solids.Trace(camera.look.eye, camera.look.Direction(x, y));
                        return camera.look.eye + camera.look.Direction(x, y) * hit.distance;
                    };
                    const double shade = occlusion.ShadeOf(column, row);
                    const double exact = levelAt(place(column + 0.5, row + 0.5)) * shade;
                    const occlusion_test::Cover cover{true, {}, shade};
                    darker[pixel] = shade < kMostShade;
                    errors[pixel] = picture[pixel * kChannels] - exact;
                    errorsWithoutNoise[pixel] = Blend(scene.picture[pixel * kChannels], cover, 0) - exact;
                }
            });
            const double seen = seenError(errors, darker);
            const double seenWithoutNoise = seenError(errorsWithoutNoise, darker);
            std::printf("%s, %s: error behind a blur %.3f levels, without noise %.3f\n", name.c_str(),
                NameOf(quality), seen, seenWithoutNoise);
            Require(seen <= kMostError, name + ": the steps of the shade show");
            Require(seenWithoutNoise >= kLeastErrorWithoutNoise, name + ": the walls do not test the noise");
        }
    }
    renderer.Release();
    session.Shutdown();
}

// The scene goes on after the shade with the depth that it had, and two views of one frame keep their own shade.
void SceneContinues() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const Solids solids = Hall();
    Solids later;
    later.Add(occlusion_test::MakeBox({-100, -80, 0}, {260, 40, 50}));
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(kSights[0], kWidth, kHeight, samples);
        FrameSnapshot more = DrawScene(later, camera);
        more.events.erase(more.events.begin());

        CHECK(session.Render(DrawScene(solids, camera), error));
        const Scene scene = ReadScene(session);
        CHECK(session.Render(DrawScene(solids, camera), error));
        Shade(session, renderer, camera, OcclusionQuality::High);
        Require(ReadDepthSamples(session, error) == scene.depths, "The shade changed the depth of the scene");
        const Picture shaded = ReadPicture(session);
        CHECK(session.Render(more, error));
        const std::vector<float> depthsAfter = ReadDepthSamples(session, error);
        const Picture after = ReadPicture(session);

        CHECK(session.Render(DrawScene(solids, camera), error));
        CHECK(session.Render(more, error));
        Require(ReadDepthSamples(session, error) == depthsAfter, "The scene goes on with another depth");
        const Picture unshaded = ReadPicture(session);
        std::size_t covered = 0;
        for (std::size_t pixel = 0; pixel < after.size() / kChannels; ++pixel) {
            const float* before = &scene.depths[pixel * kSamplesPerTexel];
            const float* now = &depthsAfter[pixel * kSamplesPerTexel];
            // All samples of a pixel show the new box, or none does.
            bool all = true;
            bool none = true;
            for (std::size_t sample = 0; sample < kSamplesPerTexel; ++sample) {
                all = before[sample] != now[sample] && all;
                none = before[sample] == now[sample] && none;
            }
            const Picture& expected = all ? unshaded : shaded;
            covered += all;
            Require((!all && !none) || std::equal(&after[pixel * kChannels], &after[pixel * kChannels] + kChannels,
                &expected[pixel * kChannels]), "What is drawn after the shade looks wrong");
        }
        Require(covered > 1000, "The box should cover a part of the picture");

        // Side by side in one command buffer, at different qualities, as each alone.
        std::array<Camera, 2> halves;
        std::array<Picture, 2> alone;
        const auto draw = [&](std::size_t index) {
            CHECK(session.Render(DrawScene(solids, halves[index]), error));
            Shade(session, renderer, halves[index], kQualities[index]);
        };
        for (std::size_t index = 0; index < halves.size(); ++index) {
            halves[index] = MakeCamera(kSights[index + 1], kWidth / 2, kHeight, samples);
            halves[index].width = kWidth;
            halves[index].left = static_cast<int>(index) * kWidth / 2;
            draw(index);
            alone[index] = ReadPicture(session);
        }
        draw(0);
        draw(1);
        const Picture both = ReadPicture(session);
        for (std::size_t offset = 0; offset < both.size(); ++offset) {
            const std::size_t index = offset / kChannels % kWidth < kWidth / 2 ? 0 : 1;
            Require(both[offset] == alone[index][offset], "Two views of a frame disturb each other");
        }
    }
    renderer.Release();
    session.Shutdown();
}

// With full strength many pixels reach the limit on the shade, which hardly acts at the usual one. Without strength
// nothing changes.
void Darkest() {
    constexpr int kWidth = 640;
    constexpr int kHeight = 480;
    constexpr std::size_t kLeastDarkest = 500;
    CHECK(cse::occlusion::kOcclusionStrength == static_cast<float>(occlusion_test::Constants{}.strength));
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(kSights[1], kWidth, kHeight, samples);
        CHECK(session.Render(DrawScene(solids, camera), error));
        const Scene scene = ReadScene(session);
        // The noise of the shade and two roundings.
        constexpr int kRounding = 2;
        for (const OcclusionQuality quality : kQualities) {
            const std::string name = std::to_string(samples) + "x-darkest";
            Shading shading = quality;
            shading.strength = 1;
            CHECK(session.Render(DrawScene(solids, camera), error));
            Shade(session, renderer, camera, shading);
            const Picture picture = ReadPicture(session);
            const Difference difference = Compare(name, camera, scene, picture, shading);
            std::printf("%zu pixels have the darkest shade\n", difference.darkest);
            Require(difference.darkest >= kLeastDarkest, name + ": too few pixels reach the limit");
            Require(IsClose(difference), name + ": the picture is wrong");
            for (std::size_t offset = 0; offset < picture.size(); ++offset) {
                Require(picture[offset] >= scene.picture[offset] * (1 - kLargestShade) - kRounding,
                    name + ": a pixel loses more than it may");
            }

            shading.strength = 0;
            CHECK(session.Render(DrawScene(solids, camera), error));
            Shade(session, renderer, camera, shading);
            Require(ReadPicture(session) == scene.picture, name + ": shade without strength changes the picture");
        }
    }
    renderer.Release();
    session.Shutdown();
}

struct Activity {
    std::uint64_t passes;
    std::uint64_t copies;
    std::uint64_t effects;
};

Activity ActivityOf(const GpuSession& session) {
    const auto& counters = session.Diagnostics();
    return {counters.renderPasses, counters.copyPasses, counters.effectDraws};
}

// The passes that a view costs.
void Passes() {
    constexpr int kSize = 256;
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    session.EnableDiagnostics(true);
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kSize, kSize, samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(kSights[0], kSize, kSize, samples);
        for (const OcclusionQuality quality : kQualities) {
            std::vector<Picture> pictures;
            for (const SceneOutput output : {SceneOutput::Deferred, SceneOutput::Resolved}) {
                CHECK(session.Render(DrawScene(solids, camera), error, output));
                const Activity before = ActivityOf(session);
                Shade(session, renderer, camera, quality);
                const Activity after = ActivityOf(session);
                // Depth, search, filter and composite. The last one reads the scene, which a copy gives, or a pass that
                // resolves it unless the draws of the scene did.
                const bool resolves = samples > 1 && output == SceneOutput::Deferred;
                CHECK(after.passes - before.passes == (resolves ? 5 : 4));
                CHECK(after.copies - before.copies == (samples == 1 ? 1u : 0u));
                CHECK(after.effects - before.effects == 1);
                pictures.push_back(ReadPicture(session));
            }
            Require(pictures[0] == pictures[1], "The shade depends on who resolves the scene");
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Fog -----------------------------------------------------------------------------------------------------------------

using cse::fog::Fog;
using cse::fog::Kind;
using cse::volfog::VolumetricFogRenderer;

Fog ServerFog(Kind kind, std::array<int, 3> color, int density) {
    Fog fog;
    fog.kind = kind;
    fog.color = color;
    fog.density = density;
    return fog;
}

// The light of the hall when the sun shines over its walls.
std::shared_ptr<const cse::volfog::FogMap> BakeHall() {
    static constexpr fog_test::Box kOpen{{-416, -416, 0}, {3000, 416, 700}};
    constexpr double kBorder = 64;
    constexpr float kCubes = 16;
    fog_test::TestMap map;
    map.Paint({kOpen.mins - Vec{kBorder, kBorder, 0}, kOpen.maxs + Vec{kBorder, kBorder, kBorder}},
        cse::volfog::SkyContents);
    map.Paint(kOpen, fog_test::OpenContents);
    const Solids solids = Hall();
    for (const Brush& brush : solids.Brushes()) {
        // Thin and sloped ones hardly change the light.
        constexpr double kThin = 10;
        if (!brush.isCut && brush.high.x - brush.low.x > kThin) {
            map.Paint({brush.low, brush.high}, cse::volfog::SolidContents);
        }
    }
    auto copy = map.Copy(kOpen);
    copy.entities = R"({
"classname" "light_environment"
"angle" "70"
"pitch" "-48"
"_light" "255 226 170 150"
})";
    // Its ceiling is enough of a sky, because no draw here reads the layer of the sky.
    const Vec low = kOpen.mins;
    const Vec high = kOpen.maxs;
    for (const Vec& corner : {Vec{low.x, low.y, high.z}, Vec{high.x, low.y, high.z}, Vec{high.x, high.y, high.z},
        Vec{low.x, low.y, high.z}, Vec{high.x, high.y, high.z}, Vec{low.x, high.y, high.z}}) {
        for (const double value : {corner.x, corner.y, corner.z}) {
            copy.skyTriangles.push_back(static_cast<float>(value));
        }
    }
    cse::volfog::FogBake bake(std::move(copy), Fog{}, kCubes, 0);
    auto result = bake.Wait();
    Require(result && result->sun.usable, "The light of the hall was not calculated");
    return result;
}

const std::shared_ptr<const cse::volfog::FogMap>& HallLight() {
    static const std::shared_ptr<const cse::volfog::FogMap> light = BakeHall();
    return light;
}

void PrepareFog(GpuSession& session, VolumetricFogRenderer& renderer) {
    CHECK(renderer.Prepare(session, error));
    CHECK(renderer.SetMap(session, HallLight(), error));
}

struct FogCase {
    const char* name;
    Fog fog;
    bool inGrid;
};

// The dense ones hide everything that is not close to the eye.
const std::vector<FogCase> kFogCases{{"flat", ServerFog(Kind::Matched, {{255, 170, 60}}, 1500), false},
    {"flat-dense", ServerFog(Kind::Matched, {{200, 190, 170}}, 10000), false},
    {"matched", ServerFog(Kind::Matched, {{120, 140, 200}}, 1500), true},
    {"matched-dense", ServerFog(Kind::Matched, {{120, 140, 200}}, 10000), true},
    {"free", ServerFog(Kind::Free, {{150, 190, 140}}, 700), true},
    {"free-dense", ServerFog(Kind::Free, {{110, 125, 175}}, 1000), true}};

// As the engine describes it. Without the grid it is the flat fog that takes its place.
EffectFog DescribeFog(const FogCase& fogCase) {
    const auto flat = cse::fog::ToFlatFog(fogCase.fog);
    EffectFog described;
    described.kind = !fogCase.inGrid ? EffectFogKind::Flat :
        fogCase.fog.kind == Kind::Free ? EffectFogKind::Free : EffectFogKind::Matched;
    for (std::size_t channel = 0; channel < flat.color.size(); ++channel) {
        described.color[channel] = static_cast<float>(flat.color[channel]);
    }
    described.density = flat.density;
    return described;
}

occlusion_test::FogAt FlatFogAt(const Fog& fog) {
    return [flat = cse::fog::ToFlatFog(fog)](double depth) {
        return occlusion_test::Haze{{{double(flat.color[0]), double(flat.color[1]), double(flat.color[2])}},
            fog_test::FlatShare(flat.density, depth)};
    };
}

FogOfView MakeFog(const FogCase& fogCase, const Camera& camera) {
    FogOfView view;
    view.frame = DescribeFog(fogCase);
    if (!fogCase.inGrid) {
        view.before = [at = FlatFogAt(fogCase.fog)](int, int) { return at; };
        return view;
    }
    const auto reference = std::make_shared<fog_test::FogReference>(fogCase.fog, *HallLight());
    view.before = [reference, camera, fog = fogCase.fog](int column, int row) -> occlusion_test::FogAt {
        // Only shaded pixels ask for the fog, and calculating it takes a while.
        auto known = std::make_shared<std::optional<fog_test::FogReference::Column>>();
        return [=](double depth) {
            constexpr double kSmallestHaze = 0.001;
            const Vec toward = camera.look.Direction(column + 0.5, row + 0.5);
            const double length = Length(toward);
            const fog_test::Ray ray{camera.look.eye, toward * (1 / length), 1 / length};
            if (!*known) {
                // Low adds up the light in fewer steps, which makes no difference worth another picture.
                *known = reference->MakeColumn(ray, fog_test::HighSteps);
            }
            const fog_test::Haze haze = reference->ReadColumn(**known, ray, depth);
            const bool isFree = fog.kind == Kind::Free;
            const double scale = isFree ? 1 / std::max(1 - haze.share, kSmallestHaze) : 1;
            return occlusion_test::Haze{{{haze.light.r * scale, haze.light.g * scale, haze.light.b * scale}},
                isFree ? haze.share : fog_test::FlatShare(fog.density / double(cse::fog::kDensityScale), depth)};
        };
    };
    return view;
}

void FillGrid(GpuSession& session, VolumetricFogRenderer& renderer, const Fog& fog, const Camera& camera,
    OcclusionQuality quality) {
    const auto& view = camera.look.view;
    cse::volfog::FogViewFrame frame;
    frame.fog = fog;
    DescribeEye(camera, frame);
    frame.viewport = {camera.left, camera.height - camera.top - view.height, view.width, view.height};
    frame.quality = quality == OcclusionQuality::High ? cse::volfog::FogQualityHigh : cse::volfog::FogQualityLow;
    Require(renderer.Fill(session, frame, error), "The grid was not filled: " + error);
}

// The picture has to look as if the walls had been shaded first and fogged afterwards. Compares the pixels that show
// one surface, whose color without fog is in plain. Gives the levels within which 99.9 percent of them lie, and what a
// shade without regard to the fog would miss.
struct FogDifference {
    double usual = 0;
    double withoutFog = 0;
    std::size_t hidden = 0; // Pixels that show nothing but fog, and the most levels that one of them changes.
    int mostHidden = 0;
};

FogDifference CompareWithShadedWalls(const Camera& camera, const Picture& plain, const Scene& fogged,
    const Picture& picture, const Shading& shading) {
    const auto& view = camera.look.view;
    constexpr double kUnknown = -1;
    std::vector<double> misses(static_cast<std::size_t>(view.width) * view.height, kUnknown);
    std::vector<double> missesWithoutFog(misses.size(), kUnknown);
    std::vector<int> changes(misses.size(), -1);
    // A pixel at the edge of a white area can have samples that were cut at white, too.
    const auto isBesideWhite = [&](int column, int row, std::size_t channel) {
        constexpr int kWhite = 255;
        for (int y = std::max(row - 1, 0); y <= std::min(row + 1, view.height - 1); ++y) {
            for (int x = std::max(column - 1, 0); x <= std::min(column + 1, view.width - 1); ++x) {
                if (fogged.picture[PixelOf(camera, x, y) + channel] == kWhite) {
                    return true;
                }
            }
        }
        return false;
    };
    Calculate(camera, fogged.depths, shading, [&](const occlusion_test::Occlusion& occlusion, int row) {
        constexpr double kOneSurface = 1; // Units
        constexpr double kNothingShows = 0.002; // Of the light of a wall. Half a level.
        for (int column = 0; column < view.width; ++column) {
            const std::size_t offset = PixelOf(camera, column, row);
            const float* depths = &fogged.depths[offset / kChannels * kSamplesPerTexel];
            const auto [least, most] = std::minmax_element(depths, depths + kSamplesPerTexel);
            const double depth = camera.EyeDepth(*least);
            const double shade = occlusion.ShadeOf(column, row);
            if (shade == 1 || std::fabs(camera.EyeDepth(*most) - depth) > kOneSurface) {
                continue;
            }
            const occlusion_test::Haze haze = shading.fog->before(column, row)(depth);
            const std::size_t pixel = static_cast<std::size_t>(row) * view.width + column;
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                if (haze.share <= kNothingShows) {
                    changes[pixel] = std::max(changes[pixel],
                        std::abs(picture[offset + channel] - fogged.picture[offset + channel]));
                }
                // Fog that is cut at white hides what the shade takes.
                if (isBesideWhite(column, row, channel)) {
                    continue;
                }
                const double wanted = plain[offset + channel] * shade * haze.share +
                    haze.color[channel] * (1 - haze.share);
                misses[pixel] = std::max(misses[pixel], std::fabs(picture[offset + channel] - wanted));
                missesWithoutFog[pixel] = std::max(missesWithoutFog[pixel],
                    std::fabs(fogged.picture[offset + channel] * shade - wanted));
            }
        }
    });
    const auto usualOf = [&](std::vector<double>& values) {
        values.erase(std::remove(values.begin(), values.end(), kUnknown), values.end());
        std::sort(values.begin(), values.end());
        Require(!values.empty(), "Nothing to compare in fog");
        return values[static_cast<std::size_t>(kUsualShare * static_cast<double>(values.size() - 1))];
    };
    const auto hidden = changes.size() - static_cast<std::size_t>(std::count(changes.begin(), changes.end(), -1));
    return {usualOf(misses), usualOf(missesWithoutFog), hidden, *std::max_element(changes.begin(), changes.end())};
}

// Shade in every kind of fog, against the calculated picture and against walls that were shaded before the fog.
void PicturesInFog() {
    constexpr int kWidth = 640;
    constexpr int kHeight = 480;
    constexpr EffectViewport kPart{203, 37, 401, 351};
    // The walls without fog, the fog over them and the shaded picture are all rounded.
    constexpr double kShadedWallLimit = 2.25;
    constexpr double kLeastWithoutFog = 2.5;
    constexpr std::size_t kLeastHidden = 100000;
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    std::size_t hidden = 0;
    bool passes = true;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        PrepareFog(session, fogRenderer);
        for (const std::size_t sight : {0, 1, 2}) {
            for (const bool inPart : {false, true}) {
                Camera camera = inPart ? MakeCamera(kSights[sight], kPart.width, kPart.height, samples) :
                    MakeCamera(kSights[sight], kWidth, kHeight, samples);
                if (inPart) {
                    camera.width = kWidth;
                    camera.height = kHeight;
                    camera.left = kPart.x;
                    camera.top = kPart.y;
                }
                CHECK(session.Render(DrawScene(solids, camera), error));
                const Picture plain = ReadPicture(session);
                for (const FogCase& fogCase : kFogCases) {
                    const FogOfView fog = MakeFog(fogCase, camera);
                    for (const OcclusionQuality quality : kQualities) {
                        const std::string name = std::to_string(samples) + "x-" + kSights[sight].name + "-" +
                            fogCase.name + (inPart ? "-in-a-part" : "");
                        if (fogCase.inGrid) {
                            FillGrid(session, fogRenderer, fogCase.fog, camera, quality);
                        }
                        const FrameSnapshot walls = DrawScene(solids, camera,
                            {BrushColor, SmoothColor::Off, fog.frame});
                        CHECK(session.Render(walls, error));
                        const Scene scene = ReadScene(session);
                        // Full strength reaches the darkest shade that is allowed.
                        Shading shading = quality;
                        shading.strength = 1;
                        shading.fog = &fog;
                        CHECK(session.Render(walls, error));
                        Shade(session, renderer, camera, shading);
                        const Picture picture = ReadPicture(session);
                        Save(scene.picture, camera, name + "-off");
                        Save(picture, camera, name + "-" + NameOf(quality));
                        const bool close = IsClose(Compare(name, camera, scene, picture, shading));
                        const FogDifference difference = CompareWithShadedWalls(camera, plain, scene, picture, shading);
                        const bool looksRight = difference.usual <= kShadedWallLimit &&
                            difference.withoutFog >= kLeastWithoutFog && difference.mostHidden <= 1;
                        hidden += difference.hidden;
                        std::printf("%s %s, %s: %.2f levels from fog over shaded walls, %.2f without the fog\n",
                            close && looksRight ? "  ok" : "FAIL", name.c_str(), NameOf(quality), difference.usual,
                            difference.withoutFog);
                        passes = close && looksRight && passes;
                    }
                }
            }
        }
    }
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
    std::printf("%zu pixels show nothing but fog\n", hidden);
    Require(hidden >= kLeastHidden, "Too few pixels show nothing but fog");
    Require(passes, "The shade in fog differs too much from the calculated one");
}

// A wall with crates between two slices of the grid, in dark air that is lit from somewhere on. The shade darkens the
// wall and not the fog, so the light in the air has to add the same with the shade as without.
void LightInFog() {
    constexpr int kWidth = 320;
    constexpr int kHeight = 240;
    constexpr int kSlice = 28; // Near enough for the whole shade.
    constexpr double kThickness = 20;
    constexpr double kCrate = 40;
    constexpr double kStep = 64;
    constexpr int kCratesAtEachSide = 4;
    constexpr double kFieldOfView = 30;
    constexpr double kFarAway = 1000;
    constexpr int kVisible = 50; // Levels
    constexpr int kLeastShade = 10;
    constexpr int kRounding = 4; // Up to one level in each of the four pictures: of the samples and of their mean.
    const FogCase fogCase{"free", SunnyFog(), true};
    FogOfView fog;
    fog.frame = DescribeFog(fogCase);
    Solids solids;
    solids.Add(occlusion_test::MakeBox({0, -kFarAway, -kFarAway}, {kThickness, kFarAway, kFarAway}));
    for (int row = -kCratesAtEachSide; row <= kCratesAtEachSide; ++row) {
        for (int column = -kCratesAtEachSide; column <= kCratesAtEachSide; ++column) {
            const Vec corner{-kThickness, kStep * column, kStep * row};
            solids.Add(occlusion_test::MakeBox(corner, corner + Vec{kThickness, kCrate, kCrate}));
        }
    }
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        CHECK(fogRenderer.Prepare(session, error));
        for (const LitAir& air : LightBetweenSlices(kSlice, kThickness)) {
            const Camera camera = MakeCamera({"wall", {-air.thing, 0, 0}, {0, 0, 0}, kFieldOfView}, kWidth, kHeight,
                samples);
            for (const OcclusionQuality quality : kQualities) {
                Shading shading = quality;
                shading.strength = 1;
                shading.fog = &fog;
                std::array<Picture, 2> plain;
                std::array<Picture, 2> shaded;
                for (const bool lit : {false, true}) {
                    CHECK(fogRenderer.SetMap(session, MapLitBehind(air.light - air.thing, lit), error));
                    FillGrid(session, fogRenderer, fogCase.fog, camera, quality);
                    CHECK(session.Render(DrawScene(solids, camera, {BrushColor, SmoothColor::Off, fog.frame}), error));
                    plain[lit] = ReadPicture(session);
                    Shade(session, renderer, camera, shading);
                    shaded[lit] = ReadPicture(session);
                }
                int light = 0;
                int shade = 0;
                int miss = 0;
                for (std::size_t offset = 0; offset < plain[0].size(); ++offset) {
                    const int added = int(plain[1][offset]) - int(plain[0][offset]);
                    const int addedInShade = int(shaded[1][offset]) - int(shaded[0][offset]);
                    light = std::max(light, std::abs(added));
                    shade = std::max(shade, int(plain[0][offset]) - int(shaded[0][offset]));
                    miss = std::max(miss, std::abs(addedInShade - added));
                }
                const std::string name = std::to_string(samples) + "x, " + NameOf(quality) + ", " + air.name;
                std::printf("%s: %d levels of light, %d of shade, the light is off by %d in the shade\n",
                    name.c_str(), light, shade, miss);
                Require(shade >= kLeastShade, name + ": there is too little shade");
                Require(air.shows ? light >= kVisible : light == 0, name + ": the wall has the wrong fog");
                Require(miss <= kRounding, name + ": the shade has the wrong fog");
            }
        }
    }
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
}

// The grid can be missing, come and go, and every view has fog of its own. Fog costs no pass.
void ChangesInFog() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const Solids solids = Hall();
    const FogCase& matched = kFogCases[2];
    const FogCase& free = kFogCases[4];
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    session.EnableDiagnostics(true);
    AmbientOcclusionRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(kSights[0], kWidth, kHeight, samples);
        const auto drawn = [&](const FogCase* fogCase, OcclusionQuality quality) {
            FogOfView fog;
            Shading shading = quality;
            if (fogCase) {
                fog.frame = DescribeFog(*fogCase);
                shading.fog = &fog;
            }
            CHECK(session.Render(DrawScene(solids, camera), error, SceneOutput::Resolved));
            const Activity before = ActivityOf(session);
            Shade(session, renderer, camera, shading);
            const Activity after = ActivityOf(session);
            CHECK(after.passes - before.passes == 4 && after.effects - before.effects == 1);
            return ReadPicture(session);
        };
        for (const OcclusionQuality quality : kQualities) {
            FogCase flat = matched;
            flat.inGrid = false;
            const Picture plain = drawn(nullptr, quality);
            const Picture inFlat = drawn(&flat, quality);
            Require(inFlat != plain, "Fog should change the shade");
            Require(drawn(&matched, quality) == inFlat, "Without a grid, matched fog should count as flat fog");
            PrepareFog(session, fogRenderer);
            FillGrid(session, fogRenderer, matched.fog, camera, quality);
            Require(drawn(&matched, quality) != inFlat, "The grid should change the shade");
            Require(drawn(&flat, quality) == inFlat, "Flat fog should not read the grid");
            Require(drawn(nullptr, quality) == plain, "A view without fog should not read the grid");
            fogRenderer.Release(session);
            Require(drawn(&matched, quality) == inFlat, "The shade should do without a grid that is gone");
        }

        // Side by side in one command buffer, as each alone.
        PrepareFog(session, fogRenderer);
        const std::array<const FogCase*, 2> cases{{&matched, &free}};
        std::array<Camera, 2> halves;
        std::array<Picture, 2> alone;
        const auto draw = [&](std::size_t index) {
            FogOfView fog;
            fog.frame = DescribeFog(*cases[index]);
            Shading shading = kQualities[index];
            shading.fog = &fog;
            FillGrid(session, fogRenderer, cases[index]->fog, halves[index], kQualities[index]);
            CHECK(session.Render(DrawScene(solids, halves[index], {BrushColor, SmoothColor::Off, fog.frame}), error));
            Shade(session, renderer, halves[index], shading);
        };
        for (std::size_t index = 0; index < halves.size(); ++index) {
            halves[index] = MakeCamera(kSights[index], kWidth / 2, kHeight, samples);
            halves[index].width = kWidth;
            halves[index].left = static_cast<int>(index) * kWidth / 2;
            draw(index);
            alone[index] = ReadPicture(session);
        }
        draw(0);
        draw(1);
        const Picture both = ReadPicture(session);
        for (std::size_t offset = 0; offset < both.size(); ++offset) {
            const std::size_t index = offset / kChannels % kWidth < kWidth / 2 ? 0 : 1;
            Require(both[offset] == alone[index][offset], "Two views in different fog disturb each other");
        }
        fogRenderer.Release(session);
    }
    renderer.Release();
    session.Shutdown();
}

// No texture stays when another size, sample count, quality or format takes its place, and none after the renderer.
void Memory() {
    // One for flat fog, the three small pictures, and the copy of a scene with one sample.
    const auto expected = [](std::uint32_t samples) { return samples == 1 ? std::size_t{5} : std::size_t{4}; };
    const Solids solids = Hall();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    AmbientOcclusionRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample, 1u}) {
        // The last size has more rows of texels when a view fills only a part of it.
        for (const std::array<int, 2>& size : {std::array<int, 2>{{320, 240}}, {{640, 480}}, {{300, 1700}}}) {
            CHECK(session.Resize(static_cast<std::uint32_t>(size[0]), static_cast<std::uint32_t>(size[1]), samples,
                error));
            Camera camera = MakeCamera(kSights[1], size[0], std::min(size[1], 1600), samples);
            camera.height = size[1];
            const FrameSnapshot walls = DrawScene(solids, camera);
            trackTextures = true;
            for (const OcclusionQuality quality : kQualities) {
                CHECK(Prepare(renderer, session, quality));
                CHECK(trackedTextures.size() == expected(samples));
                trackTextures = false;
                CHECK(session.Render(walls, error));
                trackTextures = true;
                Shade(session, renderer, camera, quality);
                CHECK(trackedTextures.size() == expected(samples));
            }
            // The copy of the scene needs its format.
            const auto access = session.EffectAccess();
            const auto textures = trackedTextures;
            CHECK(renderer.Prepare(access.device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, access.samples, access.width,
                access.height, OcclusionQuality::Low, error));
            CHECK(trackedTextures.size() == expected(samples));
            std::size_t kept = 0;
            for (const auto& texture : trackedTextures) {
                const auto before = textures.find(texture.first);
                kept += before != textures.end() && before->second.number == texture.second.number;
            }
            CHECK(kept == expected(kMultisample));
            CHECK(Prepare(renderer, session, OcclusionQuality::Low));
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
    constexpr int kWidth = 200;
    constexpr int kHeight = 150;
    const Solids solids = Hall();
    const Camera camera = MakeCamera(kSights[1], kWidth, kHeight, kMultisample);
    const OcclusionFrame frame = MakeFrame(camera, OcclusionQuality::High);
    const auto drawn = [&](GpuSession& session, AmbientOcclusionRenderer& renderer, const Camera& from) {
        CHECK(session.Render(DrawScene(solids, from), error));
        Shade(session, renderer, from, OcclusionQuality::High);
        return ReadPicture(session);
    };
    const auto refused = [&](GpuSession& session, AmbientOcclusionRenderer& renderer, const GpuEffectAccess& access,
        const OcclusionFrame& bad) {
        const Picture before = ReadPicture(session);
        error.clear();
        Require(!renderer.Draw(session, access, bad, error) && !error.empty(), "A draw should fail with a reason");
        error.clear();
        Require(ReadPicture(session) == before, "A draw that failed changed the scene");
    };
    AmbientOcclusionRenderer renderer;
    CHECK(!renderer.Ready());
    renderer.Release();
    CHECK(!renderer.Prepare(nullptr, kSceneFormat, SDL_GPU_SAMPLECOUNT_1, kWidth, kHeight, OcclusionQuality::High,
        error) && !error.empty());

    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    error.clear();
    CHECK(!Prepare(renderer, session) && !renderer.Ready() && !error.empty());
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(session.Render(DrawScene(solids, camera), error));
        renderer.Release();
        refused(session, renderer, session.EffectAccess(), frame);
        // Every part fails once. Nothing is ready until the last one exists.
        const auto failures = [&](const std::function<void(unsigned)>& failAt) {
            unsigned count = 0;
            for (bool complete = false; !complete;) {
                renderer.Release();
                failAt(count + 1);
                error.clear();
                complete = Prepare(renderer, session);
                failAt(0);
                CHECK(renderer.Ready() == complete);
                CHECK(complete == error.empty());
                count += complete ? 0 : 1;
            }
            return count;
        };
        const unsigned textures = failures([](unsigned call) {
            presentationProbe = {};
            presentationProbe.active = call != 0;
            presentationProbe.allocationsUntilFailure = call;
        });
        const unsigned pipelines = failures([](unsigned call) { pipelinesUntilFailure = call; });
        const unsigned shaders = failures([](unsigned call) { shadersUntilFailure = call; });
        std::printf("%u samples: %u textures, %u pipelines, %u shaders\n", samples, textures, pipelines, shaders);
        CHECK(textures == (samples == 1 ? 5u : 4u));
        CHECK(pipelines == (samples == 1 ? 6u : 8u));
        CHECK(shaders == 2 * pipelines);
    }

    const Picture first = drawn(session, renderer, camera);
    auto noDepth = session.EffectAccess();
    noDepth.depth = nullptr;
    refused(session, renderer, noDepth, frame);
    const std::vector<std::function<void(OcclusionFrame&)>> mistakes{
        [](OcclusionFrame& bad) { bad.viewport.x = 1; }, [](OcclusionFrame& bad) { bad.viewport.y = -1; },
        [](OcclusionFrame& bad) { bad.viewport.width = 0; }, [](OcclusionFrame& bad) { bad.viewport.height = 151; },
        [](OcclusionFrame& bad) { bad.farPlane = bad.nearPlane; }, [](OcclusionFrame& bad) { bad.nearPlane = 0; },
        [](OcclusionFrame& bad) { bad.depthRange[0] = bad.depthRange[1]; },
        [](OcclusionFrame& bad) { bad.tanHalfWidth = 0; },
        [](OcclusionFrame& bad) { bad.tanHalfHeight = std::nanf(""); },
        [](OcclusionFrame& bad) { bad.strength = 1.1f; },
        [](OcclusionFrame& bad) { bad.strength = std::nanf(""); }};
    for (const auto& mistake : mistakes) {
        OcclusionFrame bad = frame;
        mistake(bad);
        refused(session, renderer, session.EffectAccess(), bad);
    }
    // A refused frame leaves nothing half done.
    Require(drawn(session, renderer, camera) == first, "A refused frame changed the next one");

    // A draw at a new size cannot make one of its targets. The next draw tries again.
    for (unsigned call = 1; call <= 3; ++call) {
        CHECK(session.Resize(kWidth * 2, kHeight * 2, kMultisample, error));
        const Camera larger = MakeCamera(kSights[1], kWidth * 2, kHeight * 2, kMultisample);
        CHECK(session.Render(DrawScene(solids, larger), error));
        const Picture scene = ReadPicture(session);
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = call;
        error.clear();
        CHECK(!renderer.Draw(session, session.EffectAccess(), MakeFrame(larger, OcclusionQuality::High), error));
        presentationProbe = {};
        CHECK(!error.empty() && !renderer.Ready());
        Require(ReadPicture(session) == scene, "A draw without its targets changed the scene");
        CHECK(session.Resize(kWidth, kHeight, kMultisample, error));
        CHECK(Prepare(renderer, session));
        Require(drawn(session, renderer, camera) == first, "A failed draw changed the next one");
    }

    // Other sizes, sample counts and qualities, then the first again; then a new device, as after the driver was reset.
    for (int round = 0; round < 2; ++round) {
        for (const std::uint32_t samples : {1u, kMultisample}) {
            for (const int scale : {2, 1}) {
                CHECK(session.Resize(kWidth * scale, kHeight * scale, samples, error));
                const Camera sized = MakeCamera(kSights[1], kWidth * scale, kHeight * scale, samples);
                CHECK(session.Render(DrawScene(solids, sized), error));
                Shade(session, renderer, sized, OcclusionQuality::Low);
                const Picture picture = drawn(session, renderer, sized);
                CHECK(renderer.Ready());
                Require((picture == first) == (samples == kMultisample && scale == 1),
                    "A new size changed the picture");
            }
        }
        renderer.Release();
        CHECK(!renderer.Ready());
        session.Shutdown();
        CHECK(OpenSession(session, nullptr, error));
        CHECK(session.Resize(kWidth, kHeight, kMultisample, error));
        CHECK(Prepare(renderer, session));
    }
    // A renderer goes back while its last frame is still being drawn.
    CHECK(session.Render(DrawScene(solids, camera), error));
    Shade(session, renderer, camera, OcclusionQuality::High);
    renderer.Release();
    Require(ReadPicture(session) == first, "Releasing the renderer changed its last frame");
    session.Shutdown();
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 14> kModes{{
    {"single", SinglePicture},
    {"multisample", MultisamplePicture},
    {"sample-counts", OtherSampleCounts},
    {"sizes", Sizes},
    {"depth-ranges", DepthRanges},
    {"gradient", Gradient},
    {"scene-continues", SceneContinues},
    {"darkest", Darkest},
    {"passes", Passes},
    {"fog", PicturesInFog},
    {"fog-light", LightInFog},
    {"fog-changes", ChangesInFog},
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
