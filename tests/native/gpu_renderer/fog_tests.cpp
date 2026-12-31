// The renderer of volumetric fog over an invented map with sun, shade, a roof with gaps and sky: the grid it fills and
// the pictures of marked draws, compared with the reference of ../volumetric_fog.
#include "fog_reference.h"
#include "sdl_probe.h"
#include "session_fixture.h"
#include "test_map.h"
#include "volumetric_fog_renderer.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <thread>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using cse::volfog::FogMap;
using cse::volfog::FogQualityHigh;
using cse::volfog::FogQualityLow;
using cse::volfog::FogViewFrame;
using cse::volfog::FogViewport;
using cse::volfog::VolumetricFogRenderer;
using fog_test::Box;
using fog_test::Color;
using fog_test::FogReference;
using fog_test::Haze;
using fog_test::Ray;
using fog_test::Vec;

namespace {

constexpr std::size_t kChannels = 4;
constexpr double kWhite = 255.0;
constexpr double kNearPlane = 4.0;
constexpr double kFarPlane = 16384.0;
constexpr int kSkyLayer = 64;
constexpr int kLayers = 65;
constexpr double kNoSky = 65504.0;
constexpr double kShareWithin = 0.999; // Of the pixels that have to keep to a limit.
constexpr std::array<int, 2> kQualities{{FogQualityHigh, FogQualityLow}};

using Picture = std::vector<unsigned char>;
using MapPointer = std::shared_ptr<const FogMap>;

std::string error;

const char* QualityName(int quality) {
    return quality == FogQualityLow ? "Low" : "High";
}

void Require(bool condition, const std::string& what) {
    if (!condition) {
        Fail(what + (error.empty() ? "" : ": " + error));
    }
}

// Calls that can fail -------------------------------------------------------------------------------------------------

// The call after so many successful ones fails.
constexpr int kNever = -1;
int mapsUntilFailure = kNever;
int copiesUntilFailure = kNever;
int formatsUntilFailure = kNever;

bool FailsNow(int& untilFailure) {
    if (untilFailure == kNever) {
        return false;
    }
    if (untilFailure > 0) {
        --untilFailure;
        return false;
    }
    untilFailure = kNever;
    SDL_SetError("fixture failure");
    return true;
}

}

extern "C" void* SDL_MapGPUTransferBuffer(SDL_GPUDevice* device, SDL_GPUTransferBuffer* buffer, bool cycle) {
    if (FailsNow(mapsUntilFailure)) {
        return nullptr;
    }
    return Original<decltype(&SDL_MapGPUTransferBuffer)>("SDL_MapGPUTransferBuffer")(device, buffer, cycle);
}

extern "C" SDL_GPUCopyPass* SDL_BeginGPUCopyPass(SDL_GPUCommandBuffer* command) {
    if (FailsNow(copiesUntilFailure)) {
        return nullptr;
    }
    return Original<decltype(&SDL_BeginGPUCopyPass)>("SDL_BeginGPUCopyPass")(command);
}

extern "C" bool SDL_GPUTextureSupportsFormat(SDL_GPUDevice* device, SDL_GPUTextureFormat format,
    SDL_GPUTextureType type, SDL_GPUTextureUsageFlags usage) {
    if (FailsNow(formatsUntilFailure)) {
        return false;
    }
    return Original<decltype(&SDL_GPUTextureSupportsFormat)>("SDL_GPUTextureSupportsFormat")(device, format, type,
        usage);
}

namespace {

// Work on all processors ----------------------------------------------------------------------------------------------

void ForEachRow(int rows, const std::function<void(int)>& work) {
    const unsigned count = std::max(std::thread::hardware_concurrency(), 1u);
    std::atomic<int> next{0};
    std::vector<std::thread> threads;
    for (unsigned index = 0; index < count; ++index) {
        threads.emplace_back([&]() {
            for (int row = next++; row < rows; row = next++) {
                work(row);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
}

// The map -------------------------------------------------------------------------------------------------------------

// Inside of the map. Its floor is a wall, its other sides show the sky.
constexpr Box kOpen{{-1400, -1100, 0}, {1900, 1100, 800}};
constexpr Color kSkyColor{120, 160, 215};
constexpr const char* kSunnyDay = R"({
"classname" "light_environment"
"angle" "215"
"pitch" "-52"
"_light" "255 226 170 150"
})";

struct Block {
    Box box;
    Color color;
};

std::vector<Block> Blocks() {
    std::vector<Block> blocks{
        {{{-1500, -1200, -64}, {2000, 1200, 0}}, {150, 140, 110}},  // Floor
        {{{-1400, -1100, 0}, {1900, -1060, 320}}, {170, 120, 90}},  // Walls, lower than the sky
        {{{-1400, 1060, 0}, {1900, 1100, 480}}, {160, 130, 100}},
        {{{1860, -1060, 0}, {1900, 1060, 400}}, {120, 130, 140}},
        {{{-1400, -1060, 0}, {-1360, 1060, 260}}, {130, 120, 130}},
        {{{-900, 400, 0}, {-500, 800, 360}}, {190, 180, 160}},      // A house
        {{{200, -700, 0}, {1300, -660, 256}}, {110, 100, 90}},      // A hall, open at both ends
        {{{200, 260, 0}, {1300, 300, 256}}, {100, 110, 90}},
        {{{-300, -500, 0}, {-236, -436, 96}}, {90, 60, 40}},        // Crates
        {{{640, -120, 0}, {704, -56, 64}}, {90, 70, 40}},
    };
    // Its roof has gaps, through which the sun reaches the floor.
    constexpr double kBeam = 160;
    constexpr double kGap = 80;
    for (double x = 200; x < 1300; x += kBeam + kGap) {
        blocks.push_back({{{x, -700, 256}, {std::min(x + kBeam, 1300.0), 300, 288}}, {80, 75, 70}});
    }
    return blocks;
}

// The sides of the open space except its floor, each as two triangles.
std::vector<float> SkyTriangles() {
    const Vec low = kOpen.mins;
    const Vec high = kOpen.maxs;
    const std::array<std::array<Vec, 4>, 5> sides{{
        {{{low.x, low.y, high.z}, {high.x, low.y, high.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}}},
        {{{low.x, low.y, low.z}, {high.x, low.y, low.z}, {high.x, low.y, high.z}, {low.x, low.y, high.z}}},
        {{{low.x, high.y, low.z}, {high.x, high.y, low.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}}},
        {{{low.x, low.y, low.z}, {low.x, high.y, low.z}, {low.x, high.y, high.z}, {low.x, low.y, high.z}}},
        {{{high.x, low.y, low.z}, {high.x, high.y, low.z}, {high.x, high.y, high.z}, {high.x, low.y, high.z}}},
    }};
    std::vector<float> triangles;
    for (const auto& side : sides) {
        for (const std::size_t corner : {0, 1, 2, 0, 2, 3}) {
            for (const double value : {side[corner].x, side[corner].y, side[corner].z}) {
                triangles.push_back(static_cast<float>(value));
            }
        }
    }
    return triangles;
}

MapPointer Bake(const std::string& entities, float cell) {
    constexpr double kSkyThickness = 64;
    const Vec border{kSkyThickness, kSkyThickness, kSkyThickness};
    fog_test::TestMap map;
    map.Paint({kOpen.mins - border, kOpen.maxs + border}, cse::volfog::SkyContents);
    map.Paint(kOpen, fog_test::OpenContents);
    for (const Block& block : Blocks()) {
        map.Paint(block.box, cse::volfog::SolidContents);
    }
    auto copy = map.Copy(kOpen);
    copy.entities = entities;
    copy.skyTriangles = SkyTriangles();
    cse::volfog::FogBake bake(std::move(copy), cse::fog::Fog{}, cell, 0);
    auto result = bake.Wait();
    Require(result != nullptr, "The light of the map was not calculated");
    return result;
}

constexpr float kFineCubes = 16.0f;
constexpr float kCoarseCubes = 32.0f;

const MapPointer& SunnyMap() {
    static const MapPointer map = Bake(kSunnyDay, kFineCubes);
    return map;
}

// Views ---------------------------------------------------------------------------------------------------------------

struct Camera {
    Vec eye;
    smoke_test::Axes axes;
    double tanHalfWidth = 1.0;
    double tanHalfHeight = 1.0;
    // Of the scene, and the part of it that shows the view.
    int width = 0;
    int height = 0;
    FogViewport viewport;

    // Through a place of the view, from 0 to 1 to the right and down. One unit long along the view direction.
    Vec Toward(double across, double down) const {
        return axes.forward + axes.right * ((across * 2.0 - 1.0) * tanHalfWidth) +
            axes.up * ((1.0 - down * 2.0) * tanHalfHeight);
    }

    int Top() const {
        return height - viewport.y - viewport.height;
    }
};

struct View {
    const char* name;
    Vec eye;
    smoke_test::ViewAngles angles;
    // Degrees, as when the view leans to the side.
    double roll = 0.0;
    // Smaller when the view is zoomed.
    double tanHalfWidth = 1.0;
};
constexpr std::array<View, 5> kViews{{
    {"through the hall", {120, -200, 64}, {-4, 3}},
    {"over the yard", {-1200, -900, 120}, {2, 38}},
    {"toward the sun", {1500, 700, 64}, {-28, 217}},
    {"from the roofs", {1700, -900, 460}, {14, 150}},
    {"leaning and zoomed", {-1200, 700, 120}, {-6, 325}, 25.0, 0.6},
}};

constexpr int kWidth = 384;
constexpr int kHeight = 216;

Camera MakeCamera(const View& view, int width = kWidth, int height = kHeight) {
    Camera camera;
    camera.eye = view.eye;
    constexpr double kDegree = 3.14159265358979323846 / 180.0;
    const smoke_test::Axes level = smoke_test::AxesOf(view.angles);
    const double across = std::cos(view.roll * kDegree);
    const double down = std::sin(view.roll * kDegree);
    camera.axes = level;
    camera.axes.right = level.right * across - level.up * down;
    camera.axes.up = level.up * across + level.right * down;
    camera.tanHalfWidth = view.tanHalfWidth;
    camera.tanHalfHeight = camera.tanHalfWidth * height / width;
    camera.width = width;
    camera.height = height;
    camera.viewport = {0, 0, width, height};
    return camera;
}

FogViewFrame MakeFrame(const cse::fog::Fog& fog, const Camera& camera, int quality) {
    const auto copy = [](const Vec& from, float (&to)[3]) {
        to[0] = static_cast<float>(from.x);
        to[1] = static_cast<float>(from.y);
        to[2] = static_cast<float>(from.z);
    };
    FogViewFrame frame;
    frame.fog = fog;
    copy(camera.eye, frame.eye);
    copy(camera.axes.forward, frame.forward);
    copy(camera.axes.right, frame.right);
    copy(camera.axes.up, frame.up);
    frame.tanHalfWidth = static_cast<float>(camera.tanHalfWidth);
    frame.tanHalfHeight = static_cast<float>(camera.tanHalfHeight);
    frame.viewport = camera.viewport;
    frame.quality = quality;
    return frame;
}

cse::fog::Fog ServerFog(cse::fog::Kind kind, int density) {
    cse::fog::Fog fog;
    fog.kind = kind;
    fog.density = density;
    return fog;
}

const char* KindName(const cse::fog::Fog& fog) {
    return fog.kind == cse::fog::Kind::Free ? "Free" : "Matched";
}

std::string Describe(const cse::fog::Fog& fog, int quality, const std::string& view) {
    return std::string(KindName(fog)) + " fog, density " + std::to_string(fog.density) + ", " +
        QualityName(quality) + ", " + view;
}

// Drawing -------------------------------------------------------------------------------------------------------------

struct Face {
    std::array<Vec, 4> corners;
    Vec normal;
    Color color;
};

// Sides of a block differ, so that every edge of the picture shows.
Color SideColor(const Color& color, int side) {
    constexpr double kDarker = 0.08;
    const double light = 1.0 - kDarker * side;
    return {color.r * light, color.g * light, color.b * light};
}

constexpr double Vec::*const kAxes[] = {&Vec::x, &Vec::y, &Vec::z};

std::vector<Face> FacesOf(const std::vector<Block>& blocks) {
    std::vector<Face> faces;
    for (const Block& block : blocks) {
        for (int side = 0; side < 6; ++side) {
            const auto axis = kAxes[side / 2];
            const auto first = kAxes[(side / 2 + 1) % 3];
            const auto second = kAxes[(side / 2 + 2) % 3];
            const bool upper = side % 2 == 1;
            Face face;
            face.normal.*axis = upper ? 1.0 : -1.0;
            face.color = SideColor(block.color, side);
            for (std::size_t corner = 0; corner < face.corners.size(); ++corner) {
                Vec& place = face.corners[corner];
                place.*axis = upper ? block.box.maxs.*axis : block.box.mins.*axis;
                place.*first = corner == 1 || corner == 2 ? block.box.maxs.*first : block.box.mins.*first;
                place.*second = corner >= 2 ? block.box.maxs.*second : block.box.mins.*second;
            }
            faces.push_back(face);
        }
    }
    return faces;
}

enum class Fogged { No, Flat, Grid };

// Corners as seen from the eye: to the right, up and backward.
DrawPacket DrawPolygon(const Camera& camera, const std::vector<Vec>& corners, const Color& color,
    const cse::fog::Fog& fog, Fogged fogged, FogGrid mark) {
    auto draw = Solid(static_cast<float>(color.r / kWhite), static_cast<float>(color.g / kWhite),
        static_cast<float>(color.b / kWhite));
    const auto& viewport = camera.viewport;
    draw.raster.viewport = {{viewport.x, viewport.y, viewport.width, viewport.height}};
    draw.projection.values = {};
    draw.projection.values[0] = static_cast<float>(1.0 / camera.tanHalfWidth);
    draw.projection.values[5] = static_cast<float>(1.0 / camera.tanHalfHeight);
    draw.projection.values[10] = static_cast<float>(-(kFarPlane + kNearPlane) / (kFarPlane - kNearPlane));
    draw.projection.values[11] = -1.0f;
    draw.projection.values[14] = static_cast<float>(-2.0 * kFarPlane * kNearPlane / (kFarPlane - kNearPlane));
    draw.primitive = Primitive::Polygon;
    draw.vertices.resize(corners.size(), draw.vertices.front());
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        draw.vertices[corner].position = {{static_cast<float>(corners[corner].x),
            static_cast<float>(corners[corner].y), static_cast<float>(corners[corner].z), 1.0f}};
    }
    const bool sky = mark == FogGrid::Sky;
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = !sky;
    draw.raster.depthFunction = Compare::LessEqual;
    // The game switches the fog off for the sky.
    draw.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = !sky && fogged != Fogged::No;
    const auto flat = cse::fog::ToFlatFog(fog);
    draw.raster.fogMode = FogMode::ExponentialSquared;
    draw.raster.fogDensity = flat.density;
    draw.raster.fogColor = {{static_cast<float>(flat.color[0] / kWhite), static_cast<float>(flat.color[1] / kWhite),
        static_cast<float>(flat.color[2] / kWhite), 1.0f}};
    draw.raster.fogGrid = fogged == Fogged::Grid ? mark : FogGrid::None;
    return draw;
}

// A surface across the whole view, at one depth.
std::vector<Vec> Across(const Camera& camera, double depth) {
    const double right = camera.tanHalfWidth * depth;
    const double up = camera.tanHalfHeight * depth;
    return {{-right, -up, -depth}, {right, -up, -depth}, {right, up, -depth}, {-right, up, -depth}};
}

std::shared_ptr<const TextureObject> WhiteTexture() {
    auto image = std::make_shared<TextureImage>();
    image->width = 1;
    image->height = 1;
    image->defined = true;
    image->pixels.assign(kChannels, 255);
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = std::move(image);
    texture->sampler.minification = Filter::Nearest;
    texture->sampler.magnification = Filter::Nearest;
    return texture;
}

DrawPacket DrawSky(const Camera& camera, const cse::fog::Fog& fog, Fogged fogged) {
    // The game's sky box stands at a distance that says nothing about the map. It always has one texture.
    constexpr double kBoxDistance = 700.0;
    static const auto kTexture = WhiteTexture();
    auto draw = DrawPolygon(camera, Across(camera, kBoxDistance), kSkyColor, fog, fogged, FogGrid::Sky);
    draw.textures[0].enabled2D = true;
    draw.textures[0].environment = EnvironmentMode::Modulate;
    draw.resources[0].texture2D = kTexture;
    return draw;
}

std::vector<DrawPacket> DrawWorld(const Camera& camera, const cse::fog::Fog& fog, Fogged fogged) {
    static const std::vector<Face> kFaces = FacesOf(Blocks());
    std::vector<DrawPacket> draws{DrawSky(camera, fog, fogged)};
    for (const Face& face : kFaces) {
        if (Dot(camera.eye - face.corners.front(), face.normal) <= 0.0) {
            continue;
        }
        std::vector<Vec> corners;
        for (const Vec& corner : face.corners) {
            const Vec line = corner - camera.eye;
            corners.push_back({Dot(line, camera.axes.right), Dot(line, camera.axes.up),
                -Dot(line, camera.axes.forward)});
        }
        draws.push_back(DrawPolygon(camera, corners, face.color, fog, fogged, FogGrid::Surface));
    }
    return draws;
}

void Render(GpuSession& session, const std::vector<DrawPacket>& draws, bool clear = true) {
    FrameSnapshot frame;
    frame.info.width = session.Extent().width;
    frame.info.height = session.Extent().height;
    if (clear) {
        frame.events.push_back(MakeClear(kClearColor | kClearDepth, {{0, 0, 0, 1}}));
    }
    for (const auto& draw : draws) {
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(draw);
    }
    CHECK(session.Render(frame, error));
}

// Rows from the top.
Picture ReadPicture(GpuSession& session) {
    const auto extent = session.Extent();
    const std::size_t rowBytes = extent.width * kChannels;
    Picture upsideDown(rowBytes * extent.height);
    CHECK(session.ReadPixels(0, 0, static_cast<int>(extent.width), static_cast<int>(extent.height),
        static_cast<unsigned>(kChannels), 1, upsideDown.data(), error));
    Picture picture(upsideDown.size());
    for (std::size_t row = 0; row < extent.height; ++row) {
        std::copy_n(upsideDown.data() + (extent.height - 1 - row) * rowBytes, rowBytes,
            picture.data() + row * rowBytes);
    }
    return picture;
}

// Writes the picture if CSE_FOG_PICTURES names a folder.
void Save(const Picture& picture, const Camera& camera, std::string name) {
    const char* folder = SDL_getenv("CSE_FOG_PICTURES");
    if (!folder || !*folder) {
        return;
    }
    std::replace(name.begin(), name.end(), ' ', '-');
    Picture opaque = picture;
    for (std::size_t index = kChannels - 1; index < opaque.size(); index += kChannels) {
        opaque[index] = 255;
    }
    SDL_Surface* surface = SDL_CreateSurfaceFrom(camera.width, camera.height, SDL_PIXELFORMAT_RGBA32, opaque.data(),
        camera.width * static_cast<int>(kChannels));
    CHECK(surface);
    CHECK(SDL_SavePNG(surface, (std::string(folder) + "/" + name + ".png").c_str()));
    SDL_DestroySurface(surface);
}

Picture DrawPlain(GpuSession& session, const Camera& camera) {
    Render(session, DrawWorld(camera, cse::fog::Fog{}, Fogged::No));
    return ReadPicture(session);
}

Picture DrawFogged(GpuSession& session, VolumetricFogRenderer& renderer, const cse::fog::Fog& fog,
    const Camera& camera, int quality) {
    Require(renderer.Fill(session, MakeFrame(fog, camera, quality), error), "The grid was not filled");
    Render(session, DrawWorld(camera, fog, Fogged::Grid));
    return ReadPicture(session);
}

// Expectations --------------------------------------------------------------------------------------------------------

// What a pixel shows, without fog.
struct Sight {
    bool sky = true;
    double depth = 0.0;
    Color color = kSkyColor;
};

// Where a ray enters a block, or infinity.
double EnterBlock(const Box& box, Vec eye, Vec ray, int& side) {
    double enter = 0.0;
    double leave = std::numeric_limits<double>::infinity();
    for (int index = 0; index < 3; ++index) {
        const auto axis = kAxes[index];
        const double start = eye.*axis;
        const double speed = ray.*axis;
        if (speed == 0.0) {
            if (start <= box.mins.*axis || start >= box.maxs.*axis) {
                return std::numeric_limits<double>::infinity();
            }
            continue;
        }
        const bool rising = speed > 0.0;
        const double from = ((rising ? box.mins.*axis : box.maxs.*axis) - start) / speed;
        const double to = ((rising ? box.maxs.*axis : box.mins.*axis) - start) / speed;
        if (from > enter) {
            enter = from;
            side = index * 2 + (rising ? 0 : 1);
        }
        leave = std::min(leave, to);
    }
    return enter > 0.0 && enter < leave ? enter : std::numeric_limits<double>::infinity();
}

Sight Look(const Camera& camera, Vec ray) {
    static const std::vector<Block> kBlocks = Blocks();
    Sight sight;
    double nearest = std::numeric_limits<double>::infinity();
    for (const Block& block : kBlocks) {
        int side = 0;
        const double depth = EnterBlock(block.box, camera.eye, ray, side);
        if (depth < nearest) {
            nearest = depth;
            sight = {false, depth, SideColor(block.color, side)};
        }
    }
    return sight;
}

// The planar depth at which a ray leaves the open space, or none where that is the floor.
double SkyDepth(Vec eye, Vec ray) {
    double depth = std::numeric_limits<double>::infinity();
    bool floor = false;
    for (int index = 0; index < 3; ++index) {
        const auto axis = kAxes[index];
        const double speed = ray.*axis;
        if (speed != 0.0) {
            const double wall = ((speed > 0.0 ? kOpen.maxs.*axis : kOpen.mins.*axis) - eye.*axis) / speed;
            if (wall < depth) {
                depth = wall;
                floor = index == 2 && speed < 0.0;
            }
        }
    }
    return floor ? kNoSky : depth;
}

Ray MakeRay(const Camera& camera, Vec toward) {
    Ray ray;
    ray.eye = camera.eye;
    ray.direction = smoke_test::Normalized(toward);
    ray.depthPerUnit = 1.0 / smoke_test::Length(toward);
    return ray;
}

// The map knows whether there is a sun; the reference asks the fog.
FogReference MakeReference(cse::fog::Fog fog, const FogMap& map) {
    if (!map.sun.usable) {
        fog.sun = 0;
    }
    return {fog, map};
}

// Some drivers move the corners of a triangle to the nearest sixteenth of a pixel.
constexpr double kCornerRounding = 1.0 / 16.0;

// SwiftShader, the only driver without a graphics card that the tests use with Vulkan, does so. A floor that the view
// grazes is then drawn with the depth of a place beside the pixel, which a small view shows.
bool RoundsCorners(GpuSession& session) {
    const SDL_PropertiesID properties = SDL_GetGPUDeviceProperties(session.EffectAccess().device);
    const char* const name = SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    return SDL_strstr(name, "SwiftShader") != nullptr;
}

// The view grid, calculated.
struct CalculatedGrid {
    int columns = 0;
    int rows = 0;
    std::vector<FogReference::Column> slices;
    std::vector<Haze> sky;
    // Cells whose end depends on how a driver rounds the outline of the sky.
    std::vector<char> atOutline;
    // How far the share in front of the sky moves when a driver rounds the corners of its surfaces. That is much only
    // where the view grazes a surface.
    std::vector<double> skyRounding;

    // Linear between the middles of the cells, for a place from 0 to 1: the finished fog in front of the sky.
    Haze ReadSky(double across, double down) const {
        Haze haze{{}, 0.0};
        Mix(across, down, [&](std::size_t cell, double weight) {
            Add(sky[cell].light, weight, haze.light);
            haze.share += sky[cell].share * weight;
        });
        return haze;
    }

    // The same for the sum of the whole slices in front of a depth. The rest of the way is that of the ray itself.
    Haze Read(const FogReference& reference, const Ray& ray, double across, double down, double depth) const {
        const auto slice = static_cast<std::size_t>(fog_test::SliceBefore(depth));
        FogReference::Sum sum{{}, 0.0};
        Mix(across, down, [&](std::size_t cell, double weight) {
            Add(slices[cell][slice].light, weight, sum.light);
            sum.share += slices[cell][slice].share * weight;
        });
        return reference.AddRest(sum, ray, depth);
    }

private:
    static void Add(const Color& light, double weight, Color& sum) {
        sum.r += light.r * weight;
        sum.g += light.g * weight;
        sum.b += light.b * weight;
    }

    template<typename AddCell>
    void Mix(double across, double down, const AddCell& addCell) const {
        const double x = std::clamp(across * columns - 0.5, 0.0, columns - 1.0);
        const double y = std::clamp(down * rows - 0.5, 0.0, rows - 1.0);
        const int left = std::min(static_cast<int>(x), columns - 2);
        const int top = std::min(static_cast<int>(y), rows - 2);
        for (int corner = 0; corner < 4; ++corner) {
            const int right = corner % 2;
            const int below = corner / 2;
            const double weight = (right ? x - left : 1.0 - (x - left)) * (below ? y - top : 1.0 - (y - top));
            addCell(static_cast<std::size_t>((top + below) * columns + left + right), weight);
        }
    }
};

struct GridSize {
    int columns;
    int rows;
    int steps; // In each slice.
};
constexpr GridSize kLowSize{96, 54, fog_test::LowSteps};
constexpr GridSize kHighSize{160, 90, fog_test::HighSteps};

CalculatedGrid Calculate(const FogReference& reference, const FogMap& map, const Camera& camera, int quality) {
    const GridSize& size = quality == FogQualityLow ? kLowSize : kHighSize;
    CalculatedGrid grid;
    grid.columns = size.columns;
    grid.rows = size.rows;
    const auto toward = [&](double column, double row) {
        return camera.Toward((column + 0.5) / grid.columns, (row + 0.5) / grid.rows);
    };
    const auto cells = static_cast<std::size_t>(grid.columns * grid.rows);
    std::vector<double> depths(cells, kNoSky);
    std::vector<double> nearestDepths(cells, kNoSky);
    std::vector<double> farthestDepths(cells, kNoSky);
    std::vector<char> rounded(cells);
    for (int row = 0; row < grid.rows; ++row) {
        for (int column = 0; column < grid.columns && !map.skyTriangles.empty(); ++column) {
            const auto cell = static_cast<std::size_t>(row * grid.columns + column);
            depths[cell] = SkyDepth(camera.eye, toward(column, row));
            nearestDepths[cell] = depths[cell];
            farthestDepths[cell] = depths[cell];
            for (const double x : {column - kCornerRounding, column + kCornerRounding}) {
                for (const double y : {row - kCornerRounding, row + kCornerRounding}) {
                    const double depth = SkyDepth(camera.eye, toward(x, y));
                    if ((depth < kNoSky) != (depths[cell] < kNoSky)) {
                        rounded[cell] = 1;
                        continue;
                    }
                    nearestDepths[cell] = std::min(nearestDepths[cell], depth);
                    farthestDepths[cell] = std::max(farthestDepths[cell], depth);
                }
            }
        }
    }
    grid.slices.resize(cells);
    grid.sky.resize(cells);
    grid.atOutline.resize(cells);
    grid.skyRounding.resize(cells);
    ForEachRow(grid.rows, [&](int row) {
        for (int column = 0; column < grid.columns; ++column) {
            const auto cell = static_cast<std::size_t>(row * grid.columns + column);
            // The smallest depth among the neighbours counts for a cell without a surface of the sky.
            const bool covered = depths[cell] < kNoSky;
            double end = depths[cell];
            double nearestEnd = nearestDepths[cell];
            double farthestEnd = farthestDepths[cell];
            bool atOutline = rounded[cell] != 0;
            for (int y = std::max(row - 1, 0); y <= std::min(row + 1, grid.rows - 1) && !covered; ++y) {
                for (int x = std::max(column - 1, 0); x <= std::min(column + 1, grid.columns - 1); ++x) {
                    const auto neighbour = static_cast<std::size_t>(y * grid.columns + x);
                    end = std::min(end, depths[neighbour]);
                    nearestEnd = std::min(nearestEnd, nearestDepths[neighbour]);
                    farthestEnd = std::min(farthestEnd, farthestDepths[neighbour]);
                    atOutline = atOutline || rounded[neighbour] != 0;
                }
            }
            if (atOutline) {
                grid.atOutline[cell] = 1;
            }
            const Ray ray = MakeRay(camera, toward(column, row));
            grid.slices[cell] = reference.MakeColumn(ray, size.steps);
            const auto shareAt = [&](double depth) {
                return reference.MakeSkySlice(ray, std::min(depth, fog_test::GridDepth), size.steps).share;
            };
            grid.sky[cell] = reference.MakeSkySlice(ray, std::min(end, fog_test::GridDepth), size.steps);
            grid.skyRounding[cell] = std::max(std::fabs(shareAt(nearestEnd) - grid.sky[cell].share),
                std::fabs(shareAt(farthestEnd) - grid.sky[cell].share));
        }
    });
    return grid;
}

// The unrounded color of each pixel of a view. It is not known where the picture without fog shows another surface:
// there the graphics card rounded an edge to the other side.
struct Expected {
    bool inView = false;
    bool known = false;
    bool sky = false;
    // The same twice, unless the driver rounds corners.
    Color least;
    Color most;
};
using PixelColor = std::function<Color(const Sight&, double, double, Vec)>;

bool SameColor(const Color& first, const Color& second) {
    return first.r == second.r && first.g == second.g && first.b == second.b;
}

// Whether a picture without fog has the color of the surface at a pixel.
bool Shows(const Picture& plain, std::size_t pixel, const Sight& sight) {
    const unsigned char* drawn = plain.data() + pixel * kChannels;
    return std::fabs(drawn[0] - sight.color.r) <= 1.0 && std::fabs(drawn[1] - sight.color.g) <= 1.0 &&
        std::fabs(drawn[2] - sight.color.b) <= 1.0;
}

std::vector<Expected> Calculate(const Camera& camera, const Picture& plain, const PixelColor& color,
    bool roundsCorners) {
    std::vector<Expected> result(static_cast<std::size_t>(camera.width) * camera.height);
    ForEachRow(camera.height, [&](int y) {
        for (int x = 0; x < camera.width; ++x) {
            const double across = (x + 0.5 - camera.viewport.x) / camera.viewport.width;
            const double down = (y + 0.5 - camera.Top()) / camera.viewport.height;
            if (across < 0.0 || across > 1.0 || down < 0.0 || down > 1.0) {
                continue;
            }
            const auto pixel = static_cast<std::size_t>(y) * camera.width + x;
            const Vec toward = camera.Toward(across, down);
            const Sight sight = Look(camera, toward);
            Expected& expected = result[pixel];
            expected.inView = true;
            expected.known = Shows(plain, pixel, sight);
            if (!expected.known) {
                continue;
            }
            expected.sky = sight.sky;
            expected.least = color(sight, across, down, toward);
            expected.most = expected.least;
            for (int corner = 0; corner < 4 && roundsCorners; ++corner) {
                const double right = corner % 2 ? kCornerRounding : -kCornerRounding;
                const double below = corner / 2 ? kCornerRounding : -kCornerRounding;
                const double nearAcross = across + right / camera.viewport.width;
                const double nearDown = down + below / camera.viewport.height;
                const Vec nearToward = camera.Toward(nearAcross, nearDown);
                const Sight nearSight = Look(camera, nearToward);
                if (nearSight.sky != sight.sky || !SameColor(nearSight.color, sight.color)) {
                    continue;
                }
                const Color moved = color(nearSight, nearAcross, nearDown, nearToward);
                expected.least = {std::min(expected.least.r, moved.r), std::min(expected.least.g, moved.g),
                    std::min(expected.least.b, moved.b)};
                expected.most = {std::max(expected.most.r, moved.r), std::max(expected.most.g, moved.g),
                    std::max(expected.most.b, moved.b)};
            }
        }
    });
    return result;
}

PixelColor ThroughGrid(const FogReference& reference, const Camera& camera, const CalculatedGrid& grid) {
    return [&](const Sight& sight, double across, double down, Vec toward) {
        const Ray ray = MakeRay(camera, toward);
        return sight.sky ? reference.OverSky(sight.color, grid.ReadSky(across, down), ray.direction.z) :
            reference.OverSurface(sight.color, grid.Read(reference, ray, across, down, sight.depth), sight.depth);
    };
}

PixelColor Marched(const FogReference& reference, const Camera& camera) {
    constexpr int kSteps = 512;
    return [&](const Sight& sight, double, double, Vec toward) {
        const Ray ray = MakeRay(camera, toward);
        if (sight.sky) {
            return reference.OverSky(sight.color, reference.MarchToSky(ray, SkyDepth(camera.eye, toward), kSteps),
                ray.direction.z);
        }
        return reference.OverSurface(sight.color, reference.March(ray, sight.depth, kSteps), sight.depth);
    };
}

// The fog of the game itself, which leaves the sky alone.
PixelColor ThroughFlatFog(const cse::fog::Fog& fog) {
    const auto flat = cse::fog::ToFlatFog(fog);
    return [flat](const Sight& sight, double, double, Vec) {
        if (sight.sky) {
            return sight.color;
        }
        const double thickness = flat.density * sight.depth;
        const double share = std::exp(-thickness * thickness);
        const auto mix = [share](double surface, double haze) {
            return surface * share + haze * (1.0 - share);
        };
        return Color{mix(sight.color.r, flat.color[0]), mix(sight.color.g, flat.color[1]),
            mix(sight.color.b, flat.color[2])};
    };
}

enum class Part { All, Surfaces, Sky };

// 99.9 percent of the pixels keep to a limit in levels.
void CheckPicture(const std::string& name, const Picture& picture, const std::vector<Expected>& expected, Part part,
    double limit) {
    constexpr double kMostAtEdges = 0.01;
    std::vector<double> differences;
    std::size_t inView = 0;
    std::size_t atEdges = 0;
    for (std::size_t pixel = 0; pixel < expected.size(); ++pixel) {
        const Expected& wanted = expected[pixel];
        inView += wanted.inView;
        atEdges += wanted.inView && !wanted.known;
        if (!wanted.known || (part != Part::All && wanted.sky != (part == Part::Sky))) {
            continue;
        }
        const unsigned char* drawn = picture.data() + pixel * kChannels;
        const auto outside = [](double value, double least, double most) {
            return std::max({least - value, value - most, 0.0});
        };
        differences.push_back(std::max({outside(drawn[0], wanted.least.r, wanted.most.r),
            outside(drawn[1], wanted.least.g, wanted.most.g), outside(drawn[2], wanted.least.b, wanted.most.b)}));
    }
    Require(atEdges <= inView * kMostAtEdges, name + ": too many pixels show another surface");
    Require(!differences.empty(), name + ": nothing to compare");
    const auto counted = differences.size();
    std::sort(differences.begin(), differences.end());
    const double most = differences[static_cast<std::size_t>(std::ceil(kShareWithin * counted)) - 1];
    std::printf("%s: 99.9 %% within %.2f, worst %.2f, of %zu pixels\n", name.c_str(), most, differences.back(),
        counted);
    Require(most <= limit, name + ": more than " + std::to_string(limit) + " levels off");
}

void Open(GpuSession& session, VolumetricFogRenderer& renderer, const MapPointer& map, int width = kWidth,
    int height = kHeight) {
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1, error));
    Require(renderer.Prepare(session, error), "Volumetric fog was not prepared");
    Require(renderer.SetMap(session, map, error), "The map was not uploaded");
}

// The picture of a view against the calculated grid.
Picture CheckAgainstGrid(GpuSession& session, VolumetricFogRenderer& renderer, const FogMap& map,
    const cse::fog::Fog& fog, const Camera& camera, int quality, const std::string& name) {
    constexpr double kLimit = 1.0;
    const Picture plain = DrawPlain(session, camera);
    const Picture picture = DrawFogged(session, renderer, fog, camera, quality);
    const FogReference reference = MakeReference(fog, map);
    const CalculatedGrid grid = Calculate(reference, map, camera, quality);
    const std::string title = Describe(fog, quality, name);
    Save(picture, camera, title);
    CheckPicture(title, picture, Calculate(camera, plain, ThroughGrid(reference, camera, grid), RoundsCorners(session)),
        Part::All, kLimit);
    return picture;
}

// Reading the grid back -----------------------------------------------------------------------------------------------

double FromHalf(std::uint16_t bits) {
    constexpr int kFractionBits = 10;
    constexpr int kFractionSteps = 1 << kFractionBits;
    constexpr int kExponentMask = 31;
    constexpr int kBias = 15;
    const int exponent = bits >> kFractionBits & kExponentMask;
    const int fraction = bits & (kFractionSteps - 1);
    Require(exponent != kExponentMask, "The grid holds a value that is not a number");
    const double size = exponent == 0 ? std::ldexp(fraction, 1 - kBias - kFractionBits) :
        std::ldexp(kFractionSteps + fraction, exponent - kBias - kFractionBits);
    return bits >> 15 ? -size : size;
}

// One layer at a time: a driver gave wrong data when many were read at once.
std::vector<Haze> ReadLayer(GpuSession& session, SDL_GPUTexture* grid, int columns, int rows, int layer) {
    auto* device = session.EffectAccess().device;
    const std::size_t values = static_cast<std::size_t>(columns) * rows * kChannels;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = static_cast<Uint32>(values * sizeof(std::uint16_t));
    auto* transfer = SDL_CreateGPUTransferBuffer(device, &info);
    CHECK(transfer);
    auto* command = session.Commands(error);
    CHECK(command);
    auto* copy = SDL_BeginGPUCopyPass(command);
    CHECK(copy);
    SDL_GPUTextureRegion region{};
    region.texture = grid;
    region.z = static_cast<Uint32>(layer);
    region.w = static_cast<Uint32>(columns);
    region.h = static_cast<Uint32>(rows);
    region.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer;
    destination.pixels_per_row = region.w;
    destination.rows_per_layer = region.h;
    SDL_DownloadFromGPUTexture(copy, &region, &destination);
    SDL_EndGPUCopyPass(copy);
    CHECK(session.Finish(error));
    const auto* halves = static_cast<const std::uint16_t*>(SDL_MapGPUTransferBuffer(device, transfer, false));
    CHECK(halves);
    std::vector<Haze> cells;
    for (std::size_t offset = 0; offset < values; offset += kChannels) {
        cells.push_back({{FromHalf(halves[offset]), FromHalf(halves[offset + 1]), FromHalf(halves[offset + 2])},
            FromHalf(halves[offset + 3])});
    }
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return cells;
}

// The filled grid, layer for layer, against the calculated one.
CalculatedGrid CheckGrid(GpuSession& session, VolumetricFogRenderer& renderer, const FogMap& map,
    const cse::fog::Fog& fog, const Camera& camera, int quality, const std::string& name) {
    // Of the light in the grid and of its share. Filtering has at least 8 bits for the place between two cubes.
    constexpr double kLightTolerance = 1.0;
    constexpr double kShareTolerance = 0.002;
    const std::string title = Describe(fog, quality, name);
    const bool isFree = fog.kind == cse::fog::Kind::Free;
    Require(renderer.Fill(session, MakeFrame(fog, camera, quality), error), title + ": the grid was not filled");
    const CalculatedGrid expected = Calculate(MakeReference(fog, map), map, camera, quality);
    double worstLight = 0.0;
    double worstShare = 0.0;
    std::size_t bad = 0;
    // Few enough that every part of the grid is compared.
    constexpr std::ptrdiff_t kFewest = 20;
    const auto skipped = std::count(expected.atOutline.begin(), expected.atOutline.end(), char{1});
    Require(skipped * kFewest <= static_cast<std::ptrdiff_t>(expected.sky.size()), title +
        ": too many cells at the outline of the sky");
    for (int layer = 0; layer < kLayers; ++layer) {
        const auto cells = ReadLayer(session, renderer.Current().grid, expected.columns, expected.rows, layer);
        for (int row = 0; row < expected.rows; ++row) {
            for (int column = 0; column < expected.columns; ++column) {
                const auto cell = static_cast<std::size_t>(row * expected.columns + column);
                if (layer == kSkyLayer && expected.atOutline[cell] != 0) {
                    continue;
                }
                Haze actual = cells[cell];
                // The slices hold sums, which count the share that is taken. In front of the sky the fog is finished:
                // that of free fog has the share that is left. The color of matched fog only counts as far as there
                // is fog in front of the sky.
                Haze wanted;
                double weight = 1.0;
                if (layer == kSkyLayer) {
                    wanted = expected.sky[cell];
                    weight = isFree ? 1.0 : 1.0 - wanted.share;
                    wanted.share = isFree ? wanted.share : 1.0;
                } else {
                    const auto& sum = expected.slices[cell][static_cast<std::size_t>(layer)];
                    wanted = {sum.light, 1.0 - sum.share};
                    if (isFree) {
                        // The sun can add up to more light than a picture has. The soft limit then evens out how
                        // coarse the numbers in the texture become.
                        wanted.light = fog_test::LimitLight(fog, wanted.light);
                        actual.light = fog_test::LimitLight(fog, actual.light);
                    }
                }
                const double light = weight * std::max({std::fabs(actual.light.r - wanted.light.r),
                    std::fabs(actual.light.g - wanted.light.g), std::fabs(actual.light.b - wanted.light.b)});
                const double share = std::fabs(actual.share - wanted.share);
                worstLight = std::max(worstLight, light);
                worstShare = std::max(worstShare, share);
                const double rounding = layer == kSkyLayer ? expected.skyRounding[cell] : 0.0;
                bad += light > kLightTolerance || share > kShareTolerance + rounding;
            }
        }
    }
    std::printf("%s: light %.3f, share %.5f off at most, %zu cells beyond the limits, %d not compared\n",
        title.c_str(), worstLight, worstShare, bad, static_cast<int>(skipped));
    Require(bad == 0, title + ": the grid is wrong");
    return expected;
}

// Cases ---------------------------------------------------------------------------------------------------------------

constexpr int kMatchedDensity = 1000;
constexpr int kThinDensity = 400;
constexpr int kThickDensity = 800;

std::vector<cse::fog::Fog> UsualFogs() {
    return {ServerFog(cse::fog::Kind::Matched, cse::fog::kMatchedDensity),
        ServerFog(cse::fog::Kind::Matched, kMatchedDensity), ServerFog(cse::fog::Kind::Free, kThinDensity),
        ServerFog(cse::fog::Kind::Free, kThickDensity)};
}

void FilledGrid() {
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const int quality : kQualities) {
        for (const auto& fog : UsualFogs()) {
            const View& view = kViews[quality == FogQualityHigh ? 0 : 2];
            CheckGrid(session, renderer, *SunnyMap(), fog, MakeCamera(view), quality, view.name);
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Flat fog is what players without volumetric fog see, and the measure for how much matched fog may hide.
void CheckFlatFog(GpuSession& session, const cse::fog::Fog& fog, const Camera& camera, const std::string& name) {
    constexpr double kLimit = 1.0;
    const Picture plain = DrawPlain(session, camera);
    Render(session, DrawWorld(camera, fog, Fogged::Flat));
    const Picture picture = ReadPicture(session);
    CheckPicture("Flat fog " + name, picture, Calculate(camera, plain, ThroughFlatFog(fog), RoundsCorners(session)),
        Part::All, kLimit);
}

void Pictures() {
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const View& view : kViews) {
        for (const auto& fog : UsualFogs()) {
            CheckFlatFog(session, fog, MakeCamera(view), view.name);
        }
        for (const int quality : kQualities) {
            for (const auto& fog : UsualFogs()) {
                CheckAgainstGrid(session, renderer, *SunnyMap(), fog, MakeCamera(view), quality, view.name);
            }
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Fogs with any values that a server can send, and suns of any color. Each value has to reach its place.
void Values() {
    constexpr int kFogs = 24;
    unsigned state = 2026;
    const auto choose = [&state](const cse::fog::Range& range) {
        constexpr unsigned kFactor = 1103515245;
        constexpr unsigned kStep = 12345;
        constexpr int kUsefulBits = 16;
        state = state * kFactor + kStep;
        const auto choices = static_cast<unsigned>(range.highest - range.lowest + 1);
        return range.lowest + static_cast<int>((state >> kUsefulBits) % choices);
    };
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (int index = 0; index < kFogs; ++index) {
        // Thicker fog than this shows nothing but its own color.
        constexpr cse::fog::Range kMatchedDensities{100, 1500};
        const bool isFree = index % 2 == 1;
        auto fog = ServerFog(isFree ? cse::fog::Kind::Free : cse::fog::Kind::Matched,
            choose(isFree ? cse::fog::kFreeDensityRange : kMatchedDensities));
        for (int& channel : fog.color) {
            channel = index < 2 ? 0 : choose(cse::fog::kColorRange);
        }
        fog.light = choose(cse::fog::kLightRange);
        fog.skyColor = choose(cse::fog::kSkyColorRange);
        fog.skyBrightness = choose(cse::fog::kSkyBrightnessRange);
        fog.tint = choose(cse::fog::kTintRange);
        fog.base = choose({-500, 1000});
        fog.falloff = choose(cse::fog::kFalloffRange);
        fog.sun = choose(cse::fog::kSunRange);
        auto map = std::make_shared<FogMap>(*SunnyMap());
        map->sun.warmth = static_cast<float>(choose({-100, 100})) / 100.0f;
        const View& view = kViews[static_cast<std::size_t>(index / 2) % kViews.size()];
        const std::string name = "values " + std::to_string(index);
        Require(renderer.SetMap(session, map, error), name + ": the map was not uploaded");
        CheckGrid(session, renderer, *map, fog, MakeCamera(view), FogQualityLow, name);
        CheckAgainstGrid(session, renderer, *map, fog, MakeCamera(view), FogQualityLow, name);
    }
    renderer.Release(session);
    session.Shutdown();
}

// How far the grid may be from a march with many steps, in levels.
struct MarchLimits {
    cse::fog::Fog fog;
    double high;
    double low; // 0 where there is no limit.
    double sky; // Of High.
};

void March() {
    const std::vector<MarchLimits> limits{
        {ServerFog(cse::fog::Kind::Matched, kMatchedDensity), 0.9, 0.0, 0.0},
        {ServerFog(cse::fog::Kind::Free, kThinDensity), 1.6, 2.3, 1.5},
        {ServerFog(cse::fog::Kind::Free, kThickDensity), 2.0, 2.9, 1.0}};
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const View& view : kViews) {
        const Camera camera = MakeCamera(view);
        const Picture plain = DrawPlain(session, camera);
        for (const auto& limit : limits) {
            const FogReference reference = MakeReference(limit.fog, *SunnyMap());
            const auto expected = Calculate(camera, plain, Marched(reference, camera), false);
            for (const int quality : kQualities) {
                const double most = quality == FogQualityLow ? limit.low : limit.high;
                if (most == 0.0) {
                    continue;
                }
                const auto picture = DrawFogged(session, renderer, limit.fog, camera, quality);
                const std::string name = Describe(limit.fog, quality, view.name) + ", against the march";
                CheckPicture(name, picture, expected, Part::Surfaces, most);
                if (quality == FogQualityHigh && limit.sky > 0.0) {
                    CheckPicture(name + ", sky", picture, expected, Part::Sky, limit.sky);
                }
            }
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Surfaces around the last slice and far behind it. The layer of the sky follows it in the texture and must not mix in.
void LastSlice() {
    constexpr std::array<double, 10> kDepths{{4093, 4094, 4095, 4096, 4097, 4098, 4099, 4300, 6000, 12000}};
    constexpr double kNeighbours = 1.5; // Units between two depths that have to look alike.
    constexpr double kJump = 1.0;
    constexpr int kSmallWidth = 96;
    constexpr int kSmallHeight = 54;
    constexpr Color kSurface{40, 90, 200};
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap(), kSmallWidth, kSmallHeight);
    const Camera camera = MakeCamera(kViews[2], kSmallWidth, kSmallHeight);
    for (const int quality : kQualities) {
        for (const auto& fog : {ServerFog(cse::fog::Kind::Matched, 200), ServerFog(cse::fog::Kind::Free, 100)}) {
            const FogReference reference = MakeReference(fog, *SunnyMap());
            const CalculatedGrid grid = Calculate(reference, *SunnyMap(), camera, quality);
            Require(renderer.Fill(session, MakeFrame(fog, camera, quality), error), "The grid was not filled");
            Picture before;
            double depthBefore = 0.0;
            for (const double depth : kDepths) {
                const std::string name = Describe(fog, quality, "at depth " + std::to_string(depth));
                Render(session, {DrawPolygon(camera, Across(camera, depth), kSurface, fog, Fogged::Grid,
                    FogGrid::Surface)});
                const Picture picture = ReadPicture(session);
                std::vector<Expected> expected;
                double largestMix = 0.0;
                for (int y = 0; y < kSmallHeight; ++y) {
                    for (int x = 0; x < kSmallWidth; ++x) {
                        const double across = (x + 0.5) / kSmallWidth;
                        const double down = (y + 0.5) / kSmallHeight;
                        const Ray ray = MakeRay(camera, camera.Toward(across, down));
                        const Haze haze = grid.Read(reference, ray, across, down, depth);
                        const Haze sky = grid.ReadSky(across, down);
                        const Color color = reference.OverSurface(kSurface, haze, depth);
                        const Color mixed = reference.OverSurface(kSurface, sky, depth);
                        largestMix = std::max(largestMix, std::fabs(color.g - mixed.g));
                        expected.push_back({true, true, false, color, color});
                    }
                }
                Require(largestMix > 4.0 * kJump, name + ": the sky would not show");
                CheckPicture(name, picture, expected, Part::All, kJump);
                if (depth - depthBefore < kNeighbours) {
                    int jump = 0;
                    for (std::size_t offset = 0; offset < picture.size(); ++offset) {
                        jump = std::max(jump, std::abs(int(picture[offset]) - int(before[offset])));
                    }
                    Require(jump <= kJump, name + ": a jump of " + std::to_string(jump) + " levels");
                }
                before = picture;
                depthBefore = depth;
            }
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Two cubes one behind the other along x, for a grid that is dark in front of a place and lit behind it.
cse::volfog::Grid LitBehind(double place, bool lit) {
    cse::volfog::Grid grid;
    grid.cell = 1.0f;
    grid.size[0] = 2;
    grid.size[1] = 1;
    grid.size[2] = 1;
    // Linear between the middles of the cubes, so the light starts exactly at the place.
    grid.origin[0] = static_cast<float>(place) - 0.5f * grid.cell;
    grid.values = {0, static_cast<std::uint8_t>(lit ? 255 : 0)};
    return grid;
}

MapPointer MapWithWall(double place, bool lit) {
    const Vec toSun = smoke_test::Normalized({0.8, 0.3, 0.5});
    auto map = std::make_shared<FogMap>();
    map->sunGrid = LitBehind(place, lit);
    map->skyGrid = LitBehind(place, lit);
    map->sun.usable = true;
    map->sun.direction[0] = static_cast<float>(toSun.x);
    map->sun.direction[1] = static_cast<float>(toSun.y);
    map->sun.direction[2] = static_cast<float>(toSun.z);
    map->sun.warmth = 0.6f;
    return map;
}

// Places between two slices, as shares of the way from one to the next.
constexpr std::array<double, 5> kBetweenSlices{{0.0, 0.2, 0.5, 0.8, 0.99}};
constexpr std::array<int, 12> kSomeSlices{{0, 1, 2, 4, 8, 16, 24, 32, 40, 48, 56, 62}};

double DepthBetweenSlices(int slice, double share) {
    const double place = (slice + share) / (fog_test::Slices - 1);
    return fog_test::GridDepth * place * place;
}

// A dark hall that ends at a wall with sunlit air directly behind it. It has to look as if that air were dark too,
// wherever the wall lies between two slices.
void BehindWalls() {
    constexpr double kWall = 0.0;
    constexpr int kSmallWidth = 96;
    constexpr int kSmallHeight = 54;
    constexpr Color kSurface{40, 90, 200};
    GpuSession session;
    VolumetricFogRenderer lit;
    VolumetricFogRenderer dark;
    Open(session, lit, MapWithWall(kWall, true), kSmallWidth, kSmallHeight);
    Require(dark.Prepare(session, error), "Volumetric fog was not prepared");
    Require(dark.SetMap(session, MapWithWall(kWall, false), error), "The dark map was not uploaded");
    for (const int quality : kQualities) {
        for (const auto& fog : UsualFogs()) {
            int worst = 0;
            double worstDepth = 0.0;
            for (const int slice : kSomeSlices) {
                for (const double share : kBetweenSlices) {
                    const double depth = DepthBetweenSlices(slice, share);
                    if (depth < kNearPlane) {
                        continue;
                    }
                    const View view{"at a wall", {kWall - depth, 0, 64}, {0, 0}};
                    const Camera camera = MakeCamera(view, kSmallWidth, kSmallHeight);
                    const auto draw = [&](VolumetricFogRenderer& renderer) {
                        Require(renderer.Fill(session, MakeFrame(fog, camera, quality), error),
                            "The grid was not filled");
                        Render(session, {DrawPolygon(camera, Across(camera, depth), kSurface, fog,
                            Fogged::Grid, FogGrid::Surface)});
                        return ReadPicture(session);
                    };
                    const Picture picture = draw(lit);
                    const Picture expected = draw(dark);
                    for (std::size_t offset = 0; offset < picture.size(); ++offset) {
                        const int difference = std::abs(int(picture[offset]) - int(expected[offset]));
                        if (difference > worst) {
                            worst = difference;
                            worstDepth = depth;
                        }
                    }
                }
            }
            const std::string name = Describe(fog, quality, "light behind a wall");
            std::printf("%s: %d levels at most, at depth %.1f\n", name.c_str(), worst, worstDepth);
            Require(worst == 0, name + ": the wall shows light from behind it");
        }
    }
    dark.Release(session);
    lit.Release(session);
    session.Shutdown();
}

// Sunlit air everywhere, at depths on, between and behind the slices, against the march.
void OpenAir() {
    constexpr double kLimit = 1.0;
    constexpr int kSteps = 512;
    constexpr int kSmallWidth = 96;
    constexpr int kSmallHeight = 54;
    constexpr Color kSurface{40, 90, 200};
    auto map = std::make_shared<FogMap>(*MapWithWall(0.0, true));
    std::fill(map->sunGrid.values.begin(), map->sunGrid.values.end(), std::uint8_t{255});
    std::fill(map->skyGrid.values.begin(), map->skyGrid.values.end(), std::uint8_t{255});
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, map, kSmallWidth, kSmallHeight);
    const Camera camera = MakeCamera(kViews[2], kSmallWidth, kSmallHeight);
    std::vector<double> depths{4096.0, 5000.0};
    for (const int slice : kSomeSlices) {
        for (const double share : kBetweenSlices) {
            const double depth = DepthBetweenSlices(slice, share);
            if (depth >= kNearPlane) {
                depths.push_back(depth);
            }
        }
    }
    for (const int quality : kQualities) {
        for (const auto& fog : UsualFogs()) {
            const FogReference reference = MakeReference(fog, *map);
            Require(renderer.Fill(session, MakeFrame(fog, camera, quality), error), "The grid was not filled");
            double worst = 0.0;
            for (const double depth : depths) {
                Render(session, {DrawPolygon(camera, Across(camera, depth), kSurface, fog, Fogged::Grid,
                    FogGrid::Surface)});
                const Picture picture = ReadPicture(session);
                std::vector<double> worstOfRow(kSmallHeight);
                ForEachRow(kSmallHeight, [&](int y) {
                    for (int x = 0; x < kSmallWidth; ++x) {
                        const Ray ray = MakeRay(camera, camera.Toward((x + 0.5) / kSmallWidth,
                            (y + 0.5) / kSmallHeight));
                        const Haze haze = reference.March(ray, std::min(depth, fog_test::GridDepth), kSteps);
                        const Color color = reference.OverSurface(kSurface, haze, depth);
                        const unsigned char* drawn = picture.data() +
                            (static_cast<std::size_t>(y) * kSmallWidth + x) * kChannels;
                        double& most = worstOfRow[static_cast<std::size_t>(y)];
                        most = std::max({most, std::fabs(drawn[0] - color.r), std::fabs(drawn[1] - color.g),
                            std::fabs(drawn[2] - color.b)});
                    }
                });
                worst = std::max(worst, *std::max_element(worstOfRow.begin(), worstOfRow.end()));
            }
            const std::string name = Describe(fog, quality, "open air against the march");
            std::printf("%s: %.2f levels at most\n", name.c_str(), worst);
            Require(worst <= kLimit, name + ": wrong fog");
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Points of the hall's ceiling, under a roof in the sun, while the eye walks and turns in small steps. The fog in front
// of them changes with the way that it fills, and by nothing else: how far each point is from the march stays.
void Motion() {
    struct Swing {
        cse::fog::Fog fog;
        double high;
        double low;
    };
    const std::array<Swing, 3> limits{{{ServerFog(cse::fog::Kind::Matched, kMatchedDensity), 1.2, 1.6},
        {ServerFog(cse::fog::Kind::Free, kThinDensity), 1.7, 3.2},
        {ServerFog(cse::fog::Kind::Free, kThickDensity), 2.0, 3.9}}};
    constexpr double kCeiling = 256.0;
    constexpr int kFrames = 24;
    constexpr int kSteps = 512;
    constexpr int kBetweenPoints = 6; // Pixels.
    constexpr Vec kWalk{2.3, 0.7, 0.0}; // Units in a frame.
    constexpr double kTurn = 0.12;      // Degrees in a frame.
    const auto cameraAt = [&](int frame) {
        View view{"below the ceiling", {130, -220, 64}, {-14, 6}};
        view.eye = view.eye + kWalk * frame;
        view.angles.yaw += kTurn * frame;
        return MakeCamera(view);
    };
    const auto onCeiling = [&](const Camera& camera, const Vec& toward) {
        const Sight sight = Look(camera, toward);
        return !sight.sky && std::fabs(camera.eye.z + toward.z * sight.depth - kCeiling) < 0.01;
    };
    std::vector<Vec> points;
    const Camera middle = cameraAt(kFrames / 2);
    for (int y = 0; y < kHeight; y += kBetweenPoints) {
        for (int x = 0; x < kWidth; x += kBetweenPoints) {
            const Vec toward = middle.Toward((x + 0.5) / kWidth, (y + 0.5) / kHeight);
            if (onCeiling(middle, toward)) {
                points.push_back(middle.eye + toward * Look(middle, toward).depth);
            }
        }
    }
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    std::vector<Picture> plain;
    for (int frame = 0; frame < kFrames; ++frame) {
        plain.push_back(DrawPlain(session, cameraAt(frame)));
    }
    for (const Swing& limit : limits) {
        const FogReference reference = MakeReference(limit.fog, *SunnyMap());
        for (const int quality : kQualities) {
            constexpr double kUnknown = std::numeric_limits<double>::infinity();
            std::vector<std::array<double, 3>> least(points.size(), {{kUnknown, kUnknown, kUnknown}});
            std::vector<std::array<double, 3>> most(points.size(), {{-kUnknown, -kUnknown, -kUnknown}});
            std::vector<int> seen(points.size());
            for (int frame = 0; frame < kFrames; ++frame) {
                const Camera camera = cameraAt(frame);
                const Picture picture = DrawFogged(session, renderer, limit.fog, camera, quality);
                ForEachRow(static_cast<int>(points.size()), [&](int number) {
                    const auto index = static_cast<std::size_t>(number);
                    const Vec line = points[index] - camera.eye;
                    const double depth = Dot(line, camera.axes.forward);
                    const double across = Dot(line, camera.axes.right) / depth / camera.tanHalfWidth;
                    const double upward = Dot(line, camera.axes.up) / depth / camera.tanHalfHeight;
                    const int x = static_cast<int>(std::floor((across + 1.0) / 2.0 * kWidth));
                    const int y = static_cast<int>(std::floor((1.0 - upward) / 2.0 * kHeight));
                    if (depth <= 0.0 || x < 1 || x >= kWidth - 1 || y < 1 || y >= kHeight - 1) {
                        return;
                    }
                    const Vec toward = camera.Toward((x + 0.5) / kWidth, (y + 0.5) / kHeight);
                    if (!onCeiling(camera, toward)) {
                        return;
                    }
                    const Sight sight = Look(camera, toward);
                    const std::size_t pixel = static_cast<std::size_t>(y) * kWidth + x;
                    if (!Shows(plain[static_cast<std::size_t>(frame)], pixel, sight)) {
                        return; // The graphics card rounded an edge to the other side.
                    }
                    const Color wanted = reference.OverSurface(sight.color,
                        reference.March(MakeRay(camera, toward), sight.depth, kSteps), sight.depth);
                    const unsigned char* drawn = picture.data() + pixel * kChannels;
                    const std::array<double, 3> off{{drawn[0] - wanted.r, drawn[1] - wanted.g, drawn[2] - wanted.b}};
                    for (std::size_t channel = 0; channel < off.size(); ++channel) {
                        least[index][channel] = std::min(least[index][channel], off[channel]);
                        most[index][channel] = std::max(most[index][channel], off[channel]);
                    }
                    ++seen[index];
                });
            }
            std::vector<double> swings;
            for (std::size_t index = 0; index < points.size(); ++index) {
                if (seen[index] < kFrames / 2) {
                    continue;
                }
                double swing = 0.0;
                for (std::size_t channel = 0; channel < least[index].size(); ++channel) {
                    swing = std::max(swing, most[index][channel] - least[index][channel]);
                }
                swings.push_back(swing);
            }
            constexpr std::size_t kFewest = 200;
            const std::string name = Describe(limit.fog, quality, "ceiling in motion");
            Require(swings.size() >= kFewest, name + ": only " + std::to_string(swings.size()) + " points");
            std::sort(swings.begin(), swings.end());
            const double median = swings[swings.size() / 2];
            const double usual = swings[swings.size() * 99 / 100];
            std::printf("%s: %zu points swing by %.2f, 99 %% of them within %.2f, the worst by %.2f levels\n",
                name.c_str(), swings.size(), median, usual, swings.back());
            Require(usual <= (quality == FogQualityLow ? limit.low : limit.high), name + ": the fog swims");
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

bool InView(const Camera& camera, int x, int y) {
    return x >= camera.viewport.x && x < camera.viewport.x + camera.viewport.width && y >= camera.Top() &&
        y < camera.Top() + camera.viewport.height;
}

// Views in a part of the scene and beyond its edges, with places counted from the bottom.
void Viewports() {
    const std::array<FogViewport, 4> viewports{{{40, 30, 200, 120}, {-60, -40, 480, 270}, {250, 130, 200, 120},
        {0, 0, 384, 215}}};
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const auto& viewport : viewports) {
        Camera camera = MakeCamera(kViews[0]);
        camera.viewport = viewport;
        camera.tanHalfHeight = camera.tanHalfWidth * viewport.height / viewport.width;
        const std::string name = "view at " + std::to_string(viewport.x) + " " + std::to_string(viewport.y);
        for (const int quality : kQualities) {
            for (const auto& fog : UsualFogs()) {
                const Picture picture = CheckAgainstGrid(session, renderer, *SunnyMap(), fog, camera, quality, name);
                for (int y = 0; y < camera.height; ++y) {
                    for (int x = 0; x < camera.width; ++x) {
                        const auto offset = (static_cast<std::size_t>(y) * camera.width + x) * kChannels;
                        Require(InView(camera, x, y) || (picture[offset] == 0 && picture[offset + 1] == 0 &&
                            picture[offset + 2] == 0), name + ": something is drawn beside the view");
                    }
                }
            }
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Another size, another quality and several views in one frame.
void Changes() {
    const auto fog = ServerFog(cse::fog::Kind::Free, kThinDensity);
    const auto matched = ServerFog(cse::fog::Kind::Matched, kMatchedDensity);
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    const Camera camera = MakeCamera(kViews[0]);
    const Picture high = CheckAgainstGrid(session, renderer, *SunnyMap(), fog, camera, FogQualityHigh, "first");
    const Picture low = CheckAgainstGrid(session, renderer, *SunnyMap(), fog, camera, FogQualityLow, "then low");
    Require(high != low, "The quality does not change the picture");
    Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) == high, "High quality does not come back");
    Require(DrawFogged(session, renderer, fog, camera, FogQualityLow) == low, "Low quality does not come back");

    // Without another Prepare or SetMap.
    for (const auto& size : {std::array<int, 2>{{250, 190}}, std::array<int, 2>{{640, 360}}}) {
        CHECK(session.Resize(static_cast<std::uint32_t>(size[0]), static_cast<std::uint32_t>(size[1]), 1, error));
        const Camera sized = MakeCamera(kViews[0], size[0], size[1]);
        CheckAgainstGrid(session, renderer, *SunnyMap(), fog, sized, FogQualityHigh,
            "size " + std::to_string(size[0]));
    }
    CHECK(session.Resize(kWidth, kHeight, 1, error));
    Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) == high, "The first size does not come back");

    // Two views of one frame share the textures. Each has to keep its own fog, although nothing is submitted between.
    struct Small {
        Camera camera;
        cse::fog::Fog fog;
        int quality;
    };
    for (const int secondQuality : kQualities) {
        std::array<Small, 2> views{{{MakeCamera(kViews[0]), fog, FogQualityHigh},
            {MakeCamera(kViews[1]), matched, secondQuality}}};
        views[0].camera.viewport = {0, 0, kWidth / 2, kHeight};
        views[1].camera.viewport = {kWidth / 2, 0, kWidth / 2, kHeight};
        std::array<Picture, 2> alone;
        for (std::size_t index = 0; index < views.size(); ++index) {
            const Small& view = views[index];
            alone[index] = DrawFogged(session, renderer, view.fog, view.camera, view.quality);
        }
        for (std::size_t index = 0; index < views.size(); ++index) {
            const Small& view = views[index];
            CHECK(renderer.Fill(session, MakeFrame(view.fog, view.camera, view.quality), error));
            Render(session, DrawWorld(view.camera, view.fog, Fogged::Grid), index == 0);
        }
        const Picture both = ReadPicture(session);
        for (std::size_t offset = 0; offset < both.size(); ++offset) {
            const bool right = offset / kChannels % kWidth >= kWidth / 2;
            Require(both[offset] == alone[right ? 1 : 0][offset], "Two views of a frame mix their fog");
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Nothing is lit by the sun, not even the air behind the sky.
void NoSun() {
    const MapPointer map = Bake("", kCoarseCubes);
    CHECK(!map->sun.usable && map->sunGrid.values.size() == 1);
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, map);
    const Camera camera = MakeCamera(kViews[2]);
    for (const auto& fog : UsualFogs()) {
        CheckAgainstGrid(session, renderer, *map, fog, camera, FogQualityHigh, "without sun");
        auto noSun = fog;
        noSun.sun = 0;
        Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) ==
            DrawFogged(session, renderer, noSun, camera, FogQualityHigh), "The fog is lit by a sun that is not there");
    }
    CheckGrid(session, renderer, *map, ServerFog(cse::fog::Kind::Free, kThinDensity), camera, FogQualityLow,
        "without sun");
    renderer.Release(session);
    session.Shutdown();
}

// Views and maps that show no surface of the sky: rays end at the depth of the grid.
void NoSky() {
    auto closed = std::make_shared<FogMap>(*SunnyMap());
    closed->skyTriangles.clear();
    const View down{"straight down", {-700, -300, 64}, {89, 10}};
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const auto& fog : UsualFogs()) {
        const Camera camera = MakeCamera(down);
        CheckGrid(session, renderer, *SunnyMap(), fog, camera, FogQualityHigh, down.name);
        CheckAgainstGrid(session, renderer, *SunnyMap(), fog, camera, FogQualityHigh, down.name);
    }
    Require(renderer.SetMap(session, closed, error), "A map without sky was refused");
    for (const auto& fog : UsualFogs()) {
        CheckGrid(session, renderer, *closed, fog, MakeCamera(kViews[1]), FogQualityLow, "without surfaces of the sky");
    }
    renderer.Release(session);
    session.Shutdown();
}

// The air behind the sky, for rays that rise and fall, with and without a falloff, from below and above the base.
void ClosedEnd() {
    struct Height {
        int falloff;
        int base;
    };
    constexpr std::array<Height, 4> kHeights{{{0, 100}, {500, 0}, {500, 2000}, {4096, -4096}}};
    // The last eye stands at the height of the walls, so that falling rays reach the sky too.
    constexpr std::array<View, 3> kUpAndDown{{{"up", {-600, -300, 64}, {-60, 40}}, {"level", {-600, -300, 64}, {0, 40}},
        {"down", {-1000, 0, 700}, {20, 200}}}};
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, SunnyMap());
    for (const View& view : kUpAndDown) {
        for (const Height& height : kHeights) {
            for (const int density : {100, 1000}) {
                auto fog = ServerFog(cse::fog::Kind::Free, density);
                fog.falloff = height.falloff;
                fog.base = height.base;
                CheckGrid(session, renderer, *SunnyMap(), fog, MakeCamera(view), FogQualityLow, std::string(view.name) +
                    ", falloff " + std::to_string(height.falloff) + ", base " + std::to_string(height.base));
            }
        }
    }
    renderer.Release(session);
    session.Shutdown();
}

// Slanted stripes of light and shade, so that a misplaced piece shows everywhere.
cse::volfog::Grid Striped(std::array<int, 3> size, float cell, int shift) {
    constexpr int kStripe = 8;
    cse::volfog::Grid grid;
    grid.cell = cell;
    for (std::size_t axis = 0; axis < size.size(); ++axis) {
        grid.size[axis] = size[axis];
    }
    grid.origin[0] = static_cast<float>(kOpen.mins.x);
    grid.origin[1] = static_cast<float>(kOpen.mins.y);
    grid.origin[2] = static_cast<float>(kOpen.mins.z);
    for (int z = 0; z < size[2]; ++z) {
        for (int y = 0; y < size[1]; ++y) {
            for (int x = 0; x < size[0]; ++x) {
                grid.values.push_back((x + 2 * y + 3 * z + shift) / kStripe % 2 != 0 ? std::uint8_t{255} :
                    std::uint8_t{0});
            }
        }
    }
    return grid;
}

// A grid that does not fit into one piece, with rows that no graphics card likes.
void LargeMap() {
    auto large = std::make_shared<FogMap>(*SunnyMap());
    large->sunGrid = Striped({{331, 221, 131}}, 10.0f, 0);
    large->skyGrid = Striped({{53, 37, 14}}, 64.0f, 3);
    GpuSession session;
    VolumetricFogRenderer renderer;
    Open(session, renderer, nullptr);
    session.EnableDiagnostics(true);
    const auto before = session.Diagnostics().copyPasses;
    Require(renderer.SetMap(session, large, error), "A large map was refused");
    const auto copies = session.Diagnostics().copyPasses - before;
    std::printf("%llu uploads\n", static_cast<unsigned long long>(copies));
    // Three for the sun, one for the sky and one for its surfaces.
    CHECK(copies == 5);
    for (const auto& fog : UsualFogs()) {
        CheckGrid(session, renderer, *large, fog, MakeCamera(kViews[1]), FogQualityHigh, "large map");
    }
    renderer.Release(session);
    session.Shutdown();
}

// Without fog of its own a view looks as if nobody had marked its draws.
void RequireFlat(GpuSession& session, const VolumetricFogRenderer& renderer, const cse::fog::Fog& fog,
    const Camera& camera, const std::string& when) {
    Render(session, DrawWorld(camera, fog, Fogged::Flat));
    const Picture flat = ReadPicture(session);
    Render(session, DrawWorld(camera, fog, Fogged::Grid));
    Require(ReadPicture(session) == flat, when + ": the fog is not flat");
    Require(!renderer.Current().grid && !renderer.Current().sampler, when + ": there is still fog for smoke");
}

// Sky depth, light, sum and the grid that the draws read.
constexpr unsigned kViewTextures = 4;

void Failures() {
    const auto fog = ServerFog(cse::fog::Kind::Free, kThinDensity);
    const Camera camera = MakeCamera(kViews[0]);
    const auto frame = MakeFrame(fog, camera, FogQualityHigh);
    const auto refused = [](bool result, const std::string& what) {
        Require(!result && !error.empty(), what + " should fail with a reason");
        error.clear();
    };
    GpuSession session;
    VolumetricFogRenderer renderer;
    CHECK(!renderer.Ready());
    refused(renderer.Prepare(session, error), "Preparing without a device");
    renderer.Release(session);
    CHECK(OpenSession(session, nullptr, error));
    // Nothing that Prepare makes depends on the size of the scene.
    refused(renderer.SetMap(session, SunnyMap(), error), "A map before Prepare");
    refused(renderer.Fill(session, frame, error), "Filling before Prepare");
    CHECK(renderer.SetMap(session, nullptr, error));

    // A device without one of the formats is refused at once and not at the first view: sky depth, atlases, the grid
    // of a view and those of a map.
    constexpr int kFormats = 4;
    for (int format = 0; format < kFormats; ++format) {
        formatsUntilFailure = format;
        refused(renderer.Prepare(session, error), "Preparing without format " + std::to_string(format));
        CHECK(!renderer.Ready());
    }
    Require(renderer.Prepare(session, error), "Volumetric fog was not prepared");
    CHECK(renderer.Ready());
    refused(renderer.Fill(session, frame, error), "Filling without a map");
    CHECK(renderer.SetMap(session, SunnyMap(), error));
    refused(renderer.Fill(session, frame, error), "Filling without a scene");
    CHECK(session.Resize(kWidth, kHeight, 1, error));
    RequireFlat(session, renderer, fog, camera, "Before the first view");
    const Picture first = DrawFogged(session, renderer, fog, camera, FogQualityHigh);

    // An upload that fails anywhere leaves no map and no fog of the one before.
    const auto other = std::make_shared<FogMap>(*SunnyMap());
    const auto failMap = [&](const std::string& what) {
        error.clear();
        const bool result = renderer.SetMap(session, other, error);
        mapsUntilFailure = kNever;
        copiesUntilFailure = kNever;
        buffersUntilFailure = 0;
        presentationProbe = {};
        refused(result, what);
        RequireFlat(session, renderer, fog, camera, what);
        refused(renderer.Fill(session, frame, error), what + ", then filling");
        CHECK(renderer.Ready());
        Require(renderer.SetMap(session, other, error), what + ": the map is not taken later");
        Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) == first, what + ": the picture changed");
        // The next failure starts from the first map again.
        CHECK(renderer.SetMap(session, SunnyMap(), error));
        CHECK(renderer.Fill(session, frame, error));
    };
    // Sun, sky and the surfaces of the sky.
    for (int step = 0; step < 3; ++step) {
        mapsUntilFailure = step;
        failMap("Mapping memory for upload " + std::to_string(step));
        copiesUntilFailure = step;
        failMap("Copying upload " + std::to_string(step));
    }
    for (const unsigned texture : {1u, 2u}) {
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = texture;
        failMap("Texture " + std::to_string(texture) + " of the map");
    }
    buffersUntilFailure = 1;
    failMap("The buffer of the sky");

    // Broken maps.
    auto broken = std::make_shared<FogMap>(*SunnyMap());
    broken->sunGrid.values.pop_back();
    refused(renderer.SetMap(session, broken, error), "A map with a missing cube");
    broken = std::make_shared<FogMap>(*SunnyMap());
    broken->skyGrid = {};
    refused(renderer.SetMap(session, broken, error), "A map without a sky grid");
    broken = std::make_shared<FogMap>(*SunnyMap());
    broken->skyTriangles.pop_back();
    refused(renderer.SetMap(session, broken, error), "A map with a broken triangle");
    CHECK(renderer.SetMap(session, SunnyMap(), error));

    // A view that fails has flat fog, also after one that did not.
    CHECK(renderer.Fill(session, frame, error));
    auto empty = frame;
    empty.viewport.width = 0;
    refused(renderer.Fill(session, empty, error), "An empty view");
    RequireFlat(session, renderer, fog, camera, "After an empty view");
    CHECK(renderer.Fill(session, frame, error));
    copiesUntilFailure = 0;
    refused(renderer.Fill(session, frame, error), "Filling without a copy");
    RequireFlat(session, renderer, fog, camera, "After a failed view");

    // Every texture of a view fails once, for the first view of a map and when the quality changes.
    const Picture low = DrawFogged(session, renderer, fog, camera, FogQualityLow);
    for (const int quality : kQualities) {
        for (const bool firstView : {true, false}) {
            for (unsigned texture = 1; texture <= kViewTextures; ++texture) {
                const std::string what = "Texture " + std::to_string(texture) + " of a view, " + QualityName(quality);
                if (firstView) {
                    CHECK(renderer.SetMap(session, nullptr, error));
                    CHECK(renderer.SetMap(session, SunnyMap(), error));
                } else {
                    const int otherQuality = quality == FogQualityLow ? FogQualityHigh : FogQualityLow;
                    CHECK(renderer.Fill(session, MakeFrame(fog, camera, otherQuality), error));
                }
                presentationProbe.active = true;
                presentationProbe.allocationsUntilFailure = texture;
                const bool result = renderer.Fill(session, MakeFrame(fog, camera, quality), error);
                presentationProbe = {};
                refused(result, what);
                RequireFlat(session, renderer, fog, camera, what);
                Require(DrawFogged(session, renderer, fog, camera, quality) ==
                    (quality == FogQualityLow ? low : first), what + ": the picture changed");
            }
        }
    }
    Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) == first, "A failed view changed the next one");
    renderer.Release(session);
    session.Shutdown();
}

struct Activity {
    std::uint64_t passes;
    std::uint64_t copies;
    std::uint64_t effects;
    std::size_t uploads;
};

Activity ActivityOf(const GpuSession& session) {
    const auto& counters = session.Diagnostics();
    return {counters.renderPasses, counters.copyPasses, counters.effectDraws, uploadedTexels};
}

void Lifetime() {
    const auto fog = ServerFog(cse::fog::Kind::Matched, kMatchedDensity);
    const Camera camera = MakeCamera(kViews[0]);
    const auto frame = MakeFrame(fog, camera, FogQualityHigh);
    auto shade = std::make_shared<FogMap>(*SunnyMap());
    std::fill(shade->sunGrid.values.begin(), shade->sunGrid.values.end(), std::uint8_t{0});
    GpuSession session;
    VolumetricFogRenderer renderer;
    Picture first;
    for (int round = 0; round < 2; ++round) {
        Open(session, renderer, SunnyMap());
        session.EnableDiagnostics(true);
        const Picture picture = DrawFogged(session, renderer, fog, camera, FogQualityHigh);
        first = round == 0 ? picture : first;
        Require(picture == first, "Another device shows another picture");

        // What exists stays, and costs nothing.
        auto before = ActivityOf(session);
        CHECK(renderer.Prepare(session, error));
        CHECK(renderer.SetMap(session, SunnyMap(), error));
        CHECK(renderer.Current().grid);
        auto after = ActivityOf(session);
        CHECK(after.passes == before.passes && after.copies == before.copies && after.uploads == before.uploads);

        // Three passes and the copy into the 3D texture, whatever the quality.
        for (const int quality : kQualities) {
            before = ActivityOf(session);
            CHECK(renderer.Fill(session, MakeFrame(fog, camera, quality), error));
            after = ActivityOf(session);
            CHECK(after.passes - before.passes == 3 && after.copies - before.copies == 1);
            CHECK(after.effects - before.effects == 1 && after.uploads == before.uploads);
        }

        // The fog of a map ends with it, before the first view of the next one.
        CHECK(renderer.SetMap(session, shade, error));
        RequireFlat(session, renderer, fog, camera, "After a new map");
        Require(DrawFogged(session, renderer, fog, camera, FogQualityHigh) != first, "The new map does not show");
        CHECK(renderer.SetMap(session, nullptr, error));
        RequireFlat(session, renderer, fog, camera, "After the map went");
        CHECK(renderer.Ready());
        CHECK(!renderer.Fill(session, frame, error));
        error.clear();
        CHECK(renderer.SetMap(session, SunnyMap(), error));

        // A renderer goes back while its last frame is still being drawn.
        CHECK(renderer.Fill(session, frame, error));
        Render(session, DrawWorld(camera, fog, Fogged::Grid));
        renderer.Release(session);
        CHECK(!renderer.Ready());
        Require(ReadPicture(session) == first, "Releasing the renderer changed its last frame");
        RequireFlat(session, renderer, fog, camera, "After the renderer went");
        session.Shutdown();
    }
}

std::size_t TrackedBytes() {
    std::size_t bytes = 0;
    for (const auto& texture : trackedTextures) {
        bytes += texture.second.bytes;
    }
    return bytes;
}

// The textures of a view take 24.1 MB at High and 8.7 MB at Low, and only while a map with fog is on.
void Memory() {
    struct Need {
        int quality;
        std::size_t bytes;
    };
    constexpr std::array<Need, 4> kNeeds{{{FogQualityHigh, 24105600}, {FogQualityLow, 8678016},
        {FogQualityHigh, 24105600}, {FogQualityLow, 8678016}}};
    const auto fog = ServerFog(cse::fog::Kind::Free, kThinDensity);
    const Camera camera = MakeCamera(kViews[0]);
    const auto other = std::make_shared<FogMap>(*SunnyMap());
    const std::size_t mapBytes = other->sunGrid.values.size() + other->skyGrid.values.size();
    GpuSession session;
    VolumetricFogRenderer renderer;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kWidth, kHeight, 1, error));
    trackTextures = true;
    CHECK(renderer.Prepare(session, error));
    Require(trackedTextures.empty(), "Preparing takes memory without a map");
    for (const MapPointer& map : {SunnyMap(), MapPointer(other)}) {
        CHECK(renderer.SetMap(session, map, error));
        Require(TrackedBytes() == mapBytes, "A map takes more than its grids before the first view");
        for (const Need& need : kNeeds) {
            for (int repeat = 0; repeat < 2; ++repeat) {
                CHECK(renderer.Fill(session, MakeFrame(fog, camera, need.quality), error));
                const std::size_t bytes = TrackedBytes() - mapBytes;
                Require(bytes == need.bytes, std::string(QualityName(need.quality)) + " takes " +
                    std::to_string(bytes) + " bytes");
            }
        }
    }
    CHECK(renderer.SetMap(session, nullptr, error));
    Require(trackedTextures.empty(), "The memory of the last map with fog is kept");

    // An upload that fails after a map with fog leaves nothing either.
    CHECK(renderer.SetMap(session, SunnyMap(), error));
    CHECK(renderer.Fill(session, MakeFrame(fog, camera, FogQualityHigh), error));
    copiesUntilFailure = 0;
    CHECK(!renderer.SetMap(session, other, error));
    error.clear();
    Require(trackedTextures.empty(), "A map that failed keeps memory");
    CHECK(renderer.SetMap(session, SunnyMap(), error));
    CHECK(renderer.Fill(session, MakeFrame(fog, camera, FogQualityLow), error));
    renderer.Release(session);
    Require(trackedTextures.empty(), "Releasing the renderer keeps memory");
    trackTextures = false;
    session.Shutdown();
}

struct Case {
    const char* name;
    void (*run)();
};
constexpr std::array<Case, 17> kCases{{{"grid", FilledGrid}, {"pictures", Pictures}, {"values", Values},
    {"march", March}, {"last-slice", LastSlice}, {"behind-walls", BehindWalls}, {"open-air", OpenAir},
    {"motion", Motion}, {"viewports", Viewports}, {"changes", Changes}, {"no-sun", NoSun}, {"no-sky", NoSky},
    {"closed-end", ClosedEnd}, {"large-map", LargeMap}, {"failures", Failures}, {"lifetime", Lifetime},
    {"memory", Memory}}};

}

int main(int argc, char** argv) {
    // A failure ends the program at once, and the lines before it say why.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    poisonUndefinedColor = true;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    const std::string requested = argc == 2 ? argv[1] : "";
    for (const auto& item : kCases) {
        if (requested == item.name) {
            item.run();
            SDL_Quit();
            std::printf("PASS fog-%s\n", item.name);
            return EXIT_SUCCESS;
        }
    }
    Fail("Unknown fog case: " + requested);
}
