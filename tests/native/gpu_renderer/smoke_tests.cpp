// Soft smoke as the renderer draws it, against the formulas of the design in double precision (../soft_smoke), and what
// the pass must not do: draw or create something without puffs, change the depth, or fail with an odd size.
#include "depth_read.h"
#include "fog_volumes.h"
#include "session_fixture.h"
#include "smoke_frame.h"
#include "soft_smoke_renderer.h"
#include "volumetric_fog_renderer.h"

#include "check.h"
#include "fog_reference.h"
#include "random.h"
#include "reference.h"
#include "soft_smoke_shape.h"
#include "sprite.h"
#include "test_map.h"
#include "todays_smoke.h"
#include "views.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using smoke_test::Vec;
namespace softsmoke = cse::softsmoke;

namespace {

constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr std::size_t kChannels = 4;
constexpr double kNearPlane = 4;
constexpr double kFarPlane = 4096;
constexpr double kLevels = 255;
constexpr std::uint32_t kMultisample = 4;
// Not every backend has them. ReadDepthSamples still reads kSamplesPerTexel depths; the last two then mean nothing.
constexpr std::uint32_t kFewSamples = 2;
constexpr int kUsualWidth = 1366;
constexpr int kUsualHeight = 768;
// The limits of the design for 99.9 percent of the smoke's pixels, in levels.
constexpr int kHighLimit = 2;
constexpr int kLowLimit = 7;
// No single pixel may miss by more.
constexpr int kMostLevels = 20;

std::string error;

using Picture = std::vector<unsigned char>;

// World ---------------------------------------------------------------------------------------------------------------

struct Face {
    std::vector<Vec> corners;
    Vec normal;
    double distance = 0;
    std::array<double, 3> color{};
};

// The part of the polygon where Dot(normal, point) <= distance.
std::vector<Vec> Cut(const std::vector<Vec>& polygon, const smoke_test::Plane& plane) {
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

// Neighbouring brushes differ in color. All sides of a brush share one, because at an edge the depth of a sample does
// not always tell which side it shows.
std::vector<Face> FacesOf(const std::vector<smoke_test::Brush>& brushes) {
    constexpr double kHalfWorld = 3000;
    constexpr std::array<std::array<double, 3>, 4> kColors{{{{0.62, 0.52, 0.38}}, {{0.92, 0.9, 0.85}},
        {{0.05, 0.04, 0.04}}, {{0.3, 0.33, 0.36}}}};
    std::vector<Face> faces;
    for (std::size_t brush = 0; brush < brushes.size(); ++brush) {
        for (std::size_t side = 0; side < brushes[brush].size(); ++side) {
            const smoke_test::Plane& plane = brushes[brush][side];
            const Vec other = std::fabs(plane.normal.z) < 0.9 ? Vec{0, 0, 1} : Vec{1, 0, 0};
            const Vec across = Normalized(Cross(plane.normal, other)) * kHalfWorld;
            const Vec along = Cross(plane.normal, across);
            const Vec middle = plane.normal * plane.distance;
            Face face;
            face.corners = {middle - across - along, middle + across - along, middle + across + along,
                middle - across + along};
            for (std::size_t cut = 0; cut < brushes[brush].size(); ++cut) {
                if (cut != side) {
                    face.corners = Cut(face.corners, brushes[brush][cut]);
                }
            }
            if (face.corners.size() < 3) {
                continue;
            }
            face.normal = plane.normal;
            face.distance = plane.distance;
            face.color = kColors[brush % kColors.size()];
            faces.push_back(face);
        }
    }
    return faces;
}

constexpr std::array<float, 4> kSky{{0.45f, 0.62f, 0.85f, 1}};

// A yard with a wall that reaches into the smoke, a box in it, posts and a thin fence.
std::vector<smoke_test::Brush> Yard() {
    std::vector<smoke_test::Brush> brushes{{smoke_test::MakePlane({0, 0, 1}, 0)},
        smoke_test::MakeBox({420, -700, 0}, {440, 700, 260}), smoke_test::MakeBox({-10, 60, 0}, {6, 420, 200}),
        smoke_test::MakeBox({40, -90, 0}, {80, -50, 40})};
    constexpr int kPosts = 6;
    for (int post = 0; post < kPosts; ++post) {
        const double x = -90.0 + 45 * post;
        const double y = -40.0 + 16 * post;
        brushes.push_back(smoke_test::MakeBox({x, y, 0}, {x + 3, y + 3, 110}));
    }
    constexpr int kPickets = 24;
    for (int picket = 0; picket < kPickets; ++picket) {
        const double y = -180.0 + 14 * picket;
        brushes.push_back(smoke_test::MakeBox({250, y, 0}, {251.5, y + 1.5, 90}));
    }
    return brushes;
}

// Adds wires in front of the smoke that are thinner than a pixel, so that they cover only some of its samples.
std::vector<smoke_test::Brush> YardWithWires() {
    std::vector<smoke_test::Brush> brushes = Yard();
    constexpr int kWires = 24;
    for (int wire = 0; wire < kWires; ++wire) {
        const double y = -150.0 + 5.3 * wire;
        brushes.push_back(smoke_test::MakeBox({-110, y, 0}, {-109.8, y + 0.12, 100}));
    }
    return brushes;
}

// Puffs that left the grenade a while ago.
std::vector<smoke_test::Puff> Smoke(const std::vector<smoke_test::Brush>& brushes, const std::vector<Vec>& grenades,
    double seconds) {
    constexpr std::uint64_t kSeed = 7100;
    constexpr double kFramesPerSecond = 100;
    const smoke_test::World world{brushes};
    smoke_test::Cloud cloud(world, kSeed, kFramesPerSecond);
    for (const Vec& grenade : grenades) {
        cloud.AddSmoke(grenade);
    }
    for (int frame = 0; frame < static_cast<int>(seconds * kFramesPerSecond); ++frame) {
        cloud.Step();
    }
    return cloud.Puffs();
}

const smoke_test::Sprite& TestSprite() {
    static const smoke_test::Sprite sprite = smoke_test::MakeSprite();
    return sprite;
}

const std::shared_ptr<const softsmoke::SmokeSprite>& RendererSprite() {
    static const std::shared_ptr<const softsmoke::SmokeSprite> sprite =
        smoke_test::MakeRendererSprite(TestSprite());
    return sprite;
}

const smoke_test::ReferenceNoise& TestNoise() {
    // The tile itself is compared with the reference in ../soft_smoke.
    static const smoke_test::ReferenceNoise noise(softsmoke::BuildNoiseTile());
    return noise;
}

// View ----------------------------------------------------------------------------------------------------------------

struct Camera {
    Vec eye;
    smoke_test::Axes axes;
    double tanHalfWidth = 1;
    double tanHalfHeight = 1;
    // Of the scene, and the part of it that shows the view.
    int width = 0;
    int height = 0;
    softsmoke::SmokeViewport viewport;
    std::array<double, 2> depthRange{{0, 1}};
    double farPlane = kFarPlane;
    double time = 12.75;

    // Toward a place in the viewport in pixels, one unit long along the view direction.
    Vec Ray(double x, double y) const {
        const double across = (x / viewport.width * 2 - 1) * tanHalfWidth;
        const double upward = (1 - y / viewport.height * 2) * tanHalfHeight;
        return axes.forward + axes.right * across + axes.up * upward;
    }

    // The distance along the view direction, 0 for the sky.
    double EyeDepth(double stored) const {
        const double share = (stored - depthRange[0]) / (depthRange[1] - depthRange[0]);
        return share >= 1 ? 0 : farPlane * kNearPlane / (farPlane - share * (farPlane - kNearPlane));
    }
};

Camera MakeCamera(Vec eye, Vec target, double tanHalfWidth, int width, int height) {
    Camera camera;
    camera.eye = eye;
    camera.axes = smoke_test::AxesOf(smoke_test::AnglesTo(eye, target));
    camera.tanHalfWidth = tanHalfWidth;
    camera.tanHalfHeight = tanHalfWidth * height / width;
    camera.width = width;
    camera.height = height;
    camera.viewport = {0, 0, width, height};
    return camera;
}

DrawPacket DrawFace(const Face& face, const Camera& camera) {
    DrawPacket draw = Solid(static_cast<float>(face.color[0]), static_cast<float>(face.color[1]),
        static_cast<float>(face.color[2]));
    draw.primitive = Primitive::Polygon;
    const auto color = draw.vertices.front().color;
    const auto& viewport = camera.viewport;
    draw.raster.viewport = {{viewport.x, camera.height - viewport.y - viewport.height, viewport.width,
        viewport.height}};
    draw.raster.depthRange = camera.depthRange;
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.depthFunction = camera.depthRange[0] < camera.depthRange[1] ? Compare::LessEqual :
        Compare::GreaterEqual;
    draw.vertices.resize(face.corners.size());
    for (std::size_t index = 0; index < face.corners.size(); ++index) {
        const Vec line = face.corners[index] - camera.eye;
        const double w = Dot(line, camera.axes.forward);
        const double farPlane = camera.farPlane;
        const double z = ((farPlane + kNearPlane) * w - 2 * farPlane * kNearPlane) / (farPlane - kNearPlane);
        draw.vertices[index].position = {{static_cast<float>(Dot(line, camera.axes.right) / camera.tanHalfWidth),
            static_cast<float>(Dot(line, camera.axes.up) / camera.tanHalfHeight), static_cast<float>(z),
            static_cast<float>(w)}};
        draw.vertices[index].color = color;
    }
    return draw;
}

FrameSnapshot DrawScene(const std::vector<Face>& faces, const Camera& camera, bool clear = true) {
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(camera.width);
    frame.info.height = static_cast<std::uint32_t>(camera.height);
    if (clear) {
        auto event = MakeClear(kClearColor | kClearDepth, kSky);
        event.clear.depth = camera.depthRange[1];
        frame.events.push_back(event);
    }
    for (const Face& face : faces) {
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(DrawFace(face, camera));
    }
    return frame;
}

softsmoke::SoftSmokeFrame MakeFrame(const std::vector<smoke_test::Puff>& puffs, const Camera& camera, int quality,
    const softsmoke::SmokeFog& fog = {}) {
    const auto copy = [](const Vec& from, float (&to)[3]) {
        to[0] = static_cast<float>(from.x);
        to[1] = static_cast<float>(from.y);
        to[2] = static_cast<float>(from.z);
    };
    softsmoke::SoftSmokeFrame frame;
    frame.sprite = RendererSprite();
    copy(camera.eye, frame.eye);
    copy(camera.axes.forward, frame.forward);
    copy(camera.axes.right, frame.right);
    copy(camera.axes.up, frame.up);
    frame.tanHalfWidth = static_cast<float>(camera.tanHalfWidth);
    frame.tanHalfHeight = static_cast<float>(camera.tanHalfHeight);
    frame.farPlane = static_cast<float>(camera.farPlane);
    frame.depthRange[0] = static_cast<float>(camera.depthRange[0]);
    frame.depthRange[1] = static_cast<float>(camera.depthRange[1]);
    frame.viewport = camera.viewport;
    frame.time = static_cast<float>(camera.time);
    frame.quality = quality;
    frame.fog = fog;
    smoke_test::SetPuffs(puffs, frame);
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

// What the calculated picture shows at some pixels.
struct Expected {
    std::size_t pixel;
    std::array<int, 3> color;
    std::array<int, 3> background;
};

// Writes the picture if CSE_SMOKE_PICTURES names a folder.
void Save(const Picture& picture, const Camera& camera, const std::string& name) {
    const char* folder = SDL_getenv("CSE_SMOKE_PICTURES");
    if (!folder || !*folder) {
        return;
    }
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

// The calculated pixels; the others stay black.
void SaveCalculated(const std::vector<Expected>& calculated, const Camera& camera, const std::string& name) {
    Picture picture(static_cast<std::size_t>(camera.width) * camera.height * kChannels);
    for (const Expected& expected : calculated) {
        for (std::size_t channel = 0; channel < expected.color.size(); ++channel) {
            picture[expected.pixel * kChannels + channel] = static_cast<unsigned char>(expected.color[channel]);
        }
    }
    Save(picture, camera, name);
}

bool Prepare(softsmoke::SoftSmokeRenderer& renderer, GpuSession& session) {
    const auto access = session.EffectAccess();
    return renderer.Prepare(access.device, kSceneFormat, access.samples, access.width, access.height, error);
}

Picture DrawSmoke(GpuSession& session, softsmoke::SoftSmokeRenderer& renderer, const std::vector<Face>& faces,
    const Camera& camera, const softsmoke::SoftSmokeFrame& frame) {
    CHECK(session.Render(DrawScene(faces, camera), error));
    CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
    return ReadPicture(session);
}

// The color that the scene has at a sample: that of the plane on which the sample's place in the world lies. Coverage
// and depth of a sample can belong to slightly different places, so the place may lie outside the face by some pixels.
std::array<double, 3> SceneColor(const std::vector<Face>& faces, const Camera& camera, double x, double y,
    double depth, double pixelsOutside) {
    // Decides between two faces on the same plane.
    constexpr double kOutsideWeight = 0.001;
    std::array<double, 3> color{{kSky[0], kSky[1], kSky[2]}};
    if (depth <= 0) {
        return color;
    }
    const Vec line = camera.Ray(x, y) * depth;
    const double pixel = depth * 2 * camera.tanHalfWidth / camera.viewport.width;
    double nearest = 1.0e9;
    for (const Face& face : faces) {
        if (Dot(face.normal, camera.eye) <= face.distance) {
            continue;
        }
        const double planeMiss = std::fabs(Dot(face.normal, camera.eye + line) - face.distance);
        if (planeMiss >= nearest) {
            continue;
        }
        Vec inside{};
        for (const Vec& corner : face.corners) {
            inside = inside + (corner - camera.eye) * (1.0 / static_cast<double>(face.corners.size()));
        }
        // Seen from the eye, an edge is a plane through the eye.
        double outside = 0;
        for (std::size_t index = 0; index < face.corners.size(); ++index) {
            const Vec& from = face.corners[index];
            const Vec& to = face.corners[(index + 1) % face.corners.size()];
            const Vec edge = Normalized(Cross(from - camera.eye, to - camera.eye));
            const double sign = Dot(edge, inside) < 0 ? 1.0 : -1.0;
            outside = std::max(outside, sign * Dot(edge, line) / pixel);
        }
        const double miss = planeMiss + kOutsideWeight * outside;
        if (outside <= pixelsOutside && miss < nearest) {
            nearest = miss;
            color = face.color;
        }
    }
    return color;
}

using SampleColors = std::array<std::array<double, 3>, kSamplesPerTexel>;

// The colors that the scene has at the samples of a pixel of the viewport, in levels. depths are those of the pixel.
SampleColors ColorsOfSamples(const std::vector<Face>& faces, const Camera& camera, int column, int row,
    const float* depths, std::uint32_t samples) {
    constexpr std::array<std::array<double, 2>, kSamplesPerTexel> kPattern{
        {{{0.375, 0.125}}, {{0.875, 0.375}}, {{0.125, 0.625}}, {{0.625, 0.875}}}};
    constexpr std::array<std::array<double, 2>, kFewSamples> kFewPattern{{{{0.75, 0.75}}, {{0.25, 0.25}}}};
    // SwiftShader stores the depth of the mirrored place.
    const bool mirrored = TestBackend() == Backend::Vulkan && samples > 1;
    // Corners of polygons are rounded to parts of a pixel, down to a sixteenth. Mirrored places are up to 3/4 apart.
    const double pixelsOutside = mirrored ? 0.9 : 0.15;
    SampleColors colors{};
    for (std::uint32_t sample = 0; sample < samples; ++sample) {
        const std::array<double, 2> place = samples == 1 ? std::array<double, 2>{{0.5, 0.5}} :
            samples == kFewSamples ? kFewPattern[sample] : kPattern[sample];
        colors[sample] = SceneColor(faces, camera, column + (mirrored ? 1 - place[0] : place[0]), row + place[1],
            camera.EyeDepth(depths[sample]), pixelsOutside);
        for (double& channel : colors[sample]) {
            channel = std::round(channel * kLevels);
        }
    }
    return colors;
}

// The fog of a view, as the frame gets it and as the reference calculates it: before a depth, along a ray that is one
// unit long along the view direction.
struct FogOfView {
    softsmoke::SmokeFog frame;
    std::function<smoke_test::FrontFog(Vec ray, double depth)> before;
};

// Calculates the picture for one pixel in each block of blockSize x blockSize, from the depth samples of the scene.
std::vector<Expected> Calculate(const std::vector<Face>& faces, const Camera& camera,
    const std::vector<smoke_test::Puff>& puffs, const std::vector<float>& depths, std::uint32_t samples,
    int blockSize, const FogOfView* fog = nullptr) {
    const smoke_test::ReferenceSmoke smoke(puffs, TestSprite(), camera.eye);
    const auto& noise = TestNoise();
    const auto& viewport = camera.viewport;
    const int blockColumns = (viewport.width + blockSize - 1) / blockSize;
    const int blockRows = (viewport.height + blockSize - 1) / blockSize;
    std::vector<Expected> result(static_cast<std::size_t>(blockColumns) * blockRows);
    smoke_test::InParallel(blockRows, [&](int blockRow) {
        smoke_test::Random random(static_cast<std::uint64_t>(blockRow) + 1);
        for (int blockColumn = 0; blockColumn < blockColumns; ++blockColumn) {
            const int column = std::min(blockColumn * blockSize + random.Below(blockSize), viewport.width - 1);
            const int row = std::min(blockRow * blockSize + random.Below(blockSize), viewport.height - 1);
            Expected& expected = result[static_cast<std::size_t>(blockRow) * blockColumns + blockColumn];
            expected.pixel = static_cast<std::size_t>(viewport.y + row) * camera.width + viewport.x + column;
            const Vec ray = camera.Ray(column + 0.5, row + 0.5);
            const double rayLength = Length(ray);
            const Vec direction = ray * (1.0 / rayLength);
            const smoke_test::Shade shade = smoke.ShadeOf(direction, camera.time, noise);
            const float* stored = &depths[expected.pixel * kSamplesPerTexel];
            const SampleColors colors = ColorsOfSamples(faces, camera, column, row, stored, samples);
            std::array<double, 3> sums{};
            std::array<double, 3> backgrounds{};
            for (std::uint32_t sample = 0; sample < samples; ++sample) {
                const double depth = camera.EyeDepth(stored[sample]);
                // The sky counts as the far plane.
                const double distance = (depth > 0 ? depth : camera.farPlane) * rayLength;
                const double transmission = smoke_test::ReferenceSmoke::Transmission(
                    smoke.OpticalDepth(direction, distance), shade);
                const std::array<double, 3> light = smoke_test::LightInFog(shade,
                    fog ? fog->before(ray, smoke.VisibleFront(direction, distance) / rayLength) :
                        smoke_test::FrontFog{});
                for (std::size_t channel = 0; channel < sums.size(); ++channel) {
                    const double background = colors[sample][channel];
                    backgrounds[channel] += background / samples;
                    sums[channel] += std::round(background * transmission + light[channel] * (1 - transmission)) /
                        samples;
                }
            }
            for (std::size_t channel = 0; channel < sums.size(); ++channel) {
                expected.color[channel] = static_cast<int>(std::lround(sums[channel]));
                expected.background[channel] = static_cast<int>(std::lround(backgrounds[channel]));
            }
        }
    });
    return result;
}

// The limits of the passes at one quality. The renderer has the same numbers.
struct PassRules {
    int edge;          // Of a smoke texel, in pixels.
    double unknown;    // Levels between the least and the most that the known texels allow at a depth.
    double spread;     // Levels between the texels around a pixel.
    double shading;    // Levels of light between those texels.
    double gap;        // Units between a pixel and what the texels that know its depth show.
};

constexpr PassRules kHighRules{2, 2, 5, 2, 0.5};
constexpr PassRules kLowRules{4, 6, 20, 10, 1};

// The passes of the design in double precision: what its small smoke texture and its composite make of the reference.
// It knows which pixels the composite calculates from the puffs.
class PassReference {
public:
    struct Overlay {
        double transmission = 1;
        double light = 0;
    };

    struct Pixel {
        std::array<Overlay, kSamplesPerTexel> samples;
        // How often the composite went through the puffs for this pixel.
        int direct = 0;
    };

    PassReference(const Camera& view, const std::vector<smoke_test::Puff>& puffs, const std::vector<float>& stored,
        std::uint32_t sampleCount, const PassRules& passRules)
        : camera(view), depths(stored), samples(sampleCount), rules(passRules), edge(passRules.edge),
          columns((view.viewport.width + edge - 1) / edge), rows((view.viewport.height + edge - 1) / edge),
          texels(static_cast<std::size_t>(columns) * rows), smoke(puffs, TestSprite(), view.eye) {
        // Where the texels are large in the smoke, they skip parts of it.
        constexpr double kNearestCounted = 64;
        double nearest = kFarPlane;
        for (const smoke_test::Puff& puff : puffs) {
            nearest = std::min(nearest, std::max(Length(puff.centre - view.eye) - puff.side / 2, kNearestCounted));
        }
        const double texelSize = edge * nearest * 2 * view.tanHalfWidth / view.viewport.width;
        constexpr double kFineTexel = 2;
        const double finer = texelSize > kFineTexel ? kFineTexel / texelSize : 1;
        constexpr double kLargestTexel = 40;
        rules.spread *= finer;
        rules.shading *= texelSize > kLargestTexel ? -1 : finer;
        smoke_test::InParallel(rows, [&](int row) {
            for (int column = 0; column < columns; ++column) {
                FindRange(column, row);
            }
        });
        smoke_test::InParallel(rows, [&](int row) {
            for (int column = 0; column < columns; ++column) {
                FillTexel(column, row);
            }
        });
    }

    Pixel At(int x, int y) const {
        const Corners corners = CornersOf(x, y);
        double nearest = kFarPlane;
        double farthest = 0;
        double sum = 0;
        for (std::uint32_t sample = 0; sample < samples; ++sample) {
            const double depth = SampleDepth(x, y, sample);
            nearest = std::min(nearest, depth);
            farthest = std::max(farthest, depth);
            sum += depth;
        }
        // One value does for samples on one surface.
        const bool together = farthest - nearest <= 0.5 + 0.002 * nearest;
        Pixel pixel;
        for (std::uint32_t sample = 0; sample < samples; ++sample) {
            if (sample > 0 && together) {
                pixel.samples[sample] = pixel.samples[0];
                continue;
            }
            const double depth = together ? sum / samples : SampleDepth(x, y, sample);
            smoke_test::Shade shade = corners.shade;
            double tau = 0;
            if (!TauAt(corners, depth, tau)) {
                const Vec ray = camera.Ray(x + 0.5, y + 0.5);
                const double rayLength = Length(ray);
                const Vec direction = ray * (1.0 / rayLength);
                shade = smoke.ShadeOf(direction, camera.time, TestNoise());
                tau = smoke.OpticalDepth(direction, depth * rayLength);
                ++pixel.direct;
            }
            const double transmission = smoke_test::ReferenceSmoke::Transmission(tau, shade);
            pixel.samples[sample] = {transmission,
                shade.grey * smoke_test::ReferenceSmoke::Darkening(shade) * (1 - transmission)};
        }
        return pixel;
    }

    std::array<int, 3> Color(int x, int y, const SampleColors& backgrounds) const {
        const Pixel pixel = At(x, y);
        std::array<double, 3> color{};
        for (std::uint32_t sample = 0; sample < samples; ++sample) {
            const Overlay& overlay = pixel.samples[sample];
            for (std::size_t channel = 0; channel < color.size(); ++channel) {
                color[channel] += std::round(backgrounds[sample][channel] * overlay.transmission + overlay.light) /
                    samples;
            }
        }
        return {{static_cast<int>(std::lround(color[0])), static_cast<int>(std::lround(color[1])),
            static_cast<int>(std::lround(color[2]))}};
    }

    double SampleDepth(int x, int y, std::uint32_t sample) const {
        const std::size_t pixel = static_cast<std::size_t>(camera.viewport.y + y) * camera.width + camera.viewport.x +
            x;
        const double depth = camera.EyeDepth(depths[pixel * kSamplesPerTexel + sample]);
        return depth > 0 ? depth : kFarPlane;
    }

    bool IsFlat(int x, int y) const {
        return TexelAt(x / edge, y / edge).flat;
    }

private:
    struct Texel {
        double nearest = kFarPlane;
        double farthest = 0;
        bool flat = false;
        double nearTau = 0;
        double farTau = 0;
        double grey = 0;
        double folds = 0;
    };

    // The texels around a pixel that have a share in it.
    struct Corners {
        std::array<const Texel*, 4> texels{};
        std::array<double, 4> weights{};
        // The texel under the pixel lies on one surface with its neighbours.
        bool flat = false;
        smoke_test::Shade shade;
        double lightSpread = 0;
        // How far the pixel lies beyond the middle of the outermost texel, in texels.
        double outside = 0;
    };

    const Texel& TexelAt(int column, int row) const {
        return texels[static_cast<std::size_t>(std::clamp(row, 0, rows - 1)) * columns +
            std::clamp(column, 0, columns - 1)];
    }

    void FindRange(int column, int row) {
        Texel& texel = texels[static_cast<std::size_t>(row) * columns + column];
        for (int y = row * edge; y < std::min((row + 1) * edge, camera.viewport.height); ++y) {
            for (int x = column * edge; x < std::min((column + 1) * edge, camera.viewport.width); ++x) {
                for (std::uint32_t sample = 0; sample < samples; ++sample) {
                    texel.nearest = std::min(texel.nearest, SampleDepth(x, y, sample));
                    texel.farthest = std::max(texel.farthest, SampleDepth(x, y, sample));
                }
            }
        }
    }

    // Seen in perspective, 1/depth changes evenly along a plane. 0 for a plane, else how far the surface bends away
    // from it between two opposite neighbours.
    static double Bend(double before, double depth, double after) {
        return std::fabs(2 / depth - 1 / before - 1 / after) * depth * depth;
    }

    void FillTexel(int column, int row) {
        Texel& texel = texels[static_cast<std::size_t>(row) * columns + column];
        double nearest = texel.nearest;
        double farthest = texel.farthest;
        double bend = 0;
        constexpr std::array<std::array<int, 2>, 4> kDirections{{{{1, 0}}, {{0, 1}}, {{1, 1}}, {{1, -1}}}};
        for (const auto& [right, down] : kDirections) {
            const Texel& before = TexelAt(column - right, row - down);
            const Texel& after = TexelAt(column + right, row + down);
            nearest = std::min({nearest, before.nearest, after.nearest});
            farthest = std::max({farthest, before.farthest, after.farthest});
            bend = std::max({bend, Bend(before.nearest, texel.nearest, after.nearest),
                Bend(before.farthest, texel.farthest, after.farthest)});
        }
        const double slope = 0.5 * (std::fabs(TexelAt(column + 1, row).nearest - TexelAt(column - 1, row).nearest) +
            std::fabs(TexelAt(column, row + 1).nearest - TexelAt(column, row - 1).nearest));
        const bool plane = bend <= 1 && texel.farthest - texel.nearest <= slope + 0.5;

        const Vec ray = camera.Ray((column + 0.5) * edge, (row + 0.5) * edge);
        const double rayLength = Length(ray);
        const Vec direction = ray * (1.0 / rayLength);
        const auto tauAt = [&](double depth) {
            return smoke.OpticalDepth(direction, depth * rayLength);
        };
        texel.nearTau = tauAt(texel.nearest);
        texel.farTau = tauAt(texel.farthest);
        // On a steep plane tau changes unevenly within the texel.
        const bool even = Levels(texel.nearTau, texel.farTau) <= 0.5 * rules.unknown;
        texel.flat = (plane && even) || farthest - nearest <= 0.5 || Levels(tauAt(nearest), tauAt(farthest)) <= 1;
        const smoke_test::Shade shade = smoke.ShadeOf(direction, camera.time, TestNoise());
        texel.grey = shade.grey;
        texel.folds = shade.folds;
    }

    // How much more a white background shows through the first tau than through the second, in levels.
    static double Levels(double low, double high) {
        return kLevels * (std::exp(-low) - std::exp(-high));
    }

    Corners CornersOf(int x, int y) const {
        const double placeX = (x + 0.5) / edge - 0.5;
        const double placeY = (y + 0.5) / edge - 0.5;
        const int column = static_cast<int>(std::floor(placeX));
        const int row = static_cast<int>(std::floor(placeY));
        const double partX = placeX - column;
        const double partY = placeY - row;
        Corners corners;
        corners.flat = IsFlat(x, y);
        corners.outside = std::max({-placeX, placeX - (columns - 1), -placeY, placeY - (rows - 1), 0.0});
        corners.shade.grey = 0;
        corners.shade.folds = 0;
        double leastGrey = kLevels;
        double mostGrey = 0;
        double leastFolds = 1;
        double mostFolds = 0;
        for (int corner = 0; corner < 4; ++corner) {
            const int right = corner % 2;
            const int below = corner / 2;
            const Texel& texel = TexelAt(column + right, row + below);
            const double weight = (right ? partX : 1 - partX) * (below ? partY : 1 - partY);
            corners.texels[static_cast<std::size_t>(corner)] = &texel;
            corners.weights[static_cast<std::size_t>(corner)] = weight;
            corners.shade.grey += weight * texel.grey;
            corners.shade.folds += weight * texel.folds;
            leastGrey = std::min(leastGrey, texel.grey);
            mostGrey = std::max(mostGrey, texel.grey);
            leastFolds = std::min(leastFolds, texel.folds);
            mostFolds = std::max(mostFolds, texel.folds);
        }
        corners.lightSpread = mostGrey - leastGrey + 0.12 * 165 * (mostFolds - leastFolds);
        return corners;
    }

    // Finds tau at a depth from the texels. False if they do not say enough, so that the puffs have to.
    bool TauAt(const Corners& corners, double depth, double& tau) const {
        constexpr double kReach = 0.5;
        constexpr double kFarReach = 2;
        constexpr double kUnlimited = 80;
        const double thin = 0.5 * std::clamp(0.16 * depth, 16.0, 48.0);
        double sum = 0;
        double sure = 0;
        std::array<double, 2> values{{kUnlimited, 0}}; // Of the texels that know the depth
        std::array<double, 2> limits{{kUnlimited, 0}}; // Between which the others leave it
        for (std::size_t corner = 0; corner < corners.texels.size(); ++corner) {
            const Texel& texel = *corners.texels[corner];
            const double range = texel.farthest - texel.nearest;
            const bool narrow = range <= thin &&
                range * Levels(texel.nearTau, texel.farTau) <= 4 * rules.unknown * thin;
            const double reach = narrow ? std::clamp(range, kReach, kFarReach) : kReach;
            double low = texel.nearTau;
            double high = texel.farTau;
            bool knows = true;
            if (corners.flat && texel.flat) {
                low = 0.5 * (texel.nearTau + texel.farTau);
                high = low;
            } else if (depth < texel.nearest - reach) {
                low = 0;
                high = texel.nearTau;
                knows = false;
            } else if (depth > texel.farthest + reach) {
                low = texel.farTau;
                high = kUnlimited;
                knows = false;
            } else if (narrow) {
                const double share = range > 0 ? (depth - texel.nearest) / range : 0;
                low = std::max(texel.nearTau + (texel.farTau - texel.nearTau) * share, 0.0);
                high = low;
            } else if (depth <= texel.nearest + reach) {
                high = low;
            } else if (depth >= texel.farthest - reach) {
                low = high;
            } else {
                knows = Levels(low, high) <= rules.unknown;
            }
            limits = {{std::min(limits[0], low), std::max(limits[1], high)}};
            if (knows) {
                const double value = 0.5 * (low + high);
                sum += corners.weights[corner] * value;
                sure += corners.weights[corner];
                values = {{std::min(values[0], value), std::max(values[1], value)}};
            }
        }
        tau = sure > 0 ? sum / sure : limits[1];
        const double texelSize = edge * depth * 2 * camera.tanHalfWidth / camera.viewport.width;
        if (corners.outside * texelSize > 0.5 * rules.gap) {
            return false;
        }
        if (Levels(limits[0], limits[1]) > rules.unknown && (sure < 0.2 || (1 - sure) * texelSize > rules.gap)) {
            return false;
        }
        return (sure <= 0 || Levels(values[0], values[1]) <= rules.spread) &&
            corners.lightSpread * (1 - std::exp(-tau)) <= rules.shading;
    }

    const Camera& camera;
    const std::vector<float>& depths;
    std::uint32_t samples;
    PassRules rules;
    int edge;
    int columns;
    int rows;
    std::vector<Texel> texels;
    smoke_test::ReferenceSmoke smoke;
};

struct Difference {
    double mean = 0;
    int most = 0;
    // 99.9 percent of the smoke's pixels differ by at most this.
    int usual = 0;
    std::size_t pixels = 0;
};

int LargestDifference(const std::array<int, 3>& color, const unsigned char* pixel) {
    int largest = 0;
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        largest = std::max(largest, std::abs(color[channel] - static_cast<int>(pixel[channel])));
    }
    return largest;
}

// Over the pixels that the smoke changes.
Difference Compare(const std::vector<Expected>& calculated, const Picture& picture) {
    std::array<std::size_t, 256> counts{};
    Difference difference;
    for (const Expected& expected : calculated) {
        if (expected.color == expected.background) {
            continue;
        }
        const int largest = LargestDifference(expected.color, &picture[expected.pixel * kChannels]);
        ++counts[static_cast<std::size_t>(largest)];
        ++difference.pixels;
        difference.mean += largest;
        difference.most = std::max(difference.most, largest);
    }
    difference.mean /= static_cast<double>(std::max<std::size_t>(difference.pixels, 1));
    std::size_t above = 0;
    for (int level = 255; level > 0; --level) {
        above += counts[static_cast<std::size_t>(level)];
        if (above * 1000 > difference.pixels) {
            difference.usual = level;
            break;
        }
    }
    return difference;
}

// The calculated picture is only worth something where it knows the scene without smoke. Along a few edges far away the
// depth does not tell which of two sides a sample shows; those pixels are left out.
void KeepKnownPixels(const std::string& name, std::vector<Expected>& calculated, const Picture& scene,
    std::size_t mostPerThousand = 1) {
    constexpr int kRounding = 1;
    const std::size_t all = calculated.size();
    calculated.erase(std::remove_if(calculated.begin(), calculated.end(), [&](const Expected& expected) {
        return LargestDifference(expected.background, &scene[expected.pixel * kChannels]) > kRounding;
    }), calculated.end());
    const std::size_t unknown = all - calculated.size();
    if (unknown * 1000 > all * mostPerThousand) {
        Fail(name + ": the calculated scene is wrong at " + std::to_string(unknown) + " of " + std::to_string(all) +
            " pixels");
    }
    if (unknown > 0) {
        std::printf("%s: %zu of %zu pixels left out\n", name.c_str(), unknown, all);
    }
}

// A pixel without smoke may at most take a little from its neighbours.
void CheckOutside(const std::string& name, const std::vector<Expected>& calculated, const Picture& scene,
    const Picture& picture, int limit) {
    for (const Expected& expected : calculated) {
        if (expected.color != expected.background) {
            continue;
        }
        const auto* before = &scene[expected.pixel * kChannels];
        const std::array<int, 3> color{{before[0], before[1], before[2]}};
        if (LargestDifference(color, &picture[expected.pixel * kChannels]) > limit) {
            Fail(name + ": a pixel without smoke changed");
        }
    }
}

struct Sight {
    std::string name;
    Vec eye;
    Vec target;
    double tanHalfWidth;
    std::vector<Vec> grenades;
    double seconds;
    std::vector<smoke_test::Brush> figures = {};
};

constexpr double kStanding = 53;

const std::vector<Vec> kOneSmoke{{0, 0, 0.03}};
const std::vector<Vec> kThreeSmokes{{0, 0, 0.03}, {140, 60, 0.03}, {60, -140, 0.03}};

const std::vector<Sight> kSights{
    {"edge", {-260, -20, kStanding}, {400, 30, 50}, 1.0, kOneSmoke, 7.5},
    {"inside", {-30, 12, kStanding}, {400, -60, 50}, 1.0, kOneSmoke, 7.5},
    {"inside-looking-out", {90, -10, kStanding}, {400, 40, 60}, 1.0, kOneSmoke, 3.5},
    {"young", {-300, 40, kStanding}, {0, 0, 40}, 1.0, kOneSmoke, 0.4},
    {"screen-edge", {-280, 0, kStanding}, {-40, 330, 40}, 1.0, kOneSmoke, 7.5},
    {"far-zoomed", {-1400, 60, kStanding}, {0, 0, 50}, 0.2, kOneSmoke, 7.5},
    {"above", {-260, -120, 320}, {0, 0, 30}, 1.0, kOneSmoke, 16.0},
    {"three-smokes", {20, 0, kStanding}, {400, -100, 60}, 1.0, kThreeSmokes, 7.5},
};

const char* QualityName(int quality) {
    return quality == softsmoke::SmokeQualityHigh ? "high" : "low";
}

int Limit(int quality) {
    return quality == softsmoke::SmokeQualityHigh ? kHighLimit : kLowLimit;
}

// Draws the view at both qualities, compares each with the calculated picture and returns whether all are close.
bool ComparePictures(GpuSession& session, softsmoke::SoftSmokeRenderer& renderer, const std::string& name,
    const std::vector<Face>& faces, const Camera& camera, const std::vector<smoke_test::Puff>& puffs, int blockSize) {
    CHECK(session.Render(DrawScene(faces, camera), error));
    const std::vector<float> depths = ReadDepthSamples(session, error);
    const Picture scene = ReadPicture(session);
    auto calculated = Calculate(faces, camera, puffs, depths, session.SampleCount(), blockSize);
    const bool small = camera.width < kUsualWidth / 2;
    KeepKnownPixels(name, calculated, scene, small && TestBackend() == Backend::Vulkan ? 5 : 1);
    Save(scene, camera, name + "-scene");
    SaveCalculated(calculated, camera, name + "-calculated");
    bool close = true;
    for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
        const Picture picture = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
        Save(picture, camera, name + "-" + QualityName(quality));
        CheckOutside(name, calculated, scene, picture, Limit(quality));
        const Difference difference = Compare(calculated, picture);
        const bool passes = difference.usual <= Limit(quality) && difference.most <= kMostLevels;
        std::printf("%s %s, %s: %zu puffs, %zu pixels, mean %.3f, 99.9 %% %d of %d, most %d of %d\n",
            passes ? "  ok" : "FAIL", name.c_str(), QualityName(quality), puffs.size(), difference.pixels,
            difference.mean, difference.usual, Limit(quality), difference.most, kMostLevels);
        close = close && passes;
    }
    return close;
}

void Require(bool condition, const std::string& what) {
    if (!condition) {
        Fail(what);
    }
}

// Cases ---------------------------------------------------------------------------------------------------------------

// Compares one pixel in each block of this size, because every pixel takes too long for each run. CSE_SMOKE_BLOCK=1
// compares them all.
int BlockSize() {
    const char* requested = SDL_getenv("CSE_SMOKE_BLOCK");
    return requested && *requested ? std::max(1, SDL_atoi(requested)) : 4;
}

void ComparePicturesAt(std::uint32_t samples) {
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kUsualWidth, kUsualHeight, samples, error));
    CHECK(session.SampleCount() == samples);
    softsmoke::SoftSmokeRenderer renderer;
    CHECK(Prepare(renderer, session));
    const auto brushes = YardWithWires();
    const auto faces = FacesOf(brushes);
    bool close = true;
    for (const Sight& sight : kSights) {
        const Camera camera = MakeCamera(sight.eye, sight.target, sight.tanHalfWidth, kUsualWidth, kUsualHeight);
        close = ComparePictures(session, renderer, std::to_string(samples) + "x-" + sight.name, faces, camera,
            Smoke(brushes, sight.grenades, sight.seconds), BlockSize()) && close;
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

// Sizes whose halves and quarters do not divide evenly, and a view in a part of the scene.
void Sizes() {
    struct Size {
        int width;
        int height;
        softsmoke::SmokeViewport viewport;
    };
    const std::vector<Size> sizes{{1, 1, {0, 0, 1, 1}}, {2, 3, {0, 0, 2, 3}}, {63, 65, {0, 0, 63, 65}},
        {129, 64, {0, 0, 129, 64}}, {641, 483, {0, 0, 641, 483}}, {640, 480, {37, 21, 333, 205}},
        {640, 480, {301, 274, 339, 206}}, {63, 65, {0, 0, 63, 65}}};
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        for (const Size& size : sizes) {
            CHECK(session.Resize(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height),
                samples, error));
            if (!renderer.Ready()) {
                CHECK(Prepare(renderer, session));
            }
            // Later sizes reach the renderer only through Draw.
            Camera camera = MakeCamera({-260, -20, kStanding}, {-20, 5, 40}, 0.4, size.viewport.width,
                size.viewport.height);
            camera.width = size.width;
            camera.height = size.height;
            camera.viewport = size.viewport;
            const std::string name = std::to_string(samples) + "x-" + std::to_string(size.width) + "x" +
                std::to_string(size.height) + "-at-" + std::to_string(size.viewport.x);
            CHECK(session.Render(DrawScene(faces, camera), error));
            const std::vector<float> depths = ReadDepthSamples(session, error);
            const Picture scene = ReadPicture(session);
            auto calculated = Calculate(faces, camera, puffs, depths, samples, 1);
            // SwiftShader's mirrored depths hide the color of more pixels, and of most if there are only a few.
            const bool mirrored = TestBackend() == Backend::Vulkan && samples > 1;
            KeepKnownPixels(name, calculated, scene, !mirrored ? 1 : size.width < 10 ? 700 : 30);
            for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
                const Picture picture = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
                Save(picture, camera, name + "-" + QualityName(quality));
                const Difference difference = Compare(calculated, picture);
                std::printf("%s, %s: %zu pixels, mean %.3f, 99.9 %% %d, most %d\n", name.c_str(), QualityName(quality),
                    difference.pixels, difference.mean, difference.usual, difference.most);
                Require(difference.pixels == calculated.size(), name + ": the smoke does not cover the view");
                Require(difference.usual <= Limit(quality) && difference.most <= kMostLevels,
                    name + ": the picture is wrong");
                for (int row = 0; row < size.height; ++row) {
                    for (int column = 0; column < size.width; ++column) {
                        const auto& view = size.viewport;
                        if (column >= view.x && column < view.x + view.width && row >= view.y &&
                            row < view.y + view.height) {
                            continue;
                        }
                        const auto offset = static_cast<std::size_t>(row * size.width + column) * kChannels;
                        Require(std::equal(&scene[offset], &scene[offset] + kChannels, &picture[offset]),
                            name + ": a pixel outside the view changed");
                    }
                }
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

std::vector<smoke_test::Puff> RandomPuffs(int count) {
    smoke_test::Random random(static_cast<std::uint64_t>(count));
    std::vector<smoke_test::Puff> puffs;
    for (int index = 0; index < count; ++index) {
        smoke_test::Puff puff{};
        puff.centre = {random.Between(-200, 380), random.Between(-300, 300), random.Between(10, 150)};
        puff.side = random.Between(30, 160);
        puff.rollDegrees = random.Between(0, 360);
        puff.frame = random.Below(smoke_test::Sprite::Frames);
        // Thin enough that the last puffs still count.
        puff.alpha = std::max(1, random.Below(1 + 8000 / count));
        puff.alpha = std::min(puff.alpha, 255);
        puff.grey = 120 + random.Below(80);
        puffs.push_back(puff);
    }
    return puffs;
}

// Small pictures, wires and steep views, in which many pixels lie at an edge. They keep the usual limits, and every
// pixel whose scene is known is what the passes of the design give.
void Passes() {
    constexpr int kRounding = 2;
    // A depth or a difference on a threshold can fall on the other side of it.
    constexpr std::size_t kOtherwisePerMillion = 200;
    // SwiftShader's mirrored depths hide the color of more wires. All other pixels are compared one by one.
    constexpr std::size_t kUnknownPerThousand = 5;
    struct View {
        const char* name;
        Vec eye;
        Vec target;
        double tanHalfWidth;
        int width;
        int height;
        softsmoke::SmokeViewport viewport;
        std::vector<smoke_test::Puff> puffs;
    };
    const auto brushes = YardWithWires();
    const auto faces = FacesOf(brushes);
    const auto smoke = Smoke(brushes, kOneSmoke, 7.5);
    const std::vector<View> views{
        {"33-puffs", {-420, 0, 70}, {100, 0, 60}, 1.0, 320, 200, {0, 0, 320, 200}, RandomPuffs(33)},
        {"wires", {-260, -20, kStanding}, {-20, 5, 40}, 0.244, 640, 480, {37, 21, 333, 205}, smoke},
        {"wide-wires", {-260, -20, kStanding}, {400, 30, 50}, 1.0, 401, 303, {0, 0, 401, 303}, smoke},
        {"above", {-18, 18, 527}, {60, 0, 40}, 0.84, 401, 303, {0, 0, 401, 303},
            Smoke(brushes, kThreeSmokes, 7.5)},
        {"along-the-wall", {-16, 372, 191}, {60, 0, 40}, 1.2, 399, 299, {0, 0, 399, 299}, smoke}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    bool close = true;
    for (const std::uint32_t samples : {1u, kFewSamples, kMultisample}) {
        CHECK(session.Resize(kMultisample, kMultisample, samples, error));
        if (session.SampleCount() != samples || !session.EffectAccess().depth) {
            Require(samples == kFewSamples, "The usual sample counts are not available");
            std::printf("%u samples are not available\n", samples);
            continue;
        }
        for (const View& view : views) {
            CHECK(session.Resize(static_cast<std::uint32_t>(view.width), static_cast<std::uint32_t>(view.height),
                samples, error));
            CHECK(Prepare(renderer, session));
            const auto& viewport = view.viewport;
            Camera camera = MakeCamera(view.eye, view.target, view.tanHalfWidth, viewport.width, viewport.height);
            camera.width = view.width;
            camera.height = view.height;
            camera.viewport = viewport;
            CHECK(session.Render(DrawScene(faces, camera), error));
            const std::vector<float> depths = ReadDepthSamples(session, error);
            const Picture scene = ReadPicture(session);
            const std::vector<Expected> exact = Calculate(faces, camera, view.puffs, depths, samples, 1);
            for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
                const PassReference reference(camera, view.puffs, depths, samples,
                    quality == softsmoke::SmokeQualityHigh ? kHighRules : kLowRules);
                std::vector<Expected> passes = exact;
                smoke_test::InParallel(viewport.height, [&](int row) {
                    for (int column = 0; column < viewport.width; ++column) {
                        Expected& expected = passes[static_cast<std::size_t>(row) * viewport.width + column];
                        expected.color = reference.Color(column, row, ColorsOfSamples(faces, camera, column, row,
                            &depths[expected.pixel * kSamplesPerTexel], samples));
                    }
                });
                const std::string name = std::to_string(samples) + "x-" + view.name + "-" + QualityName(quality);
                KeepKnownPixels(name, passes, scene, kUnknownPerThousand);
                std::vector<Expected> known = exact;
                KeepKnownPixels(name, known, scene, kUnknownPerThousand);
                const Picture picture = DrawSmoke(session, renderer, faces, camera,
                    MakeFrame(view.puffs, camera, quality));
                Save(picture, camera, name);
                std::size_t otherwise = 0;
                for (const Expected& expected : passes) {
                    otherwise += LargestDifference(expected.color, &picture[expected.pixel * kChannels]) > kRounding;
                }
                const Difference difference = Compare(known, picture);
                const bool passed = otherwise * 1000000 <= passes.size() * kOtherwisePerMillion &&
                    difference.usual <= Limit(quality) && difference.most <= kMostLevels;
                std::printf("%s %s: %zu pixels, %zu unlike the passes, 99.9 %% %d of %d, most %d of %d\n",
                    passed ? "  ok" : "FAIL", name.c_str(), passes.size(), otherwise, difference.usual, Limit(quality),
                    difference.most, kMostLevels);
                close = close && passed;
            }
        }
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The picture is not what the passes of the design give");
}

// Random views --------------------------------------------------------------------------------------------------------

// The views were chosen by their numbers from some hundreds, because an earlier composite missed the limits there.
struct RandomView {
    Camera camera;
    std::uint32_t samples = 1;
    std::vector<smoke_test::Brush> brushes;
    std::size_t firstFigure = 0; // Brushes from here on are figures.
    std::vector<smoke_test::Puff> puffs;
};

struct Start {
    std::uint32_t samples;
    int width;
    int height;
    int kind;
    int smoke;
};

Start StartOf(smoke_test::Random& random) {
    constexpr int kSmokes = 14;
    constexpr int kKinds = 5;
    constexpr std::array<std::array<int, 2>, 4> kSizes{{{{1366, 768}}, {{1920, 1080}}, {{1024, 768}},
        {{1280, 1024}}}};
    Start start{};
    start.samples = random.Below(2) ? kMultisample : 1;
    const auto& size = kSizes[static_cast<std::size_t>(random.Below(static_cast<int>(kSizes.size())))];
    start.width = size[0];
    start.height = size[1];
    start.kind = random.Below(kKinds);
    start.smoke = random.Below(kSmokes);
    return start;
}

// Seven ages, each with one and with three grenades.
std::vector<smoke_test::Puff> RandomSmoke(const std::vector<smoke_test::Brush>& brushes, int number) {
    constexpr std::array<double, 7> kAges{{0.3, 1.0, 3.5, 7.5, 14.9, 20.0, 25.3}};
    return Smoke(brushes, number % 2 ? kThreeSmokes : kOneSmoke, kAges[static_cast<std::size_t>(number / 2)]);
}

// From inside, outside and above, upright or not, through a wide view or a narrow one.
RandomView ViewFromAnywhere(std::uint64_t seed, bool wires) {
    smoke_test::Random random(seed * 7919 + 3);
    const Start start = StartOf(random);
    RandomView view;
    view.samples = start.samples;
    view.brushes = wires ? YardWithWires() : Yard();
    view.firstFigure = view.brushes.size();
    view.puffs = RandomSmoke(view.brushes, start.smoke);
    Vec eye;
    switch (start.kind) {
    case 0:
        eye = {random.Between(-160, 160), random.Between(-160, 40), random.Between(20, 120)};
        break;
    case 1:
        eye = {random.Between(-1500, -300), random.Between(-600, 600), random.Between(20, 500)};
        break;
    case 2:
        eye = {random.Between(-20, 20), random.Between(-20, 20), random.Between(250, 900)};
        break;
    case 3: {
        const auto puff = static_cast<std::size_t>(random.Below(static_cast<int>(view.puffs.size())));
        eye = view.puffs[puff].centre + Vec{random.Between(-5, 5), random.Between(-5, 5), random.Between(-40, 40)};
        break;
    }
    default:
        eye = {random.Between(-300, 410), random.Between(-500, 500), random.Between(10, 200)};
        break;
    }
    const Vec target{random.Between(-60, 200), random.Between(-100, 100), random.Between(0, 100)};
    const bool zoomed = start.kind == 1 && random.Below(2);
    const double tanHalfWidth = zoomed ? random.Between(0.08, 0.4) : random.Between(0.7, 1.4);
    view.camera = MakeCamera(eye, target, tanHalfWidth, start.width, start.height);
    if (random.Below(3) == 0) {
        const double angle = random.Between(-3, 3);
        const Vec right = view.camera.axes.right;
        const Vec up = view.camera.axes.up;
        view.camera.axes.right = right * std::cos(angle) + up * std::sin(angle);
        view.camera.axes.up = up * std::cos(angle) - right * std::sin(angle);
    }
    view.camera.time = random.Between(0, 5000);
    if (random.Below(4) == 0) {
        view.camera.depthRange = {{1, 0.5}};
    }
    return view;
}

// Legs, body and head.
void AddFigure(std::vector<smoke_test::Brush>& brushes, double x, double y, bool turned) {
    const double width = turned ? 6 : 12;
    const double depth = turned ? 12 : 6;
    brushes.push_back(smoke_test::MakeBox({x - width * 0.6, y - depth * 0.6, 0},
        {x + width * 0.6, y + depth * 0.6, 34}));
    brushes.push_back(smoke_test::MakeBox({x - width, y - depth, 34}, {x + width, y + depth, 60}));
    brushes.push_back(smoke_test::MakeBox({x - 4, y - 4, 61}, {x + 4, y + 4, 71}));
}

// What a player sees of others: standing in and behind the smoke, at the end of the wall and beside the box, from near,
// from far away and through the zoom of every rifle.
RandomView ViewOfPlayers(std::uint64_t seed) {
    constexpr int kFigures = 14;
    constexpr double kCrouching = 35;
    constexpr std::array<double, 4> kZooms{{0.0875, 0.117, 0.36, 0.48}};
    RandomView view;
    view.brushes = Yard();
    view.firstFigure = view.brushes.size();
    smoke_test::Random places(seed * 104729 + 11);
    std::vector<Vec> feet;
    for (int figure = 0; figure < kFigures; ++figure) {
        constexpr std::array<std::array<double, 4>, 4> kAreas{{{{-200, 250, -200, 200}}, {{-40, 40, 30, 70}},
            {{20, 110, -110, -30}}, {{200, 410, -300, 300}}}};
        const auto& area = kAreas[static_cast<std::size_t>(places.Below(static_cast<int>(kAreas.size())))];
        const double x = places.Between(area[0], area[1]);
        const double y = places.Between(area[2], area[3]);
        AddFigure(view.brushes, x, y, places.Below(2) == 1);
        feet.push_back({x, y, 0});
    }
    smoke_test::Random random(seed * 7919 + 3);
    const Start start = StartOf(random);
    view.samples = start.samples;
    view.puffs = RandomSmoke(Yard(), start.smoke);
    const double height = random.Below(3) ? kStanding : kCrouching;
    Vec eye;
    double tanHalfWidth = 0;
    if (start.kind == 0) {
        eye = {random.Between(-180, 100), random.Between(-180, 30), height};
        tanHalfWidth = random.Between(0.8, 1.33);
    } else if (start.kind <= 2) {
        eye = {random.Between(-1500, -250), random.Between(-500, 500),
            random.Below(3) ? height : random.Between(60, 300)};
        tanHalfWidth = random.Between(0.8, 1.33);
    } else {
        eye = {random.Between(-2000, -600), random.Between(-600, 600),
            random.Below(3) ? height : random.Between(60, 300)};
        tanHalfWidth = kZooms[static_cast<std::size_t>(random.Below(static_cast<int>(kZooms.size())))];
    }
    const Vec at = feet[static_cast<std::size_t>(random.Below(kFigures))];
    view.camera = MakeCamera(eye, {at.x, at.y, random.Between(20, 70)}, tanHalfWidth, start.width, start.height);
    view.camera.time = random.Between(0, 5000);
    return view;
}

// The same places on a screen of another size.
void Shrink(RandomView& view, int divisor) {
    Camera& camera = view.camera;
    camera.width /= divisor;
    camera.height /= divisor;
    camera.tanHalfHeight = camera.tanHalfWidth * camera.height / camera.width;
    camera.viewport = {0, 0, camera.width, camera.height};
}

struct Seed {
    std::uint64_t number;
    bool wires;
    int divisor;
};

void RandomViews() {
    constexpr std::array<Seed, 18> kSeeds{{{501, false, 1}, {507, false, 1}, {514, false, 1}, {582, false, 1},
        {642, false, 1}, {688, false, 1}, {698, false, 1}, {707, false, 1}, {535, true, 1}, {637, true, 1},
        {720, true, 1}, {737, true, 1}, {756, true, 1}, {890, true, 1}, {586, false, 3}, {692, false, 3},
        {724, true, 3}, {862, true, 3}}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    bool close = true;
    for (const Seed& seed : kSeeds) {
        RandomView view = ViewFromAnywhere(seed.number, seed.wires);
        Shrink(view, seed.divisor);
        CHECK(session.Resize(static_cast<std::uint32_t>(view.camera.width),
            static_cast<std::uint32_t>(view.camera.height), view.samples, error));
        CHECK(Prepare(renderer, session));
        const std::string name = "view-" + std::to_string(seed.number) + "-" + std::to_string(view.samples) + "x-" +
            std::to_string(view.camera.width) + "x" + std::to_string(view.camera.height);
        close = ComparePictures(session, renderer, name, FacesOf(view.brushes), view.camera, view.puffs,
            seed.divisor == 1 ? BlockSize() : 1) && close;
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The picture of a random view differs too much from the calculated one");
}

// How much of white figures shows, in levels for each pixel: the difference between pictures in which only the figures
// are white and pictures in which everything is black.
struct Signal {
    std::vector<double> calculated;
    std::vector<double> drawn;
};

// Whether 3x3 pixels that hide a figure in the calculated picture show it in the drawn one. The limits are those of the
// design for targets in fog.
bool ShowsHiddenFigure(const Signal& signal, int width, int height, double& largestGain) {
    constexpr int kWindow = 3;
    constexpr double kHidden = 4;
    constexpr double kClear = 8;
    bool shows = false;
    for (int top = 0; top + kWindow <= height; ++top) {
        for (int left = 0; left + kWindow <= width; ++left) {
            double calculated = 0;
            double drawn = 0;
            for (int place = 0; place < kWindow * kWindow; ++place) {
                const std::size_t pixel = static_cast<std::size_t>(top + place / kWindow) * width + left +
                    place % kWindow;
                calculated += signal.calculated[pixel] / (kWindow * kWindow);
                drawn += signal.drawn[pixel] / (kWindow * kWindow);
            }
            largestGain = std::max(largestGain, drawn - calculated);
            shows = shows || (calculated < kHidden && drawn > kClear);
        }
    }
    return shows;
}

// Players must not become visible where the calculated smoke hides them.
void Figures() {
    constexpr double kMostGain = 3; // Of a window, in levels.
    constexpr std::array<Seed, 26> kSeeds{{{249, false, 1}, {204, false, 1}, {113, false, 1}, {122, false, 1},
        {126, false, 1}, {216, false, 1}, {112, false, 1}, {167, false, 1}, {202, false, 1}, {161, false, 1},
        {239, false, 1}, {162, false, 1}, {182, false, 1}, {104, false, 1}, {111, false, 1}, {144, false, 1},
        {154, false, 1}, {246, false, 1}, {221, false, 1}, {132, false, 1}, {237, false, 1}, {175, false, 1},
        {920, false, 3}, {990, false, 3}, {1041, false, 3}, {1048, false, 3}}};
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    bool close = true;
    for (const Seed& seed : kSeeds) {
        RandomView view = ViewOfPlayers(seed.number);
        Shrink(view, seed.divisor);
        const Camera& camera = view.camera;
        CHECK(session.Resize(static_cast<std::uint32_t>(camera.width), static_cast<std::uint32_t>(camera.height),
            view.samples, error));
        CHECK(Prepare(renderer, session));
        const std::string name = "players-" + std::to_string(seed.number) + "-" + std::to_string(view.samples) + "x-" +
            std::to_string(camera.width) + "x" + std::to_string(camera.height);
        close = ComparePictures(session, renderer, name, FacesOf(view.brushes), camera, view.puffs,
            seed.divisor == 1 ? BlockSize() : 1) && close;

        std::array<std::vector<Face>, 2> faces;
        for (const bool white : {false, true}) {
            faces[white] = FacesOf(view.brushes);
            for (Face& face : faces[white]) {
                face.color = {{0, 0, 0}};
            }
        }
        const std::vector<smoke_test::Brush> figures(view.brushes.begin() +
            static_cast<std::ptrdiff_t>(view.firstFigure), view.brushes.end());
        const std::size_t firstFace = faces[1].size() - FacesOf(figures).size();
        for (std::size_t face = firstFace; face < faces[1].size(); ++face) {
            faces[1][face].color = {{1, 1, 1}};
        }
        std::array<Picture, 2> scenes;
        for (const bool white : {false, true}) {
            CHECK(session.Render(DrawScene(faces[white], camera), error));
            scenes[white] = ReadPicture(session);
        }
        const std::vector<float> depths = ReadDepthSamples(session, error);
        const smoke_test::ReferenceSmoke smoke(view.puffs, TestSprite(), camera.eye);
        // Where two polygons lie so close to each other that the depth does not tell which one the scene shows.
        constexpr double kUnknown = -1;
        Signal signal;
        signal.calculated.resize(static_cast<std::size_t>(camera.width) * camera.height);
        std::atomic<std::size_t> pixels{0};
        std::atomic<std::size_t> unknown{0};
        smoke_test::InParallel(camera.height, [&](int row) {
            for (int column = 0; column < camera.width; ++column) {
                const std::size_t pixel = static_cast<std::size_t>(row) * camera.width + column;
                if (scenes[0][pixel * kChannels] == scenes[1][pixel * kChannels]) {
                    continue;
                }
                ++pixels;
                const float* stored = &depths[pixel * kSamplesPerTexel];
                const SampleColors colors = ColorsOfSamples(faces[1], camera, column, row, stored, view.samples);
                double white = 0;
                for (std::uint32_t sample = 0; sample < view.samples; ++sample) {
                    white += colors[sample][0] / view.samples;
                }
                if (std::abs(white - scenes[1][pixel * kChannels]) > 1) {
                    ++unknown;
                    signal.calculated[pixel] = kUnknown;
                    continue;
                }
                const Vec ray = camera.Ray(column + 0.5, row + 0.5);
                const Vec direction = Normalized(ray);
                const smoke_test::Shade shade = smoke.ShadeOf(direction, camera.time, TestNoise());
                for (std::uint32_t sample = 0; sample < view.samples; ++sample) {
                    const double depth = camera.EyeDepth(stored[sample]);
                    if (depth > 0 && colors[sample][0] > 0) {
                        signal.calculated[pixel] += colors[sample][0] / view.samples *
                            smoke_test::ReferenceSmoke::Transmission(
                                smoke.OpticalDepth(direction, depth * Length(ray)), shade);
                    }
                }
            }
        });
        // SwiftShader's mirrored depths hide the color of more pixels.
        const std::size_t unknownPerThousand = TestBackend() == Backend::Vulkan ? 100 : 10;
        Require(unknown * 1000 <= pixels * unknownPerThousand, name + ": the calculated figures are wrong at " +
            std::to_string(unknown.load()) + " of " + std::to_string(pixels.load()) + " pixels");
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            const auto frame = MakeFrame(view.puffs, camera, quality);
            const Picture black = DrawSmoke(session, renderer, faces[0], camera, frame);
            const Picture white = DrawSmoke(session, renderer, faces[1], camera, frame);
            signal.drawn.assign(signal.calculated.size(), 0);
            for (std::size_t pixel = 0; pixel < signal.drawn.size(); ++pixel) {
                signal.drawn[pixel] = signal.calculated[pixel] == kUnknown ? kUnknown :
                    white[pixel * kChannels] - black[pixel * kChannels];
            }
            double gain = 0;
            const bool shows = ShowsHiddenFigure(signal, camera.width, camera.height, gain);
            const bool passed = !shows && gain <= kMostGain;
            std::printf("%s %s, %s: %zu pixels with figures, 3x3 pixels at most %.2f of %.0f levels clearer%s\n",
                passed ? "  ok" : "FAIL", name.c_str(), QualityName(quality), pixels.load(), gain, kMostGain,
                shows ? ", a hidden figure shows" : "");
            close = close && passed;
        }
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The smoke shows more of the players than the calculated one");
}

// The largest mean difference along a row of the picture, in levels.
double LargestRowDifference(const std::vector<Expected>& calculated, const Picture& picture, const Camera& camera) {
    constexpr int kFewest = 50; // Pixels with smoke
    std::vector<double> sums(static_cast<std::size_t>(camera.height));
    std::vector<int> counts(sums.size());
    for (const Expected& expected : calculated) {
        if (expected.color != expected.background) {
            const std::size_t row = expected.pixel / static_cast<std::size_t>(camera.width);
            sums[row] += LargestDifference(expected.color, &picture[expected.pixel * kChannels]);
            ++counts[row];
        }
    }
    double largest = 0;
    for (std::size_t row = 0; row < sums.size(); ++row) {
        if (counts[row] >= kFewest) {
            largest = std::max(largest, sums[row] / counts[row]);
        }
    }
    return largest;
}

// A bare floor. From far away the depth changes evenly over it, but so much within a smoke texel that tau does not. An
// error there follows the rows of texels and shows as a line. In small pictures the smoke reaches the edges, beyond
// which there are no texels.
void Floors() {
    using Size = std::array<int, 2>;
    constexpr Size kPart{{560, 400}}; // Of a larger picture
    constexpr Size kSmall{{97, 75}};
    struct View {
        const char* name;
        Size size;
        std::uint32_t samples;
        Vec eye;
        Vec target;
        double tanHalfWidth;
        const std::vector<Vec>& grenades;
        double seconds;
    };
    const std::vector<View> views{
        {"floor-1885", kPart, 1, {-1009, -1591, 35}, {138, -121, 15}, 0.0479, kThreeSmokes, 7.5},
        {"floor-2499", kPart, 1, {1260, 2158, 42}, {-136, -44, 30}, 0.0479, kThreeSmokes, 3.5},
        {"floor-1773", kPart, 1, {650, -1650, 19}, {-44, 71, 22}, 0.0479, kOneSmoke, 14.9},
        {"floor-1604", kPart, 1, {348, 1566, 20}, {-49, 76, 11}, 0.0479, kOneSmoke, 14.9},
        {"floor-1640", kPart, 1, {841, 1408, 21}, {-5, -22, 22}, 0.0479, kOneSmoke, 14.9},
        {"floor-1785", kPart, kMultisample, {-779, 1606, 51}, {-85, 38, 28}, 0.064, kThreeSmokes, 14.9},
        {"floor-1619", kPart, kMultisample, {1550, -466, 35}, {43, 95, 29}, 0.0788, kOneSmoke, 7.5},
        {"floor-1963", kPart, 1, {-1864, 615, 24}, {102, 65, 60}, 0.2625, kOneSmoke, 7.5},
        {"floor-2177", kPart, 1, {1384, 1680, 24}, {113, -225, 27}, 0.2625, kOneSmoke, 14.9},
        {"floor-854", kPart, kMultisample, {-95, -847, 48}, {58, 5, 51}, 0.2917, kOneSmoke, 7.5},
        {"floor-927", kPart, kMultisample, {-442, 814, 17}, {17, -23, 12}, 0.098, kOneSmoke, 14.9},
        {"small-632", kSmall, 1, {-631, 29, 19}, {-17, 59, 54}, 0.364, kThreeSmokes, 7.5},
        {"small-309", kSmall, 1, {-121, 284, 43}, {32, -142, 59}, 0.606, kOneSmoke, 7.5},
        {"small-414", kSmall, kMultisample, {64, -410, 42}, {21, 35, 47}, 0.364, kOneSmoke, 14.9},
        {"small-337", kSmall, kMultisample, {52, -333, 53}, {-151, -16, 34}, 1.01, kThreeSmokes, 7.5},
        {"floor-700", kPart, kMultisample, {-700, 60, 20}, {0, 0, 40}, 1.0, kThreeSmokes, 14.9},
    };
    const std::vector<smoke_test::Brush> brushes{{smoke_test::MakePlane({0, 0, 1}, 0)}};
    auto faces = FacesOf(brushes);
    for (Face& face : faces) {
        face.color = {{0, 0, 0}};
    }
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    bool close = true;
    for (const View& view : views) {
        CHECK(session.Resize(static_cast<std::uint32_t>(view.size[0]), static_cast<std::uint32_t>(view.size[1]),
            view.samples, error));
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera(view.eye, view.target, view.tanHalfWidth, view.size[0], view.size[1]);
        const auto puffs = Smoke(brushes, view.grenades, view.seconds);
        CHECK(session.Render(DrawScene(faces, camera), error));
        const std::vector<float> depths = ReadDepthSamples(session, error);
        const Picture scene = ReadPicture(session);
        auto calculated = Calculate(faces, camera, puffs, depths, view.samples, 1);
        // The horizon, where the depth says little about the place.
        KeepKnownPixels(view.name, calculated, scene, 5);
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            const Picture picture = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
            Save(picture, camera, std::string(view.name) + "-" + QualityName(quality));
            const Difference difference = Compare(calculated, picture);
            const double row = LargestRowDifference(calculated, picture, camera);
            const double mostAlongRow = quality == softsmoke::SmokeQualityHigh ? 1 : 2;
            const bool passed = difference.usual <= Limit(quality) && difference.most <= kMostLevels &&
                row <= mostAlongRow;
            std::printf("%s %s, %s: %zu pixels, 99.9 %% %d of %d, most %d of %d, along a row %.2f of %.0f\n",
                passed ? "  ok" : "FAIL", view.name, QualityName(quality), difference.pixels, difference.usual,
                Limit(quality), difference.most, kMostLevels, row, mostAlongRow);
            close = close && passed;
        }
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The smoke over a floor differs too much from the calculated one");
}

// As many puffs as the client can hold, and more.
void ManyPuffs() {
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kUsualWidth, kUsualHeight, kMultisample, error));
    softsmoke::SoftSmokeRenderer renderer;
    CHECK(Prepare(renderer, session));
    bool close = true;
    for (const int count : {32, 33, 1875, 4000}) {
        const auto puffs = RandomPuffs(count);
        const Camera camera = MakeCamera({-420, 0, 70}, {100, 0, 60}, 1.0, kUsualWidth, kUsualHeight);
        close = ComparePictures(session, renderer, std::to_string(count) + "-puffs", faces, camera, puffs,
            BlockSize()) && close;
    }
    renderer.Release();
    session.Shutdown();
    Require(close, "The picture with many puffs is wrong");
}

// The ways in which the engine divides the depth range: gl_ztrick turns it around, mirrors use half of it.
void DepthRanges() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        std::vector<Picture> usual;
        const std::vector<std::array<double, 2>> ranges{{{0, 1}}, {{0, 0.49999}}, {{1, 0.5}}, {{0, 0.5}}};
        for (const auto& range : ranges) {
            Camera camera = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth, kHeight);
            camera.depthRange = range;
            for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
                const Picture picture = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
                if (usual.size() < 2) {
                    usual.push_back(picture);
                    continue;
                }
                const Picture& expected = usual[quality == softsmoke::SmokeQualityHigh ? 0 : 1];
                std::size_t different = 0;
                for (std::size_t index = 0; index < picture.size(); ++index) {
                    different += std::abs(int(picture[index]) - int(expected[index])) > 1;
                }
                std::printf("%ux, depth range %.5f to %.5f, %s: %zu of %zu values differ\n", samples, range[0],
                    range[1], QualityName(quality), different, picture.size());
                // Rounding moves a few pixels from one side of a threshold to the other.
                Require(different * 1000 <= picture.size(), "The depth range changes the picture");
            }
        }
    }
    renderer.Release();
    session.Shutdown();
}

// The scene goes on after the smoke with the depth that it had.
void SceneContinues() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    // One box before the wall and the smoke's middle, one behind the wall.
    auto later = FacesOf({smoke_test::MakeBox({-150, -60, 20}, {-130, -30, 60}),
        smoke_test::MakeBox({500, -100, 0}, {520, 100, 200})});
    for (Face& face : later) {
        face.color = {{1, 0, 0}};
    }
    for (const std::uint32_t samples : {1u, kMultisample}) {
        GpuSession session;
        CHECK(OpenSession(session, nullptr, error));
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        softsmoke::SoftSmokeRenderer renderer;
        CHECK(Prepare(renderer, session));
        const Camera camera = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth, kHeight);
        const auto frame = MakeFrame(puffs, camera, softsmoke::SmokeQualityHigh);
        // The boxes alone show which pixels they reach.
        CHECK(session.Render(DrawScene(faces, camera), error));
        const auto depthBefore = ReadDepthSamples(session, error);
        CHECK(session.Render(DrawScene(later, camera, false), error));
        const auto depthWithBoxes = ReadDepthSamples(session, error);

        CHECK(session.Render(DrawScene(faces, camera), error));
        CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
        Require(ReadDepthSamples(session, error) == depthBefore, "The smoke changed the depth");
        const Picture smoke = ReadPicture(session);
        CHECK(session.Render(DrawScene(later, camera, false), error));
        Require(ReadDepthSamples(session, error) == depthWithBoxes, "The scene went on with another depth");
        const Picture after = ReadPicture(session);
        std::size_t red = 0;
        for (std::size_t pixel = 0; pixel < after.size() / kChannels; ++pixel) {
            const bool touched = !std::equal(&depthBefore[pixel * kSamplesPerTexel],
                &depthBefore[pixel * kSamplesPerTexel] + kSamplesPerTexel, &depthWithBoxes[pixel * kSamplesPerTexel]);
            red += touched;
            Require(touched || std::equal(&after[pixel * kChannels], &after[pixel * kChannels] + kChannels,
                &smoke[pixel * kChannels]), "The scene after the smoke changed a pixel that it does not reach");
            Require(!touched || after[pixel * kChannels] != smoke[pixel * kChannels],
                "The box over the smoke does not show");
        }
        Require(red > 100, "The box was not drawn");
        // Several views of one frame before anything is submitted: each keeps its own puffs and lists.
        const Camera other = MakeCamera({90, -10, kStanding}, {400, 40, 60}, 1.0, kWidth, kHeight);
        const auto otherPuffs = Smoke(brushes, kThreeSmokes, 3.5);
        const auto otherFrame = MakeFrame(otherPuffs, other, softsmoke::SmokeQualityLow);
        const Picture alone = DrawSmoke(session, renderer, faces, other, otherFrame);
        CHECK(session.Render(DrawScene(faces, camera), error));
        CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
        CHECK(session.Render(DrawScene(faces, other), error));
        CHECK(renderer.Draw(session, session.EffectAccess(), otherFrame, error));
        Require(ReadPicture(session) == alone, "A second view shows something else");
        CHECK(session.Render(DrawScene(faces, camera), error));
        CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
        Require(ReadPicture(session) == smoke, "The first view changed");
        // Both views side by side in one picture.
        const auto half = [&](const Camera& whole, int left) {
            Camera part = whole;
            part.viewport = {left, 0, kWidth / 2, kHeight};
            return part;
        };
        const Camera left = half(camera, 0);
        const Camera right = half(other, kWidth / 2);
        const auto leftFrame = MakeFrame(puffs, left, softsmoke::SmokeQualityHigh);
        const auto rightFrame = MakeFrame(otherPuffs, right, softsmoke::SmokeQualityHigh);
        const auto drawBoth = [&](bool finishBetween) {
            CHECK(session.Render(DrawScene(faces, left), error));
            CHECK(renderer.Draw(session, session.EffectAccess(), leftFrame, error));
            if (finishBetween) {
                CHECK(session.Finish(error));
            }
            CHECK(session.Render(DrawScene(faces, right, false), error));
            CHECK(renderer.Draw(session, session.EffectAccess(), rightFrame, error));
            return ReadPicture(session);
        };
        const Picture apart = drawBoth(true);
        Require(drawBoth(false) == apart, "A second view changes the first one before it is drawn");
        renderer.Release();
        session.Shutdown();
    }
}

struct Activity {
    std::uint64_t passes;
    std::uint64_t copies;
    std::uint64_t effects;
    std::size_t uploads;
    unsigned binds;
};

Activity ActivityOf(const GpuSession& session) {
    const auto& counters = session.Diagnostics();
    return {counters.renderPasses, counters.copyPasses, counters.effectDraws, uploadedTexels, sceneBindings.samplers};
}

// Without a visible puff nothing happens, not even with a renderer that is not ready.
void NoPuffs() {
    constexpr int kSize = 256;
    const auto faces = FacesOf(Yard());
    const auto puffs = Smoke(Yard(), kOneSmoke, 7.5);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kSize, kSize, kMultisample, error));
    session.EnableDiagnostics(true);
    const Camera camera = MakeCamera({-260, 0, kStanding}, {-900, 0, kStanding}, 1.0, kSize, kSize);
    const auto behind = MakeFrame({puffs.front()}, camera, softsmoke::SmokeQualityHigh);
    Require(!behind.puffs.empty() && behind.tiles.bounds.right == 0, "The puff should lie behind the eye");
    const std::vector<softsmoke::SoftSmokeFrame> empty{MakeFrame({}, camera, softsmoke::SmokeQualityHigh), behind,
        softsmoke::SoftSmokeFrame{}};
    softsmoke::SoftSmokeRenderer renderer;
    for (const bool prepared : {false, true}) {
        if (prepared) {
            CHECK(Prepare(renderer, session));
        }
        CHECK(renderer.Ready() == prepared);
        CHECK(session.Render(DrawScene(faces, camera), error));
        const Picture scene = ReadPicture(session);
        const Activity before = ActivityOf(session);
        presentationProbe = {};
        presentationProbe.active = true;
        // Any texture would fail to be created.
        presentationProbe.allocationsUntilFailure = 1;
        for (const auto& frame : empty) {
            CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
        }
        Require(presentationProbe.allocationsUntilFailure == 1, "A view without puffs creates a texture");
        presentationProbe = {};
        const Activity after = ActivityOf(session);
        Require(after.passes == before.passes && after.copies == before.copies && after.effects == before.effects &&
            after.uploads == before.uploads && after.binds == before.binds, "A view without puffs does something");
        Require(ReadPicture(session) == scene, "A view without puffs changes the picture");
        CHECK(renderer.Ready() == prepared);
    }
    // With puffs: the passes of the design, two uploads in one copy, and one more copy for the sprite.
    const Camera toward = MakeCamera({-260, 0, kStanding}, {0, 0, kStanding}, 1.0, kSize, kSize);
    for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
        const Activity before = ActivityOf(session);
        CHECK(renderer.Draw(session, session.EffectAccess(), MakeFrame(puffs, toward, quality), error));
        const Activity after = ActivityOf(session);
        const std::uint64_t passes = quality == softsmoke::SmokeQualityHigh ? 3 : 4;
        CHECK(after.passes - before.passes == passes);
        CHECK(after.copies - before.copies == (quality == softsmoke::SmokeQualityHigh ? 2 : 1));
        CHECK(after.effects - before.effects == 1);
    }
    renderer.Release();
    session.Shutdown();
}

// Everything that can go wrong before and between frames.
void Lifetime() {
    constexpr int kWidth = 200;
    constexpr int kHeight = 150;
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    const Camera camera = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth, kHeight);
    const auto frame = MakeFrame(puffs, camera, softsmoke::SmokeQualityHigh);
    const auto refused = [&](GpuSession& session, softsmoke::SoftSmokeRenderer& renderer,
        const GpuEffectAccess& access, const softsmoke::SoftSmokeFrame& bad) {
        error.clear();
        Require(!renderer.Draw(session, access, bad, error) && !error.empty(), "A draw should fail with a reason");
        error.clear();
    };
    softsmoke::SoftSmokeRenderer renderer;
    CHECK(!renderer.Ready());
    renderer.Release();
    CHECK(!renderer.Prepare(nullptr, kSceneFormat, SDL_GPU_SAMPLECOUNT_1, kWidth, kHeight, error) && !error.empty());

    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(!Prepare(renderer, session) && !renderer.Ready());
    CHECK(session.Resize(kWidth, kHeight, kMultisample, error));
    CHECK(session.Render(DrawScene(faces, camera), error));
    refused(session, renderer, session.EffectAccess(), frame);

    // Every texture fails once. Nothing is ready until the last one exists.
    unsigned failures = 0;
    for (bool complete = false; !complete;) {
        presentationProbe = {};
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = failures + 1;
        error.clear();
        complete = Prepare(renderer, session);
        presentationProbe = {};
        CHECK(renderer.Ready() == complete);
        CHECK(complete == error.empty());
        failures += complete ? 0 : 1;
    }
    std::printf("%u textures\n", failures);
    CHECK(failures == 6);
    // What exists stays.
    const std::size_t uploads = uploadedTexels;
    CHECK(Prepare(renderer, session));
    CHECK(uploadedTexels == uploads);

    const Picture first = DrawSmoke(session, renderer, faces, camera, frame);
    auto noDepth = session.EffectAccess();
    noDepth.depth = nullptr;
    refused(session, renderer, noDepth, frame);
    auto bad = frame;
    bad.viewport.x = 1;
    refused(session, renderer, session.EffectAccess(), bad);
    bad = frame;
    bad.tiles.words.pop_back();
    refused(session, renderer, session.EffectAccess(), bad);
    bad = frame;
    bad.sprite.reset();
    refused(session, renderer, session.EffectAccess(), bad);
    bad = frame;
    bad.farPlane = bad.nearPlane;
    refused(session, renderer, session.EffectAccess(), bad);
    // A refused frame leaves nothing half done.
    Require(DrawSmoke(session, renderer, faces, camera, frame) == first, "A refused frame changed the next one");

    // Another sprite, and the first one again.
    auto dense = std::make_shared<softsmoke::SmokeSprite>(*frame.sprite);
    std::fill(dense->pixels.begin(), dense->pixels.end(), static_cast<std::uint8_t>(255));
    auto other = frame;
    other.sprite = dense;
    Require(DrawSmoke(session, renderer, faces, camera, other) != first, "The new sprite does not show");
    Require(DrawSmoke(session, renderer, faces, camera, frame) == first, "The first sprite does not come back");

    // Other sizes and sample counts, then the first again; then a new device, as after the driver was reset.
    for (int round = 0; round < 2; ++round) {
        for (const std::uint32_t samples : {1u, kMultisample}) {
            for (const int scale : {2, 1}) {
                CHECK(session.Resize(kWidth * scale, kHeight * scale, samples, error));
                const Camera sized = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth * scale,
                    kHeight * scale);
                const Picture picture = DrawSmoke(session, renderer, faces, sized,
                    MakeFrame(puffs, sized, softsmoke::SmokeQualityHigh));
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
    CHECK(session.Render(DrawScene(faces, camera), error));
    CHECK(renderer.Draw(session, session.EffectAccess(), frame, error));
    renderer.Release();
    Require(ReadPicture(session) == first, "Releasing the renderer changed its last frame");
    session.Shutdown();
}

// Two and eight samples, where the backend can read them. The calculated picture knows only four, so this compares the
// places where the pixel shows a single surface.
void OtherSampleCounts() {
    constexpr int kWidth = 480;
    constexpr int kHeight = 360;
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    const Camera camera = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth, kHeight);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    std::array<Picture, 2> scenes;
    std::array<std::array<Picture, 2>, 2> pictures;
    for (const std::uint32_t samples : {4u, 2u, 8u}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        if (session.SampleCount() != samples || !session.EffectAccess().depth) {
            std::printf("%u samples are not available\n", samples);
            continue;
        }
        CHECK(Prepare(renderer, session));
        const std::size_t index = samples == kMultisample ? 0 : 1;
        CHECK(session.Render(DrawScene(faces, camera), error));
        scenes[index] = ReadPicture(session);
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            Picture& picture = pictures[index][static_cast<std::size_t>(quality)];
            picture = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
            if (index == 0) {
                continue;
            }
            const Picture& expected = pictures[0][static_cast<std::size_t>(quality)];
            std::size_t compared = 0;
            std::size_t different = 0;
            for (std::size_t offset = 0; offset < picture.size(); ++offset) {
                if (scenes[0][offset] == scenes[1][offset]) {
                    ++compared;
                    different += std::abs(int(picture[offset]) - int(expected[offset])) > Limit(quality);
                }
            }
            std::printf("%u samples, %s: %zu of %zu values differ\n", samples, QualityName(quality), different,
                compared);
            Require(compared > picture.size() * 9 / 10 && different * 500 <= compared,
                "Another sample count changes the picture");
        }
    }
    renderer.Release();
    session.Shutdown();
}

// Fog -----------------------------------------------------------------------------------------------------------------

// The scene itself stays plain here: what the smoke puts over it does not depend on what is behind it, and the fog of
// the scene has tests of its own.

using cse::fog::Fog;
using cse::fog::Kind;
using cse::volfog::VolumetricFogRenderer;
using softsmoke::SmokeFogKind;

Fog ServerFog(Kind kind, std::array<int, 3> color, int density) {
    Fog fog;
    fog.kind = kind;
    fog.color = color;
    fog.density = density;
    return fog;
}

// Colors that push the smoke in different directions; the last one is limited by white.
const Fog kBlueFog = ServerFog(Kind::Matched, {{120, 140, 200}}, 2000);
const Fog kOrangeFog = ServerFog(Kind::Matched, {{255, 170, 60}}, 3000);
const Fog kFreeFog = ServerFog(Kind::Free, {{150, 190, 140}}, 1000);

// The light of the yard in the afternoon, with room for eyes far away from it.
std::shared_ptr<const cse::volfog::FogMap> BakeYard() {
    static constexpr fog_test::Box kOpen{{-5700, -1700, 0}, {1700, 1700, 700}};
    constexpr double kBorder = 64;
    constexpr float kCubes = 32;
    fog_test::TestMap map;
    map.Paint({kOpen.mins - Vec{kBorder, kBorder, 0}, kOpen.maxs + Vec{kBorder, kBorder, kBorder}},
        cse::volfog::SkyContents);
    map.Paint(kOpen, fog_test::OpenContents);
    map.Paint({{420, -700, 0}, {440, 700, 260}}, cse::volfog::SolidContents);
    map.Paint({{-10, 60, 0}, {6, 420, 200}}, cse::volfog::SolidContents);
    // A roof beside the smoke, so that the sun reaches only a part of it.
    map.Paint({{-160, -400, 300}, {120, -40, 320}}, cse::volfog::SolidContents);
    auto copy = map.Copy(kOpen);
    copy.entities = R"({
"classname" "light_environment"
"angle" "70"
"pitch" "-48"
"_light" "255 226 170 150"
})";
    // Its ceiling is enough of a sky for the smoke, which reads no layer of the sky.
    const auto corner = [&copy](double x, double y) {
        for (const double value : {x, y, kOpen.maxs.z}) {
            copy.skyTriangles.push_back(static_cast<float>(value));
        }
    };
    corner(kOpen.mins.x, kOpen.mins.y);
    corner(kOpen.maxs.x, kOpen.mins.y);
    corner(kOpen.maxs.x, kOpen.maxs.y);
    corner(kOpen.mins.x, kOpen.mins.y);
    corner(kOpen.maxs.x, kOpen.maxs.y);
    corner(kOpen.mins.x, kOpen.maxs.y);
    cse::volfog::FogBake bake(std::move(copy), Fog{}, kCubes, 0);
    auto result = bake.Wait();
    Require(result && result->sun.usable, "The light of the yard was not calculated");
    return result;
}

const std::shared_ptr<const cse::volfog::FogMap>& YardLight() {
    static const std::shared_ptr<const cse::volfog::FogMap> light = BakeYard();
    return light;
}

// As the engine describes it to the smoke. Without the grid it is the flat fog that takes its place.
softsmoke::SmokeFog DescribeFog(const Fog& fog, bool inGrid) {
    const auto flat = cse::fog::ToFlatFog(fog);
    softsmoke::SmokeFog described;
    described.kind = !inGrid ? SmokeFogKind::Flat : fog.kind == Kind::Free ? SmokeFogKind::Free :
        SmokeFogKind::Matched;
    for (std::size_t channel = 0; channel < flat.color.size(); ++channel) {
        described.color[channel] = static_cast<float>(flat.color[channel]);
    }
    described.density = flat.density;
    return described;
}

FogOfView MakeFlatFog(const Fog& fog) {
    FogOfView view;
    view.frame = DescribeFog(fog, false);
    view.before = [flat = cse::fog::ToFlatFog(fog)](Vec, double depth) {
        return smoke_test::FrontFog{fog_test::FlatShare(flat.density, depth),
            {{double(flat.color[0]), double(flat.color[1]), double(flat.color[2])}}};
    };
    return view;
}

FogOfView MakeGridFog(const Fog& fog, const Camera& camera) {
    FogOfView view;
    view.frame = DescribeFog(fog, true);
    view.before = [fog, eye = camera.eye, reference = fog_test::FogReference(fog, *YardLight())](Vec ray,
        double depth) {
        const double length = Length(ray);
        const fog_test::Ray fogRay{eye, ray * (1.0 / length), 1.0 / length};
        // Low adds up the light in fewer steps, which makes no difference worth another picture.
        const auto column = reference.MakeColumn(fogRay, fog_test::HighSteps);
        const fog_test::Haze haze = reference.ReadColumn(column, fogRay, depth);
        constexpr double kSmallest = 0.001;
        const bool isFree = fog.kind == Kind::Free;
        const double share = isFree ? haze.share :
            fog_test::FlatShare(fog.density / double(cse::fog::kDensityScale), depth);
        const double scale = isFree ? 1.0 / std::max(1.0 - haze.share, kSmallest) : 1.0;
        return smoke_test::FrontFog{share, {{haze.light.r * scale, haze.light.g * scale, haze.light.b * scale}}};
    };
    return view;
}

void FillGrid(GpuSession& session, VolumetricFogRenderer& renderer, const Fog& fog, const Camera& camera,
    int quality) {
    cse::volfog::FogViewFrame frame;
    frame.fog = fog;
    const softsmoke::SoftSmokeFrame view = MakeFrame({}, camera, quality);
    std::copy(std::begin(view.eye), std::end(view.eye), frame.eye);
    std::copy(std::begin(view.forward), std::end(view.forward), frame.forward);
    std::copy(std::begin(view.right), std::end(view.right), frame.right);
    std::copy(std::begin(view.up), std::end(view.up), frame.up);
    frame.tanHalfWidth = view.tanHalfWidth;
    frame.tanHalfHeight = view.tanHalfHeight;
    frame.viewport = {camera.viewport.x, camera.height - camera.viewport.y - camera.viewport.height,
        camera.viewport.width, camera.viewport.height};
    frame.quality = quality;
    Require(renderer.Fill(session, frame, error), "The grid was not filled: " + error);
}

// The same without its fog. Its puffs keep the order that they have in fog, because rounding depends on it.
softsmoke::SoftSmokeFrame WithoutFog(softsmoke::SoftSmokeFrame frame) {
    frame.fog = {};
    return frame;
}

void PrepareFog(GpuSession& session, VolumetricFogRenderer& renderer) {
    CHECK(renderer.Prepare(session, error));
    CHECK(renderer.SetMap(session, YardLight(), error));
}

struct FogCase {
    const char* name;
    Fog fog;
    bool inGrid;
    bool strong = false; // Colors smoke clearly at a short distance too.
};

const std::vector<FogCase> kFogCases{{"flat", kOrangeFog, false, true}, {"matched", kBlueFog, true},
    {"matched-orange", kOrangeFog, true, true}, {"free", kFreeFog, true}};

// A cloud over the rim of another one far behind it.
const Sight kTwoClouds{"two-clouds", {-1900, 0, kStanding}, {0, 0, 60}, 0.25, {{0, 0, 0.03}, {-1400, 300, 0.03}}, 7.5};

// Players close together between two clouds, through a narrow view. Beside their edges the composite reads texels that
// show only the ground far behind them. Those know the depth of the far cloud, which must not color the near one.
Sight FiguresBetweenClouds() {
    constexpr double kRow = -750;
    constexpr double kStagger = 20;
    constexpr double kStep = 22;
    constexpr int kFiguresAtEachSide = 4;
    Sight sight{"figures-between-clouds", {-1600, 0, kStanding}, {0, 0, 55}, 0.09, {{0, 0, 0.03}, {-1350, 140, 0.03}},
        7.5};
    for (int figure = -kFiguresAtEachSide; figure <= kFiguresAtEachSide; ++figure) {
        const bool turned = figure % 2 != 0;
        AddFigure(sight.figures, turned ? kRow + kStagger : kRow, kStep * figure, turned);
    }
    return sight;
}

// The smoke in every kind of fog against the calculated one, with the limits that it has without fog.
void PicturesInFog() {
    constexpr int kWidth = 960;
    constexpr int kHeight = 540;
    // Levels by which the fog has to change some pixel of the views from far away, so that the case checks something.
    // Close to the eye there is little fog before the smoke.
    constexpr int kVisible = 20;
    constexpr double kFar = 1000;
    constexpr softsmoke::SmokeViewport kPart{301, 57, 601, 401};
    constexpr std::size_t kParts = 4;
    std::vector<Sight> sights;
    for (const Sight& sight : kSights) {
        if (sight.name == "edge" || sight.name == "inside" || sight.name == "far-zoomed" || sight.name == "above") {
            sights.push_back(sight);
        }
    }
    // Where the grid ends the smoke still has the fog of its last slice.
    sights.push_back({"beyond-the-grid", {-5200, 60, kStanding}, {0, 0, 50}, 0.05, kOneSmoke, 7.5});
    sights.push_back(kTwoClouds);
    sights.push_back(FiguresBetweenClouds());
    // The first ones again in a part of the picture that starts at no edge. There the light of the fog differs enough
    // across the view to show a grid that is read at the wrong place.
    const std::size_t wholePictures = sights.size();
    for (std::size_t index = 0; index < kParts; ++index) {
        Sight part = sights[index];
        part.name += "-in-a-part";
        sights.push_back(part);
    }
    const auto brushes = YardWithWires();
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    bool close = true;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(session.SampleCount() == samples);
        CHECK(Prepare(renderer, session));
        PrepareFog(session, fogRenderer);
        for (std::size_t view = 0; view < sights.size(); ++view) {
            const Sight& sight = sights[view];
            auto visible = brushes;
            visible.insert(visible.end(), sight.figures.begin(), sight.figures.end());
            const auto faces = FacesOf(visible);
            Camera camera = MakeCamera(sight.eye, sight.target, sight.tanHalfWidth, kWidth, kHeight);
            if (view >= wholePictures) {
                camera = MakeCamera(sight.eye, sight.target, sight.tanHalfWidth, kPart.width, kPart.height);
                camera.width = kWidth;
                camera.height = kHeight;
                camera.viewport = kPart;
            }
            camera.farPlane = 2 * kFarPlane;
            const auto puffs = Smoke(brushes, sight.grenades, sight.seconds);
            CHECK(session.Render(DrawScene(faces, camera), error));
            const std::vector<float> depths = ReadDepthSamples(session, error);
            const Picture scene = ReadPicture(session);
            for (const FogCase& fogCase : kFogCases) {
                // The near cloud before the figures takes too little from the other fogs to show a wrong depth.
                if (!sight.figures.empty() && !fogCase.strong) {
                    continue;
                }
                const std::string name = std::to_string(samples) + "x-" + sight.name + "-" + fogCase.name;
                const FogOfView fog = fogCase.inGrid ? MakeGridFog(fogCase.fog, camera) : MakeFlatFog(fogCase.fog);
                auto calculated = Calculate(faces, camera, puffs, depths, samples, BlockSize(), &fog);
                KeepKnownPixels(name, calculated, scene, 5);
                SaveCalculated(calculated, camera, name + "-calculated");
                for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
                    if (fogCase.inGrid) {
                        FillGrid(session, fogRenderer, fogCase.fog, camera, quality);
                    }
                    const Picture plain = DrawSmoke(session, renderer, faces, camera,
                        MakeFrame(puffs, camera, quality));
                    const Picture picture = DrawSmoke(session, renderer, faces, camera,
                        MakeFrame(puffs, camera, quality, fog.frame));
                    Save(picture, camera, name + "-" + QualityName(quality));
                    CheckOutside(name, calculated, scene, picture, Limit(quality));
                    int changed = 0;
                    for (std::size_t index = 0; index < picture.size(); ++index) {
                        changed = std::max(changed, std::abs(int(picture[index]) - int(plain[index])));
                    }
                    const Difference difference = Compare(calculated, picture);
                    const bool passes = difference.usual <= Limit(quality) && difference.most <= kMostLevels &&
                        (changed >= kVisible || Length(sight.eye) < kFar);
                    std::printf("%s %s, %s: %zu pixels, mean %.3f, 99.9 %% %d of %d, most %d of %d, fog changes %d\n",
                        passes ? "  ok" : "FAIL", name.c_str(), QualityName(quality), difference.pixels,
                        difference.mean, difference.usual, Limit(quality), difference.most, kMostLevels, changed);
                    close = close && passes;
                }
            }
        }
    }
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
    Require(close, "The smoke in fog differs too much from the calculated one");
}

// At the rim of a cloud its outermost puffs hide nothing yet. Fog must not make them visible as an edge on a cloud far
// behind them, so a step between two neighbouring pixels may hardly be larger than without fog.
void EdgesInFog() {
    constexpr int kWidth = 1280;
    constexpr int kHeight = 720;
    constexpr std::size_t kColors = 3;
    constexpr int kLargestStep = 5; // Levels
    const Fog sand = ServerFog(Kind::Matched, {{200, 190, 170}}, 1000);
    const Fog blue = ServerFog(Kind::Matched, {{120, 140, 200}}, 1000);
    const Fog freeBlue = ServerFog(Kind::Free, {{120, 140, 200}}, 800);
    const std::vector<FogCase> fogCases{{"flat-sand", sand, false}, {"matched-sand", sand, true},
        {"matched-blue", blue, true}, {"free-blue", freeBlue, true}};
    // Nothing but the floor, so that all edges are those of the smoke.
    const std::vector<smoke_test::Brush> brushes{{smoke_test::MakePlane({0, 0, 1}, 0)}};
    const auto faces = FacesOf(brushes);
    const Camera camera = MakeCamera(kTwoClouds.eye, kTwoClouds.target, kTwoClouds.tanHalfWidth, kWidth, kHeight);
    const auto puffs = Smoke(brushes, kTwoClouds.grenades, kTwoClouds.seconds);
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    bool smooth = true;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        PrepareFog(session, fogRenderer);
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            const Picture plain = DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality));
            for (const FogCase& fogCase : fogCases) {
                if (fogCase.inGrid) {
                    FillGrid(session, fogRenderer, fogCase.fog, camera, quality);
                }
                const Picture picture = DrawSmoke(session, renderer, faces, camera,
                    MakeFrame(puffs, camera, quality, DescribeFog(fogCase.fog, fogCase.inGrid)));
                const std::string name = std::to_string(samples) + "x-edges-" + fogCase.name + "-" +
                    QualityName(quality);
                Save(picture, camera, name);
                int largest = 0;
                for (std::size_t row = 0; row < kHeight; ++row) {
                    for (std::size_t column = 1; column < kWidth; ++column) {
                        const std::size_t pixel = (row * kWidth + column) * kChannels;
                        for (std::size_t channel = pixel; channel < pixel + kColors; ++channel) {
                            const int step = std::abs(int(picture[channel]) - int(picture[channel - kChannels]));
                            const int before = std::abs(int(plain[channel]) - int(plain[channel - kChannels]));
                            largest = std::max(largest, step - before);
                        }
                    }
                }
                std::printf("%s %s: fog adds at most %d levels to a step, limit %d\n",
                    largest <= kLargestStep ? "  ok" : "FAIL", name.c_str(), largest, kLargestStep);
                smooth = smooth && largest <= kLargestStep;
            }
        }
    }
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
    Require(smooth, "Fog shows the invisible rim of a cloud");
}

// The smoke covers the same with fog as without. Smoke without light of its own shows only its cover, and fog gives it
// no light, because a hue needs brightness. So the pictures are the same. Only offsets below a ten-thousandth of a
// level pass the limits of the rule, and one of them can tip a value that lies just between two levels to the upper
// one.
void CoverInFog() {
    constexpr std::size_t kTippedPerMillion = 10;
    constexpr int kWidth = 960;
    constexpr int kHeight = 540;
    const auto brushes = YardWithWires();
    auto faces = FacesOf(brushes);
    for (Face& face : faces) {
        face.color = {{1, 1, 1}};
    }
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    softsmoke::SoftSmokeRenderer renderer;
    VolumetricFogRenderer fogRenderer;
    std::size_t covered = 0;
    for (const std::uint32_t samples : {1u, kMultisample}) {
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(Prepare(renderer, session));
        PrepareFog(session, fogRenderer);
        for (const Sight& sight : kSights) {
            const Camera camera = MakeCamera(sight.eye, sight.target, sight.tanHalfWidth, kWidth, kHeight);
            auto puffs = Smoke(brushes, sight.grenades, sight.seconds);
            for (smoke_test::Puff& puff : puffs) {
                puff.grey = 0;
            }
            CHECK(session.Render(DrawScene(faces, camera), error));
            const Picture scene = ReadPicture(session);
            for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
                const Picture without = DrawSmoke(session, renderer, faces, camera,
                    WithoutFog(MakeFrame(puffs, camera, quality, DescribeFog(kBlueFog, false))));
                for (std::size_t index = 0; index < scene.size(); ++index) {
                    covered += scene[index] != without[index];
                }
                for (const FogCase& fogCase : kFogCases) {
                    if (fogCase.inGrid) {
                        FillGrid(session, fogRenderer, fogCase.fog, camera, quality);
                    }
                    const Picture with = DrawSmoke(session, renderer, faces, camera,
                        MakeFrame(puffs, camera, quality, DescribeFog(fogCase.fog, fogCase.inGrid)));
                    std::size_t tipped = 0;
                    for (std::size_t index = 0; index < with.size(); ++index) {
                        const int brighter = int(with[index]) - int(without[index]);
                        Require(brighter == 0 || brighter == 1, "The fog changes how much the smoke covers");
                        tipped += brighter != 0;
                    }
                    Require(tipped * 1000000 <= with.size() * kTippedPerMillion, std::to_string(samples) + "x-" +
                        sight.name + "-" + fogCase.name + ", " + QualityName(quality) +
                        ": the fog changes the cover in " + std::to_string(tipped) + " values");
                }
            }
        }
    }
    std::printf("%zu values with cover, the same in every fog\n", covered);
    Require(covered > std::size_t{kWidth} * kHeight * kChannels, "The smoke covers too little for this test");
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
}

// Flat smoke between two slices of the grid, in dark air that is lit from somewhere on.
void LightInFog() {
    constexpr int kWidth = 160;
    constexpr int kHeight = 90;
    constexpr int kSlice = 32;
    constexpr double kSide = 24;
    constexpr double kStep = 8;
    constexpr int kPuffsAtEachSide = 4;
    constexpr double kHalfWidth = kStep * kPuffsAtEachSide;
    constexpr std::size_t kPuffsAtOnePlace = 6;
    constexpr int kAlpha = 200;
    constexpr int kGrey = 150;
    constexpr int kVisible = 8; // Levels
    const Fog fog = SunnyFog();
    // Several at each place, so that they hide what is behind them.
    std::vector<smoke_test::Puff> puffs;
    for (int row = -kPuffsAtEachSide; row <= kPuffsAtEachSide; ++row) {
        for (int column = -kPuffsAtEachSide; column <= kPuffsAtEachSide; ++column) {
            puffs.insert(puffs.end(), kPuffsAtOnePlace, {{0, kStep * column, kStep * row}, kSide, 0, 0, kAlpha, kGrey});
        }
    }
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kWidth, kHeight, 1, error));
    softsmoke::SoftSmokeRenderer renderer;
    CHECK(Prepare(renderer, session));
    VolumetricFogRenderer fogRenderer;
    CHECK(fogRenderer.Prepare(session, error));
    for (const LitAir& air : LightBetweenSlices(kSlice, kSide)) {
        const Camera camera = MakeCamera({-air.thing, 0, 0}, {0, 0, 0}, kHalfWidth / air.thing, kWidth, kHeight);
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            const auto draw = [&](bool lit) {
                CHECK(fogRenderer.SetMap(session, MapLitBehind(air.light - air.thing, lit), error));
                FillGrid(session, fogRenderer, fog, camera, quality);
                return DrawSmoke(session, renderer, {}, camera,
                    MakeFrame(puffs, camera, quality, DescribeFog(fog, true)));
            };
            const Picture inDark = draw(false);
            const Picture inLight = draw(true);
            int most = 0;
            for (std::size_t offset = 0; offset < inDark.size(); ++offset) {
                most = std::max(most, std::abs(int(inLight[offset]) - int(inDark[offset])));
            }
            const std::string name = std::string(QualityName(quality)) + ", " + air.name;
            std::printf("%s: changes the smoke by %d levels\n", name.c_str(), most);
            Require(air.shows ? most >= kVisible : most == 0, name + ": the smoke has the wrong fog");
        }
    }
    renderer.Release();
    fogRenderer.Release(session);
    session.Shutdown();
}

// Everything that can change around the smoke while there is fog.
void ChangesInFog() {
    constexpr int kWidth = 400;
    constexpr int kHeight = 300;
    const auto brushes = Yard();
    const auto faces = FacesOf(brushes);
    const auto puffs = Smoke(brushes, kOneSmoke, 7.5);
    const Camera camera = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth, kHeight);
    const auto matched = DescribeFog(kBlueFog, true);
    const auto flat = DescribeFog(kBlueFog, false);
    for (const std::uint32_t samples : {1u, kMultisample}) {
        GpuSession session;
        CHECK(OpenSession(session, nullptr, error));
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        session.EnableDiagnostics(true);
        softsmoke::SoftSmokeRenderer renderer;
        CHECK(Prepare(renderer, session));
        VolumetricFogRenderer fogRenderer;
        const auto draw = [&](const softsmoke::SmokeFog& fog, int quality = softsmoke::SmokeQualityHigh) {
            return DrawSmoke(session, renderer, faces, camera, MakeFrame(puffs, camera, quality, fog));
        };
        const auto passesOf = [&](const softsmoke::SmokeFog& fog, int quality) {
            const Activity before = ActivityOf(session);
            CHECK(renderer.Draw(session, session.EffectAccess(), MakeFrame(puffs, camera, quality, fog), error));
            return ActivityOf(session).passes - before.passes;
        };
        // How many textures a draw creates.
        const auto texturesOf = [&](const softsmoke::SmokeFog& fog) {
            constexpr unsigned kMany = 100;
            presentationProbe = {};
            presentationProbe.active = true;
            presentationProbe.allocationsUntilFailure = kMany;
            CHECK(renderer.Draw(session, session.EffectAccess(),
                MakeFrame(puffs, camera, softsmoke::SmokeQualityHigh, fog), error));
            const unsigned created = kMany - presentationProbe.allocationsUntilFailure;
            presentationProbe = {};
            return created;
        };

        // The first fog adds one target and no pass. It goes with the fog, and the smoke is as it was.
        const Picture plain = draw({});
        Require(texturesOf({}) == 0, "Smoke without fog creates a texture");
        Require(texturesOf(flat) == 1, "Smoke in fog needs one texture more");
        Require(texturesOf(flat) == 0, "The texture for fog stays");
        for (const int quality : {softsmoke::SmokeQualityHigh, softsmoke::SmokeQualityLow}) {
            Require(passesOf(flat, quality) == passesOf({}, quality), "Fog adds a pass");
        }
        Require(texturesOf(flat) == 1, "A view without fog does not keep the texture");
        const Picture flatPicture = draw(flat);
        Require(flatPicture != plain, "Flat fog does not show");
        Require(draw({}) == plain, "Smoke without fog changed after fog");

        // Without puffs fog creates and draws nothing.
        presentationProbe = {};
        presentationProbe.active = true;
        presentationProbe.allocationsUntilFailure = 1;
        const Activity before = ActivityOf(session);
        CHECK(renderer.Draw(session, session.EffectAccess(),
            MakeFrame({}, camera, softsmoke::SmokeQualityHigh, flat), error));
        const Activity after = ActivityOf(session);
        Require(presentationProbe.allocationsUntilFailure == 1 && after.passes == before.passes &&
            after.copies == before.copies, "Fog without puffs does something");
        // A failure of the texture for fog only costs the smoke its hue, as long as it lasts.
        const Picture withoutTexture = draw(flat);
        Require(presentationProbe.allocationsUntilFailure == 0, "The texture for fog did not fail");
        presentationProbe = {};
        const Picture withoutHue = DrawSmoke(session, renderer, faces, camera,
            WithoutFog(MakeFrame(puffs, camera, softsmoke::SmokeQualityHigh, flat)));
        Require(withoutTexture == withoutHue, "Smoke without the texture for fog should look as without fog");
        Require(draw(flat) == flatPicture, "A failure changes the next frame");

        // A grid that is not there yet, that comes, that changes with the quality and that goes with the map.
        Require(draw(matched) == flatPicture, "Without a grid there should be flat fog");
        PrepareFog(session, fogRenderer);
        Require(draw(matched) == flatPicture, "An empty grid should not count");
        std::array<Picture, 2> pictures;
        for (const int quality : {softsmoke::SmokeQualityLow, softsmoke::SmokeQualityHigh}) {
            FillGrid(session, fogRenderer, kBlueFog, camera, quality);
            pictures[static_cast<std::size_t>(quality)] = draw(matched, quality);
            Require(pictures[static_cast<std::size_t>(quality)] != draw(flat, quality), "The grid does not show");
        }
        FillGrid(session, fogRenderer, kBlueFog, camera, softsmoke::SmokeQualityLow);
        Require(draw(matched, softsmoke::SmokeQualityLow) == pictures[softsmoke::SmokeQualityLow],
            "Another quality of the fog changes the picture");
        CHECK(fogRenderer.SetMap(session, nullptr, error));
        Require(draw(matched) == flatPicture, "A map without fog keeps the grid");
        CHECK(fogRenderer.SetMap(session, YardLight(), error));

        // Two views side by side in one picture, each with its own fog.
        const auto half = [&](const Camera& whole, int left) {
            Camera part = whole;
            part.viewport = {left, 0, kWidth / 2, kHeight};
            return part;
        };
        const Camera left = half(camera, 0);
        const Camera right = half(MakeCamera({90, -10, kStanding}, {400, 40, 60}, 1.0, kWidth, kHeight), kWidth / 2);
        const auto drawBoth = [&](bool finishBetween) {
            FillGrid(session, fogRenderer, kBlueFog, left, softsmoke::SmokeQualityHigh);
            CHECK(session.Render(DrawScene(faces, left), error));
            CHECK(renderer.Draw(session, session.EffectAccess(),
                MakeFrame(puffs, left, softsmoke::SmokeQualityHigh, matched), error));
            if (finishBetween) {
                CHECK(session.Finish(error));
            }
            FillGrid(session, fogRenderer, kFreeFog, right, softsmoke::SmokeQualityLow);
            CHECK(session.Render(DrawScene(faces, right, false), error));
            CHECK(renderer.Draw(session, session.EffectAccess(),
                MakeFrame(puffs, right, softsmoke::SmokeQualityLow, DescribeFog(kFreeFog, true)), error));
            return ReadPicture(session);
        };
        const Picture apart = drawBoth(true);
        Require(drawBoth(false) == apart, "The fog of a second view changes the smoke of the first");

        // Another size and back, in fog.
        CHECK(session.Resize(kWidth / 2 + 1, kHeight / 2 + 1, samples, error));
        const Camera small = MakeCamera({-260, -20, kStanding}, {400, 30, 50}, 1.0, kWidth / 2 + 1, kHeight / 2 + 1);
        DrawSmoke(session, renderer, faces, small, MakeFrame(puffs, small, softsmoke::SmokeQualityLow, flat));
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        Require(draw(flat) == flatPicture, "Another size changes the smoke in fog");
        renderer.Release();
        fogRenderer.Release(session);
        session.Shutdown();
    }
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 18> kModes{{
    {"single", SinglePicture},
    {"multisample", MultisamplePicture},
    {"sample-counts", OtherSampleCounts},
    {"passes", Passes},
    {"random-views", RandomViews},
    {"players", Figures},
    {"floors", Floors},
    {"sizes", Sizes},
    {"many-puffs", ManyPuffs},
    {"depth-ranges", DepthRanges},
    {"scene-continues", SceneContinues},
    {"no-puffs", NoPuffs},
    {"lifetime", Lifetime},
    {"fog", PicturesInFog},
    {"fog-edges", EdgesInFog},
    {"fog-cover", CoverInFog},
    {"fog-light", LightInFog},
    {"fog-changes", ChangesInFog},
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
