// Draws that take their fog from the grid of volumetric fog, and the passes that fill such a grid, each on its own.
// The grids of the first cases are made up, so a wrong texture, slot, layer or place shows at once.
#include "fog_reference.h"
#include "fog_volumes.h"
#include "gpu_shader_catalog.h"
#include "scene_surfaces.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;
using fog_test::Color;
using fog_test::FogReference;
using fog_test::Haze;
using fog_test::Ray;
using fog_test::Vec;

namespace {

constexpr double kPercent = 0.01;
constexpr int kSkyLayer = 64;
constexpr int kLayers = 65;

using Texel = std::array<float, kChannels>;

// Halves --------------------------------------------------------------------------------------------------------------

constexpr int kHalfFractionBits = 10;
constexpr int kHalfExponentBias = 15;
constexpr int kHalfFractionSteps = 1 << kHalfFractionBits;
constexpr int kHalfFractionMask = kHalfFractionSteps - 1;
constexpr int kHalfExponentMask = 31;
constexpr int kHalfSign = 0x8000;

// Zero and everything that a half float holds without loss of its exponent.
std::uint16_t ToHalf(float value) {
    if (value == 0.0f) {
        return 0;
    }
    int exponent = 0;
    const float fraction = std::frexp(std::fabs(value), &exponent);
    const int steps = static_cast<int>(std::lround(fraction * 2.0f * kHalfFractionSteps)) - kHalfFractionSteps;
    const int bits = ((exponent - 1 + kHalfExponentBias) << kHalfFractionBits) + steps;
    CHECK(exponent - 1 + kHalfExponentBias > 0 && exponent - 1 + kHalfExponentBias < kHalfExponentMask);
    return static_cast<std::uint16_t>(bits | (value < 0.0f ? kHalfSign : 0));
}

double FromHalf(std::uint16_t bits) {
    const int exponent = bits >> kHalfFractionBits & kHalfExponentMask;
    const int fraction = bits & kHalfFractionMask;
    CHECK(exponent != kHalfExponentMask);
    const double size = exponent == 0 ? std::ldexp(fraction, 1 - kHalfExponentBias - kHalfFractionBits) :
        std::ldexp(kHalfFractionSteps + fraction, exponent - kHalfExponentBias - kHalfFractionBits);
    return (bits & kHalfSign) != 0 ? -size : size;
}

// Textures ------------------------------------------------------------------------------------------------------------

SDL_GPUTexture* MakeTarget(SDL_GPUDevice* device, SDL_GPUTextureFormat format, const VolumeSize& size) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = size.width;
    info.height = size.height;
    info.layer_count_or_depth = size.layers;
    info.num_levels = 1;
    auto* texture = SDL_CreateGPUTexture(device, &info);
    CHECK(texture);
    return texture;
}

// A view grid with any content. It has to go before its session.
class Grid {
public:
    using Content = std::function<Texel(int, int, int)>;

    Grid(GpuSession& owner, int width, int height, const Content& content,
        const cse::volfog::Grid& sunLight = EvenLight(0), const cse::volfog::Grid& skyLight = EvenLight(0))
        : session(owner), device(owner.EffectAccess().device) {
        std::vector<std::uint16_t> halves;
        for (int layer = 0; layer < kLayers; ++layer) {
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    for (const float value : content(x, y, layer)) {
                        halves.push_back(ToHalf(value));
                    }
                }
            }
        }
        const VolumeSize size{static_cast<Uint32>(width), static_cast<Uint32>(height), kLayers};
        texture = MakeVolume(device, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, size, halves.data(),
            halves.size() * sizeof(halves[0]));
        sun = MakeVolume(device, sunLight);
        sky = MakeVolume(device, skyLight);
        sampler = MakeLinearSampler(device);
    }

    ~Grid() {
        session.SetSceneFog({});
        for (auto* volume : {texture, sun, sky}) {
            SDL_ReleaseGPUTexture(device, volume);
        }
        SDL_ReleaseGPUSampler(device, sampler);
    }

    Grid(const Grid&) = delete;
    Grid& operator=(const Grid&) = delete;

    void Use(const FogSurfaceConstants& constants, const FogFillConstants& fill) {
        SceneFog fog;
        fog.grid = texture;
        fog.sunGrid = sun;
        fog.skyGrid = sky;
        fog.sampler = sampler;
        fog.constants = constants;
        fog.fill = fill;
        session.SetSceneFog(fog);
    }

    // With fog in the slices alone: a density of 0 adds nothing on the rest of the way to a surface. The soft limit of
    // free fog lies so high that it changes nothing.
    void Use(const FogSurfaceConstants& constants) {
        constexpr float kNoLimit = 100000.0f;
        FogFillConstants fill;
        fill.eye[3] = constants.sky[0];
        fill.forward[0] = 1.0f;
        fill.up[3] = kNoLimit;
        Use(constants, fill);
    }

private:
    GpuSession& session;
    SDL_GPUDevice* device;
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTexture* sun = nullptr;
    SDL_GPUTexture* sky = nullptr;
    SDL_GPUSampler* sampler = nullptr;
};

// The slices hold the light of the fog so far and the share that it takes away.
Texel SumTexel(const Haze& haze) {
    return {{static_cast<float>(haze.light.r), static_cast<float>(haze.light.g), static_cast<float>(haze.light.b),
        static_cast<float>(1.0 - haze.share)}};
}

// Matched fog that has one color everywhere.
Texel ColorTexel(const Color& color) {
    constexpr double kShare = 0.5;
    return SumTexel({{color.r * kShare, color.g * kShare, color.b * kShare}, kShare});
}

Texel FogTexel() {
    return ColorTexel({static_cast<double>(kFogColor[0]), static_cast<double>(kFogColor[1]),
        static_cast<double>(kFogColor[2])});
}

FogSurfaceConstants WholeView(bool isFree = false) {
    FogSurfaceConstants constants;
    constants.viewport = {{0.0f, 0.0f, 1.0f / kSide, 1.0f / kSide}};
    constants.sky[0] = isFree ? 1.0f : 0.0f;
    return constants;
}

// Draws ---------------------------------------------------------------------------------------------------------------

DrawPacket Unfogged(DrawPacket draw) {
    draw.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = false;
    draw.raster.fogGrid = FogGrid::None;
    return draw;
}

DrawPacket Unmarked(DrawPacket draw) {
    draw.raster.fogGrid = FogGrid::None;
    return draw;
}

// Rows of a picture run from the bottom to the top.
Color At(const Picture& picture, int x, int y) {
    const auto offset = (static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x)) * kChannels;
    return {static_cast<double>(picture[offset]), static_cast<double>(picture[offset + 1]),
        static_cast<double>(picture[offset + 2])};
}

double Difference(Color a, Color b) {
    return std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b)});
}

// Every pixel against a function of its place.
void CheckPicture(const std::string& name, const Picture& picture, double tolerance,
    const std::function<Color(int, int)>& expected) {
    double worst = 0.0;
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const Color actual = At(picture, x, y);
            const Color wanted = expected(x, y);
            const double difference = Difference(actual, wanted);
            worst = std::max(worst, difference);
            if (difference > tolerance) {
                Fail(name + " at " + std::to_string(x) + "," + std::to_string(y) + ": got " +
                    std::to_string(actual.r) + "," + std::to_string(actual.g) + "," + std::to_string(actual.b) +
                    ", expected " + std::to_string(wanted.r) + "," + std::to_string(wanted.g) + "," +
                    std::to_string(wanted.b));
            }
        }
    }
    std::printf("%s: at most %.2f levels off\n", name.c_str(), worst);
}

double DepthAt(int x, double left, double right) {
    return left + (right - left) * (x + 0.5) / kSide;
}

cse::fog::Fog ServerFog(cse::fog::Kind kind) {
    cse::fog::Fog fog;
    fog.kind = kind;
    fog.color = kFogColor;
    fog.density = static_cast<int>(std::lround(kDensity * cse::fog::kDensityScale));
    return fog;
}

FogReference Reference(const cse::fog::Fog& fog) {
    const auto none = [](Vec) {
        return 0.0;
    };
    return {fog, Vec{0.0, 0.0, 1.0}, 1.0, none, none};
}

// Cases ---------------------------------------------------------------------------------------------------------------

// A grid changes nothing for draws without a mark, and a mark changes nothing without a grid.
void Untouched() {
    GpuSession session;
    Open(session);
    session.EnableDiagnostics(true);
    const auto variants = Variants();
    const auto unmarked = Draws(variants, Unmarked);
    const auto marked = Draws(variants, [](DrawPacket draw) {
        return draw;
    });
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        const auto today = Render(session, unmarked);
        const auto cost = Measure(session, unmarked);
        CHECK(cost.draws > 0 && cost.bindings.pipelines > 0);
        CheckSame("Marked draws without a grid", Render(session, marked), today);
        CHECK(Measure(session, marked) == cost);

        Grid grid(session, 2, 2, [](int, int, int) {
            return Texel{{255.0f, 0.0f, 0.0f, 0.5f}};
        });
        grid.Use(WholeView());
        CheckSame("Unmarked draws beside a grid", Render(session, unmarked), today);
        CHECK(Measure(session, unmarked) == cost);
        CheckDifferent("Marked draws with a grid", Render(session, marked), today);
        session.SetSceneFog({});
        CheckSame("Marked draws after the grid went", Render(session, marked), today);
        CHECK(Measure(session, marked) == cost);
    }
}

// Where a grid holds the server's color everywhere, matched fog is the flat fog of today to the last bit. With another
// color every variant shows that one.
void Constant() {
    GpuSession session;
    Open(session);
    const auto variants = Variants();
    const auto reference = Reference(ServerFog(cse::fog::Kind::Matched));
    const Color other{30.0, 120.0, 250.0};
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        Grid flat(session, 3, 2, [](int, int, int) {
            return FogTexel();
        });
        Grid strange(session, 3, 2, [&other](int, int, int) {
            return ColorTexel(other);
        });
        for (const auto& variant : variants) {
            const auto name = variant.name + " at " + std::to_string(session.SampleCount()) + "x";
            session.SetSceneFog({});
            const auto today = Render(session, {Unmarked(variant.draw)});
            const auto clear = Render(session, {Unfogged(variant.draw)});
            flat.Use(WholeView());
            CheckSameSurface(variant, name, Render(session, {variant.draw}), today);
            strange.Use(WholeView());
            const auto strangePicture = Render(session, {variant.draw});
            CheckDifferent(name + " in strange fog", strangePicture, today);
            if (session.SampleCount() == 1) {
                CheckPicture(name + " in strange fog", strangePicture, 1.0, [&](int x, int y) {
                    const Color surface = At(clear, x, y);
                    // Nothing was drawn where the alpha test failed.
                    return surface.r + surface.g + surface.b == 0.0 ? surface :
                        reference.OverSurface(surface, Haze{other, 1.0}, DepthAt(x, 100.0, 5000.0));
                });
            }
        }
    }
}

// Linear fog, as in water, other formulas and no fog at all stay as they are.
void OtherFog() {
    GpuSession session;
    Open(session);
    Grid grid(session, 2, 2, [](int, int, int) {
        return Texel{{255.0f, 0.0f, 0.0f, 0.5f}};
    });
    for (const bool isFree : {false, true}) {
        grid.Use(WholeView(isFree));
        for (const auto& variant : Variants()) {
            for (const auto mode : {FogMode::Linear, FogMode::Exponential}) {
                auto draw = variant.draw;
                draw.raster.fogMode = mode;
                draw.raster.fogStart = 200.0f;
                draw.raster.fogEnd = 3000.0f;
                CheckSame(variant.name + " in other fog", Render(session, {draw}), Render(session, {Unmarked(draw)}));
            }
            auto off = Unfogged(variant.draw);
            const auto today = Render(session, {off});
            off.raster.fogGrid = FogGrid::Surface;
            CheckSame(variant.name + " without fog", Render(session, {off}), today);
        }
        // A sky with an alpha test, a second texture or a border does not exist. It would keep today's shaders.
        for (const auto& variant : Variants()) {
            if (variant.name != "1 texture") {
                auto draw = variant.draw;
                draw.raster.fogGrid = FogGrid::Sky;
                CheckSame(variant.name + " as sky", Render(session, {draw}), Render(session, {Unmarked(draw)}));
            }
        }
    }
}

// With a black fog color without alpha, additive draws lose light to the fog but add none of its color.
void Additive() {
    static constexpr double kLeft = 0.25;
    GpuSession session;
    Open(session);
    Grid grid(session, 2, 2, [](int, int, int) {
        return SumTexel({{200.0, 190.0, 170.0}, kLeft});
    });
    for (const auto& variant : Variants()) {
        auto draw = variant.draw;
        Enable(draw, Capability::Blend);
        draw.raster.blendSource = BlendFactor::One;
        draw.raster.blendDestination = BlendFactor::One;
        draw.raster.fogColor = {{0, 0, 0, 0}};
        const auto clear = Render(session, {Unfogged(draw)});
        const auto inMatched = [&clear](int x, int y) {
            const double share = fog_test::FlatShare(kDensity, DepthAt(x, 100.0, 5000.0));
            const Color surface = At(clear, x, y);
            return Color{surface.r * share, surface.g * share, surface.b * share};
        };
        const auto inFree = [&clear](int x, int y) {
            const Color surface = At(clear, x, y);
            return Color{surface.r * kLeft, surface.g * kLeft, surface.b * kLeft};
        };
        session.SetSceneFog({});
        CheckPicture("Additive in flat fog, " + variant.name, Render(session, {draw}), 1.0, inMatched);
        grid.Use(WholeView());
        CheckPicture("Additive in matched fog, " + variant.name, Render(session, {draw}), 1.0, inMatched);
        grid.Use(WholeView(true));
        CheckPicture("Additive in free fog, " + variant.name, Render(session, {draw}), 1.0, inFree);
    }
}

// The light that free fog adds is scaled by the alpha of the fog color and the sum is cut at white.
void Free() {
    GpuSession session;
    Open(session);
    const auto reference = Reference(ServerFog(cse::fog::Kind::Free));
    const Haze haze{{90.0, 140.0, 40.0}, 0.625};
    Grid grid(session, 2, 2, [&haze](int, int, int) {
        return SumTexel(haze);
    });
    for (const auto& variant : Variants()) {
        session.SetSceneFog({});
        const auto clear = Render(session, {Unfogged(variant.draw)});
        grid.Use(WholeView(true));
        CheckPicture("Free fog, " + variant.name, Render(session, {variant.draw}), 1.0, [&](int x, int y) {
            const Color surface = At(clear, x, y);
            return surface.r + surface.g + surface.b == 0.0 ? surface :
                reference.OverSurface(surface, haze, DepthAt(x, 100.0, 5000.0));
        });
    }
}

// Layers, cells and the view. The layer of the sky has a color that no surface may show.
void Places() {
    constexpr int kColumns = 8;
    constexpr int kRows = 4;
    static constexpr double kLayerStep = 3.0;
    static constexpr double kColumnStep = 20.0;
    static constexpr double kRowStep = 30.0;
    GpuSession session;
    Open(session);
    Grid grid(session, kColumns, kRows, [](int x, int y, int layer) {
        if (layer == kSkyLayer) {
            return Texel{{0.0f, 255.0f, 255.0f, 0.0f}};
        }
        return Texel{{static_cast<float>(layer * kLayerStep), static_cast<float>(x * kColumnStep),
            static_cast<float>(y * kRowStep), 1.0f}};
    });
    struct View {
        std::array<int, 4> viewport; // As OpenGL has it: from the lower left corner.
        double nearest;
        double farthest;
    };
    // The whole target, a part of it, one that reaches beyond the edges, and depths across the last slice.
    const std::vector<View> views{{{{0, 0, kSide, kSide}}, 0.0, 300.0}, {{{0, 0, kSide, kSide}}, 100.0, 5000.0},
        {{{8, 20, 40, 30}}, 10.0, 2000.0}, {{{-10, -6, 90, 82}}, 10.0, 4000.0}};
    for (std::size_t index = 0; index < views.size(); ++index) {
        const auto& view = views[index];
        const int left = view.viewport[0];
        const int top = kSide - view.viewport[1] - view.viewport[3];
        const int width = view.viewport[2];
        const int height = view.viewport[3];
        auto constants = WholeView(true);
        constants.viewport = {{static_cast<float>(left), static_cast<float>(top), 1.0f / width, 1.0f / height}};
        grid.Use(constants);
        auto draw = Surface(static_cast<float>(view.nearest), static_cast<float>(view.farthest), FogGrid::Surface);
        draw.raster.viewport = view.viewport;
        const auto picture = Render(session, {draw});
        // Filtering has at least 8 bits for the place between two texels.
        constexpr double kFilterSteps = 256.0;
        const double tolerance = 1.0 + std::max({kLayerStep, kColumnStep, kRowStep}) / kFilterSteps;
        CheckPicture("Place in view " + std::to_string(index), picture, tolerance, [&](int x, int y) {
            const double acrossPixels = x + 0.5 - left;
            const double downPixels = kSide - y - 0.5 - top;
            if (acrossPixels < 0.0 || acrossPixels > width || downPixels < 0.0 || downPixels > height) {
                return Color{};
            }
            const double depth = view.nearest + (view.farthest - view.nearest) * acrossPixels / width;
            // The last slice in front of the surface alone, never mixed with the one behind it.
            const int layer = fog_test::SliceBefore(depth);
            const double column = std::clamp(acrossPixels / width * kColumns - 0.5, 0.0, kColumns - 1.0);
            const double row = std::clamp(downPixels / height * kRows - 0.5, 0.0, kRows - 1.0);
            return Color{layer * kLayerStep, column * kColumnStep, row * kRowStep};
        });
    }
}

// A camera of the game.
struct Camera {
    Vec forward;
    Vec right;
    Vec up;
    double tanHalfWidth = 1.0;
    double tanHalfHeight = 0.75;

    Camera(double yaw, double pitch) {
        const double turn = yaw * smoke_test::DegreesToRadians;
        const double lift = pitch * smoke_test::DegreesToRadians;
        forward = {std::cos(lift) * std::cos(turn), std::cos(lift) * std::sin(turn), std::sin(lift)};
        right = {std::sin(turn), -std::cos(turn), 0.0};
        up = smoke_test::Cross(right, forward);
    }

    // Through a place of the view, from -1 to 1 to the right and up. One unit long along the view direction.
    Vec Toward(double across, double upward) const {
        return forward + right * (across * tanHalfWidth) + up * (upward * tanHalfHeight);
    }
};

void Sky() {
    constexpr std::array<double, 4> kPitches{{-60.0, 0.0, 25.0, 80.0}};
    // Fog like dust, black fog, and one so red that the sky's color runs into white.
    const std::vector<std::pair<std::string, Haze>> hazes{{"dust", {{235.0, 180.0, 110.0}, 0.375}},
        {"black", {{0.0, 0.0, 0.0}, 0.5}}, {"red", {{255.0, 0.0, 0.0}, 0.5}}};
    GpuSession session;
    Open(session);
    auto sky = Surface(700.0f, 700.0f, FogGrid::Sky);
    Texture(sky, 0, Checkered(Wrap::Repeat));
    const auto clear = Render(session, {Unfogged(sky)});
    for (const auto kind : {cse::fog::Kind::Matched, cse::fog::Kind::Free}) {
        auto fog = ServerFog(kind);
        fog.skyBrightness = 35;
        const auto reference = Reference(fog);
        const double reach = 3000.0 * kDensity;
        for (const double pitch : kPitches) {
            const Camera camera(30.0, pitch);
            auto constants = WholeView(kind == cse::fog::Kind::Free);
            constants.sky = {{constants.sky[0], static_cast<float>(1.0 - std::exp(-reach * reach)),
                static_cast<float>(fog.skyColor * kPercent), static_cast<float>(fog.skyBrightness * kPercent)}};
            constants.rise = {{static_cast<float>(camera.forward.z),
                static_cast<float>(camera.right.z * camera.tanHalfWidth),
                static_cast<float>(camera.up.z * camera.tanHalfHeight), 0.0f}};
            constants.spread = {{static_cast<float>(camera.tanHalfWidth), static_cast<float>(camera.tanHalfHeight),
                0.0f, 0.0f}};
            for (const auto& named : hazes) {
                const Haze& haze = named.second;
                // Only the last layer counts.
                Grid grid(session, 2, 2, [&haze](int, int, int layer) {
                    return layer != kSkyLayer ? Texel{{0.0f, 255.0f, 0.0f, 1.0f}} :
                        Texel{{static_cast<float>(haze.light.r), static_cast<float>(haze.light.g),
                            static_cast<float>(haze.light.b), static_cast<float>(haze.share)}};
                });
                grid.Use(constants);
                const auto expected = [&](int x, int y) {
                    const Vec ray = camera.Toward((x + 0.5) / kSide * 2.0 - 1.0, (y + 0.5) / kSide * 2.0 - 1.0);
                    return reference.OverSky(At(clear, x, y), haze, ray.z / smoke_test::Length(ray));
                };
                const std::string name = std::string(kind == cse::fog::Kind::Free ? "Free" : "Matched") + " fog, " +
                    named.first + ", over the sky at pitch " + std::to_string(static_cast<int>(pitch));
                const auto picture = Render(session, {sky});
                CheckPicture(name, picture, 1.0, expected);
                // The game switches fog off for the sky.
                auto off = sky;
                off.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = false;
                CheckSame(name + " without the fog switch", Render(session, {off}), picture);
            }
        }
    }
}

DrawPacket InPart(DrawPacket draw, int part, int parts) {
    draw.raster.viewport = {{part * kSide / parts, 0, kSide / parts, kSide}};
    return draw;
}

// Draws with and without fog, with one and with three textures, in any order. Each has to look as it does alone.
void Mixed() {
    constexpr int kParts = 8;
    GpuSession session;
    Open(session);
    Grid grid(session, 2, 2, [](int, int, int) {
        return Texel{{30.0f, 120.0f, 250.0f, 0.5f}};
    });
    grid.Use(WholeView());
    std::vector<DrawPacket> choices;
    for (const auto& variant : Variants()) {
        if (variant.name == "1 texture" || variant.name == "2 textures") {
            choices.push_back(variant.draw);
            choices.push_back(Unmarked(variant.draw));
            choices.push_back(Unfogged(variant.draw));
        }
    }
    auto sky = choices.front();
    sky.raster.fogGrid = FogGrid::Sky;
    choices.push_back(sky);
    std::vector<Picture> alone;
    for (const auto& choice : choices) {
        for (int part = 0; part < kParts; ++part) {
            alone.push_back(Render(session, {InPart(choice, part, kParts)}));
        }
    }
    constexpr unsigned kRounds = 60;
    unsigned random = 12345;
    for (unsigned round = 0; round < kRounds; ++round) {
        std::vector<DrawPacket> draws;
        Picture expected(static_cast<std::size_t>(kSide) * kSide * kChannels);
        for (int part = 0; part < kParts; ++part) {
            constexpr unsigned kFactor = 1103515245;
            constexpr unsigned kStep = 12345;
            random = random * kFactor + kStep;
            const auto choice = static_cast<std::size_t>((random >> 16) % choices.size());
            draws.push_back(InPart(choices[choice], part, kParts));
            const auto& picture = alone[choice * kParts + static_cast<std::size_t>(part)];
            for (int y = 0; y < kSide; ++y) {
                const auto row = static_cast<std::size_t>(y * kSide + part * kSide / kParts) * kChannels;
                std::copy_n(picture.begin() + static_cast<std::ptrdiff_t>(row), kSide / kParts * kChannels,
                    expected.begin() + static_cast<std::ptrdiff_t>(row));
            }
        }
        sceneBindings = {};
        CheckSame("Round " + std::to_string(round), Render(session, draws), expected);
        // Both blocks of the fog are pushed once in a pass; every other push belongs to a draw.
        CHECK(sceneBindings.fragmentUniforms <= draws.size() + 2);
    }
}

// Filling a grid ------------------------------------------------------------------------------------------------------

constexpr int kFillColumns = 12;
constexpr int kFillRows = 8;
constexpr int kTilesAcross = 8;
constexpr int kTilesDown = 9;
constexpr float kNoSky = 65504.0f;

// Slanted stripes of full light and full shade. The far slices are thicker than a stripe, so the light has to be read
// at the middle of each step and nowhere else.
cse::volfog::Grid MapGrid(int shift) {
    constexpr int kStripe = 2; // Cubes along each axis.
    constexpr std::uint8_t kLit = 255;
    cse::volfog::Grid grid;
    const std::array<int, 3> size{{96, 80, 48}};
    const std::array<float, 3> origin{{-1500.0f, -1200.0f, -400.0f}};
    std::copy(size.begin(), size.end(), grid.size);
    std::copy(origin.begin(), origin.end(), grid.origin);
    grid.cell = 32.0f;
    grid.values.reserve(static_cast<std::size_t>(size[0]) * size[1] * size[2]);
    for (int z = 0; z < size[2]; ++z) {
        for (int y = 0; y < size[1]; ++y) {
            for (int x = 0; x < size[0]; ++x) {
                const bool lit = (x + y + z + shift) / kStripe % 2 != 0;
                grid.values.push_back(lit ? kLit : std::uint8_t{0});
            }
        }
    }
    return grid;
}

FogFillConstants MakeFillConstants(const cse::fog::Fog& fog, const cse::volfog::FogMap& map, const Camera& camera,
    Vec eye, int steps) {
    const FillView view{eye, camera.forward, camera.right * camera.tanHalfWidth, camera.up * camera.tanHalfHeight,
        kFillColumns, kFillRows, kTilesAcross, steps};
    return fixture::MakeFillConstants(fog, map, view);
}

// The rest of the way behind the last whole slice: every variant finds the light of the map in its slots and the
// uniform block of the fill.
void Rest() {
    const Haze front{{20.0, 30.0, 40.0}, 0.75};
    auto fog = ServerFog(cse::fog::Kind::Free);
    fog.density = cse::fog::kFreeDensityRange.highest;
    fog.falloff = 0;
    cse::volfog::FogMap map;
    map.sun.usable = true;
    map.sun.direction[0] = 1.0f;
    map.sun.warmth = 0.6f;
    map.sunGrid = EvenLight(51);
    map.skyGrid = EvenLight(204);
    const Camera camera(30.0, 10.0);
    const Vec eye{120.0, -340.0, 64.0};
    const FogReference reference(fog, map);
    const auto fill = MakeFillConstants(fog, map, camera, eye, fog_test::HighSteps);
    GpuSession session;
    Open(session);
    Grid grid(session, 2, 2, [&front](int, int, int) {
        return SumTexel(front);
    }, map.sunGrid, map.skyGrid);
    for (const auto& variant : Variants()) {
        session.SetSceneFog({});
        const auto clear = Render(session, {Unfogged(variant.draw)});
        grid.Use(WholeView(true), fill);
        CheckPicture("Rest of the way, " + variant.name, Render(session, {variant.draw}), 1.0, [&](int x, int y) {
            const Color surface = At(clear, x, y);
            if (surface.r + surface.g + surface.b == 0.0) {
                return surface;
            }
            const Vec toward = camera.Toward((x + 0.5) / kSide * 2.0 - 1.0, (y + 0.5) / kSide * 2.0 - 1.0);
            const Ray ray{eye, smoke_test::Normalized(toward), 1.0 / smoke_test::Length(toward)};
            const double depth = DepthAt(x, 100.0, 5000.0);
            return reference.OverSurface(surface, reference.AddRest({front.light, front.share}, ray, depth), depth);
        });
    }
}

SDL_GPUGraphicsPipeline* MakePipeline(SDL_GPUDevice* device, GpuShaderId vertexId, GpuShaderId fragmentId,
    SDL_GPUTextureFormat format, bool nearest) {
    auto* vertex = CreateGpuShader(device, TestTraits().shaderFormat, vertexId);
    auto* fragment = CreateGpuShader(device, TestTraits().shaderFormat, fragmentId);
    CHECK(vertex && fragment);
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = nearest;
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_MIN;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_MIN;
    SDL_GPUVertexBufferDescription buffer{};
    buffer.pitch = 3 * sizeof(float);
    buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute position{};
    position.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertex;
    info.fragment_shader = fragment;
    if (nearest) {
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = &position;
        info.vertex_input_state.num_vertex_attributes = 1;
    }
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.enable_depth_clip = true;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    auto* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
    CHECK(pipeline);
    SDL_ReleaseGPUShader(device, vertex);
    SDL_ReleaseGPUShader(device, fragment);
    return pipeline;
}

struct Filled {
    std::vector<Haze> atlas;
    std::vector<double> skyDepths;
};

// Reads a texture of half floats back.
class Download {
public:
    Download(SDL_GPUDevice* owner, SDL_GPUCopyPass* copy, SDL_GPUTexture* texture, const VolumeSize& size,
        Uint32 channels)
        : device(owner), values(static_cast<std::size_t>(size.width) * size.height * channels) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = static_cast<Uint32>(values * sizeof(std::uint16_t));
        transfer = SDL_CreateGPUTransferBuffer(device, &info);
        CHECK(transfer);
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = size.width;
        region.h = size.height;
        region.d = 1;
        SDL_GPUTextureTransferInfo destination{};
        destination.transfer_buffer = transfer;
        destination.pixels_per_row = size.width;
        destination.rows_per_layer = size.height;
        SDL_DownloadFromGPUTexture(copy, &region, &destination);
    }

    ~Download() {
        SDL_ReleaseGPUTransferBuffer(device, transfer);
    }

    Download(const Download&) = delete;
    Download& operator=(const Download&) = delete;

    // Only after the commands have finished.
    std::vector<double> Read() const {
        const auto* halves = static_cast<const std::uint16_t*>(SDL_MapGPUTransferBuffer(device, transfer, false));
        CHECK(halves);
        std::vector<double> result;
        for (std::size_t index = 0; index < values; ++index) {
            result.push_back(FromHalf(halves[index]));
        }
        SDL_UnmapGPUTransferBuffer(device, transfer);
        return result;
    }

private:
    SDL_GPUDevice* device;
    std::size_t values;
    SDL_GPUTransferBuffer* transfer = nullptr;
};

// Fills one atlas with the passes in their order and reads it back.
Filled Fill(GpuSession& session, const FogFillConstants& constants, const cse::volfog::FogMap& map) {
    constexpr auto kLight = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    constexpr auto kDepth = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    const VolumeSize cells{kFillColumns, kFillRows};
    const VolumeSize atlas{kFillColumns * kTilesAcross, kFillRows * kTilesDown};
    auto* device = session.EffectAccess().device;
    auto* sampler = MakeLinearSampler(device);
    auto* sun = MakeVolume(device, map.sunGrid);
    auto* sky = MakeVolume(device, map.skyGrid);
    auto* depth = MakeTarget(device, kDepth, cells);
    auto* light = MakeTarget(device, kLight, atlas);
    auto* blocks = MakeTarget(device, kLight, atlas);
    const std::array<SDL_GPUGraphicsPipeline*, 4> pipelines{{
        MakePipeline(device, GpuShaderId::FogSkyVertex, GpuShaderId::FogSkyDepth, kDepth, true),
        MakePipeline(device, GpuShaderId::FogVertex, GpuShaderId::FogLight, kLight, false),
        MakePipeline(device, GpuShaderId::FogVertex, GpuShaderId::FogBlocks, kLight, false),
        MakePipeline(device, GpuShaderId::FogVertex, GpuShaderId::FogSum, kLight, false)}};
    SDL_GPUBufferBinding triangles{};
    CHECK(session.UploadEffectVertices(map.skyTriangles.data(), map.skyTriangles.size() * sizeof(float), triangles,
        error));
    auto* command = session.Commands(error);
    CHECK(command);

    SDL_GPUColorTargetInfo target{};
    target.texture = depth;
    target.clear_color.r = kNoSky;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    auto* pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, pipelines[0]);
    SDL_BindGPUVertexBuffers(pass, 0, &triangles, 1);
    SDL_PushGPUVertexUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass, static_cast<Uint32>(map.skyTriangles.size() / 3), 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    target.load_op = SDL_GPU_LOADOP_DONT_CARE;
    target.texture = light;
    pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, pipelines[1]);
    const std::array<SDL_GPUTextureSamplerBinding, 3> lightInputs{{{sun, sampler}, {sky, sampler}, {depth, sampler}}};
    SDL_BindGPUFragmentSamplers(pass, 0, lightInputs.data(), static_cast<Uint32>(lightInputs.size()));
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    target.texture = blocks;
    pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, pipelines[2]);
    const SDL_GPUTextureSamplerBinding blockInput{light, sampler};
    SDL_BindGPUFragmentSamplers(pass, 0, &blockInput, 1);
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    // The sums replace the light, as in the renderer.
    target.texture = light;
    pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, pipelines[3]);
    const std::array<SDL_GPUTextureSamplerBinding, 2> sumInputs{{{blocks, sampler}, {depth, sampler}}};
    SDL_BindGPUFragmentSamplers(pass, 0, sumInputs.data(), static_cast<Uint32>(sumInputs.size()));
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    auto* copy = SDL_BeginGPUCopyPass(command);
    const Download sumDownload(device, copy, light, atlas, static_cast<Uint32>(kChannels));
    const Download depthDownload(device, copy, depth, cells, 1);
    SDL_EndGPUCopyPass(copy);
    CHECK(session.Finish(error));
    Filled result;
    result.skyDepths = depthDownload.Read();
    const auto values = sumDownload.Read();
    for (std::size_t offset = 0; offset < values.size(); offset += kChannels) {
        result.atlas.push_back({{values[offset], values[offset + 1], values[offset + 2]}, values[offset + 3]});
    }
    for (auto* pipeline : pipelines) {
        SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
    }
    for (auto* texture : {sun, sky, depth, light, blocks}) {
        SDL_ReleaseGPUTexture(device, texture);
    }
    SDL_ReleaseGPUSampler(device, sampler);
    return result;
}

// Two skies: a high one everywhere and a low one over a part of the map. Neither reaches the corner behind which a
// cell has to ask its neighbours.
struct SkyPlane {
    double height;
    double left;
    double right;
    double back;
    double front;
};
constexpr std::array<SkyPlane, 2> kSkies{{{1500.0, -6000.0, 6000.0, -900.0, 9000.0},
    {700.0, 500.0, 1400.0, 0.0, 900.0}}};

std::vector<float> SkyTriangles() {
    std::vector<float> triangles;
    for (const auto& sky : kSkies) {
        const std::array<std::array<double, 2>, 6> corners{{{{sky.left, sky.back}}, {{sky.right, sky.back}},
            {{sky.right, sky.front}}, {{sky.left, sky.back}}, {{sky.right, sky.front}}, {{sky.left, sky.front}}}};
        for (const auto& corner : corners) {
            triangles.insert(triangles.end(), {static_cast<float>(corner[0]), static_cast<float>(corner[1]),
                static_cast<float>(sky.height)});
        }
    }
    return triangles;
}

// The depth of the first sky on a ray, or none.
double SkyDepth(Vec eye, Vec ray) {
    double nearest = kNoSky;
    for (const auto& sky : kSkies) {
        const double depth = (sky.height - eye.z) / ray.z;
        const Vec place = eye + ray * depth;
        if (depth > 0.0 && place.x > sky.left && place.x < sky.right && place.y > sky.back && place.y < sky.front) {
            nearest = std::min(nearest, depth);
        }
    }
    return nearest;
}

double SkyEnd(const std::vector<double>& depths, int column, int row) {
    const double own = depths[static_cast<std::size_t>(row * kFillColumns + column)];
    if (own < kNoSky) {
        return std::clamp(own, 0.5, fog_test::GridDepth);
    }
    double nearest = fog_test::GridDepth;
    for (int y = std::max(row - 1, 0); y <= std::min(row + 1, kFillRows - 1); ++y) {
        for (int x = std::max(column - 1, 0); x <= std::min(column + 1, kFillColumns - 1); ++x) {
            nearest = std::min(nearest, depths[static_cast<std::size_t>(y * kFillColumns + x)]);
        }
    }
    return nearest;
}

// Drivers round the corners of a triangle to parts of a pixel, some to only sixteen. With as few cells as here that
// moves the sky noticeably, so a drawn depth has to be one of those found close to the middle of its cell.
void CheckSkyDepth(const Camera& camera, Vec eye, int column, int row, double drawn) {
    constexpr int kSteps = 8;
    constexpr double kReach = 0.125; // Of a cell, to each side.
    constexpr double kHalfPrecision = 1.0 / 1024.0;
    double nearest = kNoSky;
    double farthest = 0.0;
    for (int y = -kSteps; y <= kSteps; ++y) {
        for (int x = -kSteps; x <= kSteps; ++x) {
            const double across = (column + 0.5 + kReach * x / kSteps) / kFillColumns * 2.0 - 1.0;
            const double upward = 1.0 - (row + 0.5 + kReach * y / kSteps) / kFillRows * 2.0;
            const double depth = SkyDepth(eye, camera.Toward(across, upward));
            nearest = std::min(nearest, depth);
            farthest = std::max(farthest, depth);
        }
    }
    if (drawn < nearest * (1.0 - kHalfPrecision) || drawn > farthest * (1.0 + kHalfPrecision)) {
        Fail("Sky depth of cell " + std::to_string(column) + "," + std::to_string(row) + ": " +
            std::to_string(drawn) + " is not within " + std::to_string(nearest) + " and " +
            std::to_string(farthest));
    }
}

void CheckFill(GpuSession& session, const cse::fog::Fog& fog, int steps, double yaw, double pitch) {
    // Of the light in the grid and of its share. Filtering has at least 8 bits for the place between two cubes.
    constexpr double kLightTolerance = 1.0;
    constexpr double kShareTolerance = 0.002;
    const bool isFree = fog.kind == cse::fog::Kind::Free;
    cse::volfog::FogMap map;
    const Vec toSun = smoke_test::Normalized(Vec{0.4, 0.5, 0.7});
    map.sun.usable = true;
    map.sun.direction[0] = static_cast<float>(toSun.x);
    map.sun.direction[1] = static_cast<float>(toSun.y);
    map.sun.direction[2] = static_cast<float>(toSun.z);
    map.sun.warmth = 0.6f;
    map.sunGrid = MapGrid(0);
    map.skyGrid = MapGrid(1);
    map.skyTriangles = SkyTriangles();
    const Camera camera(yaw, pitch);
    const Vec eye{120.0, -340.0, 64.0};
    const auto filled = Fill(session, MakeFillConstants(fog, map, camera, eye, steps), map);
    const auto& atlas = filled.atlas;
    const auto& depths = filled.skyDepths;
    const FogReference reference(fog, map);

    const auto toward = [&camera](int column, int row) {
        return camera.Toward((column + 0.5) / kFillColumns * 2.0 - 1.0, 1.0 - (row + 0.5) / kFillRows * 2.0);
    };
    for (int row = 0; row < kFillRows; ++row) {
        for (int column = 0; column < kFillColumns; ++column) {
            CheckSkyDepth(camera, eye, column, row, depths[static_cast<std::size_t>(row * kFillColumns + column)]);
        }
    }
    double worstLight = 0.0;
    double worstShare = 0.0;
    for (int row = 0; row < kFillRows; ++row) {
        for (int column = 0; column < kFillColumns; ++column) {
            const Vec direction = toward(column, row);
            Ray ray;
            ray.eye = eye;
            ray.direction = smoke_test::Normalized(direction);
            ray.depthPerUnit = 1.0 / smoke_test::Length(direction);
            const auto slices = reference.MakeColumn(ray, steps);
            for (int layer = 0; layer < kLayers; ++layer) {
                const bool sky = layer == kSkyLayer;
                const int x = layer % kTilesAcross * kFillColumns + column;
                const int y = layer / kTilesAcross * kFillRows + row;
                Haze actual = atlas[static_cast<std::size_t>(y * kFillColumns * kTilesAcross + x)];
                // The slices hold sums, which count the share that is taken. In front of the sky the fog is finished:
                // that of free fog has the share that is left, that of matched fog always 1. The color of matched fog
                // only counts as far as there is fog in front of the sky.
                Haze expected;
                double weight = 1.0;
                if (sky) {
                    expected = reference.MakeSkySlice(ray, SkyEnd(depths, column, row), steps);
                    weight = isFree ? 1.0 : 1.0 - expected.share;
                    expected.share = isFree ? expected.share : 1.0;
                } else {
                    const auto& sum = slices[static_cast<std::size_t>(layer)];
                    expected = {sum.light, 1.0 - sum.share};
                    if (isFree) {
                        // Light that a picture cannot show is stored in coarse steps, which the soft limit evens out.
                        expected.light = fog_test::LimitLight(fog, expected.light);
                        actual.light = fog_test::LimitLight(fog, actual.light);
                    }
                }
                const double light = Difference(actual.light, expected.light) * weight;
                const double share = std::fabs(actual.share - expected.share);
                worstLight = std::max(worstLight, light);
                worstShare = std::max(worstShare, share);
                if (light > kLightTolerance || share > kShareTolerance) {
                    Fail("Cell " + std::to_string(column) + "," + std::to_string(row) + ", layer " +
                        std::to_string(layer) + ": light " + std::to_string(actual.light.r) + "," +
                        std::to_string(actual.light.g) + "," + std::to_string(actual.light.b) + " instead of " +
                        std::to_string(expected.light.r) + "," + std::to_string(expected.light.g) + "," +
                        std::to_string(expected.light.b) + ", share " + std::to_string(actual.share) +
                        " instead of " + std::to_string(expected.share));
                }
            }
        }
    }
    std::printf("%s fog, density %d, falloff %d, base %d, yaw %.0f, pitch %.0f: light %.3f, share %.5f off at most\n",
        isFree ? "Free" : "Matched", fog.density, fog.falloff, fog.base, yaw, pitch, worstLight, worstShare);
}

// How free fog thins out with height.
struct HeightFog {
    int falloff;
    int base;
};

void FillPasses() {
    // The last base lies above both skies, where the air behind them starts at full density. Without a falloff the base
    // changes nothing.
    constexpr std::array<HeightFog, 3> kHeights{{{0, 150}, {500, 150}, {500, 3000}}};
    GpuSession session;
    Open(session);
    for (const double pitch : {-35.0, 0.0, 30.0}) {
        for (const double yaw : {40.0, 200.0}) {
            const int steps = yaw < 180.0 ? fog_test::HighSteps : fog_test::LowSteps;
            for (const int density : {0, 100, 500, 1000}) {
                auto fog = ServerFog(cse::fog::Kind::Matched);
                fog.density = density;
                CheckFill(session, fog, steps, yaw, pitch);
                for (const auto& height : kHeights) {
                    fog = ServerFog(cse::fog::Kind::Free);
                    fog.density = density;
                    fog.falloff = height.falloff;
                    fog.base = height.base;
                    CheckFill(session, fog, steps, yaw, pitch);
                }
            }
        }
    }
}

// Noise and smooth light look the same over fog from the grid as over flat fog of the same color. Rounding may differ.
void Noise() {
    constexpr int kMostDifferent = kSide * kSide / 100;
    GpuSession session;
    Open(session);
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        Grid flat(session, 3, 2, [](int, int, int) {
            return FogTexel();
        });
        // Free fog over the sky with colors between two levels.
        Grid thin(session, 3, 2, [](int, int, int) {
            return Texel{{kFogColor[0] / 2.0f + 0.25f, kFogColor[1] / 2.0f + 0.25f, kFogColor[2] / 2.0f + 0.25f, 0.5f}};
        });
        for (const auto& surface : Variants()) {
            auto variant = DepthTested(surface);
            const auto name = variant.name + " with noise at " + std::to_string(session.SampleCount()) + "x";
            const bool border = variant.name.find("border") != std::string::npos;
            flat.Use(WholeView());
            const auto today = Render(session, {variant.draw});
            variant.draw.raster.smoothColor = SmoothColor::NoiseAndLight;
            const auto noisy = Render(session, {variant.draw});
            if (border) {
                CheckSame(name, noisy, today);
                continue;
            }
            CheckDifferent(name, noisy, today);
            const auto flatFog = WithoutSeam(variant, Render(session, {Unmarked(variant.draw)}), noisy);
            int different = 0;
            for (std::size_t index = 0; index < noisy.size(); ++index) {
                CHECK(std::abs(noisy[index] - flatFog[index]) <= 1);
                different += noisy[index] != flatFog[index];
            }
            CHECK(different <= kMostDifferent);
        }
        auto sky = Unfogged(Surface(100.0f, 100.0f, FogGrid::None));
        Texture(sky, 0, Checkered(Wrap::Repeat));
        Enable(sky, Capability::DepthTest);
        sky.raster.fogGrid = FogGrid::Sky;
        thin.Use(WholeView(true));
        const auto today = Render(session, {sky});
        sky.raster.smoothColor = SmoothColor::Noise;
        const auto noisy = Render(session, {sky});
        CheckDifferent("Sky with noise", noisy, today);
        for (std::size_t index = 0; index < noisy.size(); ++index) {
            CHECK(std::abs(noisy[index] - today[index]) <= 1);
        }
    }
}

// The shaders belong to the session. Preparing them twice or after another device was opened works.
void Lifetime() {
    GpuSession session;
    CHECK(!session.PrepareSceneFog(error));
    for (int round = 0; round < 2; ++round) {
        Open(session);
        CHECK(session.PrepareSceneFog(error));
        CHECK(session.PrepareSceneFog(error));
        const auto draw = Variants().front().draw;
        const auto today = Render(session, {draw});
        // Without its sampler or one of the grids of the map there is no grid either.
        auto* texture = session.EffectAccess().color;
        auto* sampler = MakeLinearSampler(session.EffectAccess().device);
        const std::array<SceneFog, 3> incomplete{{{texture, texture, texture, nullptr, {}, {}},
            {texture, nullptr, texture, sampler, {}, {}}, {texture, texture, nullptr, sampler, {}, {}}}};
        for (std::size_t index = 0; index < incomplete.size(); ++index) {
            session.SetSceneFog(incomplete[index]);
            CheckSame("Incomplete grid " + std::to_string(index), Render(session, {draw}), today);
        }
        SDL_ReleaseGPUSampler(session.EffectAccess().device, sampler);
        session.Shutdown();
    }
}

struct Case {
    const char* name;
    void (*run)();
};
constexpr std::array<Case, 12> kCases{{{"untouched", Untouched}, {"constant", Constant}, {"other-fog", OtherFog},
    {"additive", Additive}, {"free", Free}, {"rest", Rest}, {"places", Places}, {"sky", Sky},
    {"mixed", Mixed}, {"noise", Noise}, {"fill", FillPasses}, {"lifetime", Lifetime}}};

}

int main(int argc, char** argv) {
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    const std::string requested = argc == 2 ? argv[1] : "";
    for (const auto& item : kCases) {
        if (requested == item.name) {
            item.run();
            SDL_Quit();
            std::printf("PASS fog-shader-%s\n", item.name);
            return EXIT_SUCCESS;
        }
    }
    Fail("Unknown fog shader case: " + requested);
}
