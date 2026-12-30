// Draws with noise and smooth light, against unmarked draws and the reference of ../smooth_light.
#include "gpu_shader_catalog.h"
#include "reference.h"
#include "scene_surfaces.h"
#include "smooth_light_page.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numeric>
#include <random>
#include <string>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr double kFullLevel = 255.0;
constexpr int kColors = 3;
constexpr int kGreys = 256;
constexpr std::size_t kSmoothShaders = 7;

// Draws ---------------------------------------------------------------------------------------------------------------

std::shared_ptr<const TextureObject> Image(int width, int height, std::vector<unsigned char> pixels, Filter filter) {
    auto image = std::make_shared<TextureImage>();
    image->width = width;
    image->height = height;
    image->defined = true;
    image->pixels.assign(pixels.begin(), pixels.end());
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = std::move(image);
    texture->sampler.minification = filter;
    texture->sampler.magnification = filter;
    texture->sampler.wrapS = Wrap::ClampToEdge;
    texture->sampler.wrapT = Wrap::ClampToEdge;
    return texture;
}

std::shared_ptr<const TextureObject> Plain(unsigned char level) {
    return Image(1, 1, {level, level, level, 255}, Filter::Nearest);
}

DrawPacket Marked(DrawPacket draw, SmoothColor mode) {
    draw.raster.smoothColor = mode;
    return draw;
}

DrawPacket Noisy(DrawPacket draw) {
    return Marked(std::move(draw), SmoothColor::Noise);
}

// The surfaces of a scene: tested for depth and not blended. Each lies on the one before it.
std::vector<Variant> SceneVariants() {
    auto variants = Variants();
    for (auto& variant : variants) {
        variant = DepthTested(variant);
        variant.draw.raster.fogGrid = FogGrid::None;
    }
    return variants;
}

bool HasBorder(const Variant& variant) {
    return variant.name.find("border") != std::string::npos;
}

DrawPacket Flat(float level) {
    auto draw = DepthTested({"", Surface(1.0f, 1.0f, FogGrid::None), false}).draw;
    draw.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = false;
    for (auto& vertex : draw.vertices) {
        vertex.color = {{level, level, level, 1.0f}};
    }
    return draw;
}

// Draws that never get noise.
std::vector<Variant> Excluded() {
    auto blended = Flat(0.3f);
    Enable(blended, Capability::Blend);
    blended.raster.blendSource = BlendFactor::SourceAlpha;
    blended.raster.blendDestination = BlendFactor::InverseSourceAlpha;
    auto flat = Flat(0.3f);
    flat.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = false;
    auto depthOnly = Flat(0.3f);
    depthOnly.raster.colorWrite = {{false, false, false, true}};
    auto lines = Flat(0.3f);
    lines.primitive = Primitive::Lines;
    std::vector<Variant> excluded{{"blended", blended, false}, {"without depth test", flat, false},
        {"without color", depthOnly, false}, {"lines", lines, false}};
    for (const auto& variant : SceneVariants()) {
        if (HasBorder(variant)) {
            excluded.push_back(variant);
        }
    }
    // Off the levels of the target, where noise would show.
    for (auto& variant : excluded) {
        for (auto& vertex : variant.draw.vertices) {
            vertex.color = {{0.3f, 0.5f, 0.7f, 1.0f}};
        }
    }
    return excluded;
}

// Pictures ------------------------------------------------------------------------------------------------------------

int Level(const Picture& picture, int x, int y, int channel) {
    return picture[(static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x)) * kChannels +
        static_cast<std::size_t>(channel)];
}

int LargestDifference(const Picture& left, const Picture& right) {
    int largest = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        largest = std::max(largest, std::abs(left[index] - right[index]));
    }
    return largest;
}

void CheckAlpha(const std::string& name, const Picture& left, const Picture& right) {
    for (std::size_t index = kColors; index < left.size(); index += kChannels) {
        if (left[index] != right[index]) {
            Fail(name + ": alpha differs");
        }
    }
}

// Cases ---------------------------------------------------------------------------------------------------------------

// Without a mark, or on draws that never change, everything stays as it is, also in what it costs.
void Untouched() {
    GpuSession session;
    Open(session);
    session.EnableDiagnostics(true);
    const auto today = Draws(SceneVariants(), [](DrawPacket draw) {
        return draw;
    });
    const auto excluded = Draws(Excluded(), [](DrawPacket draw) {
        return draw;
    });
    const auto markedExcluded = Draws(Excluded(), Noisy);
    std::vector<Picture> pictures;
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        Render(session, today);
        createdShaders = 0;
        const auto cost = Measure(session, excluded);
        CheckSame("Draws that never change", Render(session, markedExcluded), Render(session, excluded));
        CHECK(Measure(session, markedExcluded) == cost);
        CHECK(createdShaders == 0);
        pictures.push_back(Render(session, today));
    }
    const auto cost = Measure(session, today);
    CHECK(session.PrepareSmoothColor(error));
    CHECK(createdShaders == kSmoothShaders);
    CHECK(Measure(session, today) == cost);
    for (std::size_t index = 0; index < kSampleCounts.size(); ++index) {
        Open(session, kSampleCounts[index]);
        CheckSame("Unmarked draws beside the shaders", Render(session, today), pictures[index]);
        Render(session, Draws(SceneVariants(), Noisy));
        CheckSame("Unmarked draws after marked ones", Render(session, today), pictures[index]);
    }
}

// Every fragment shader adds noise of at most one level and keeps alpha and what the alpha test leaves out. Marks cost
// no draw, pass or upload.
void Shaders() {
    GpuSession session;
    Open(session);
    session.EnableDiagnostics(true);
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        for (const auto& variant : SceneVariants()) {
            const auto name = variant.name + " at " + std::to_string(session.SampleCount()) + "x";
            const auto today = Render(session, {variant.draw});
            const auto noisy = WithoutSeam(variant, Render(session, {Noisy(variant.draw)}), today);
            if (HasBorder(variant)) {
                CheckSame(name, noisy, today);
                continue;
            }
            CheckDifferent(name, noisy, today);
            CheckAlpha(name, noisy, today);
            CHECK(LargestDifference(noisy, today) == 1);
            const auto cost = Measure(session, {variant.draw});
            CHECK(Measure(session, {Noisy(variant.draw)}) == cost);
        }
    }
}

// Colors that the target holds exactly stay as they are, black and white among them.
void Greys() {
    GpuSession session;
    Open(session);
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        for (int grey = 0; grey < kGreys; ++grey) {
            const auto level = static_cast<unsigned char>(grey);
            auto textured = Flat(1.0f);
            Texture(textured, 0, Plain(level));
            auto lit = textured;
            Texture(lit, 1, Plain(255));
            for (const auto& draw : {Flat(static_cast<float>(grey / kFullLevel)), textured, lit}) {
                const auto picture = Render(session, {Marked(draw, SmoothColor::NoiseAndLight)});
                for (std::size_t index = 0; index < picture.size(); ++index) {
                    CHECK(picture[index] == (index % kChannels == kColors ? 255 : grey));
                }
            }
        }
    }
}

constexpr int kBlurRadius = 9;
constexpr double kBlurDeviation = 3.0;

// The mean error that an eye sees, which blurs the picture by three pixels, against light that rises evenly.
double SeenError(const Picture& picture, double left, double right) {
    std::vector<double> weights;
    for (int offset = -kBlurRadius; offset <= kBlurRadius; ++offset) {
        weights.push_back(std::exp(-offset * offset / (2.0 * kBlurDeviation * kBlurDeviation)));
    }
    const double total = std::accumulate(weights.begin(), weights.end(), 0.0);
    double sum = 0.0;
    int count = 0;
    for (int y = kBlurRadius; y < kSide - kBlurRadius; ++y) {
        for (int x = kBlurRadius; x < kSide - kBlurRadius; ++x) {
            double seen = 0.0;
            for (int down = -kBlurRadius; down <= kBlurRadius; ++down) {
                for (int across = -kBlurRadius; across <= kBlurRadius; ++across) {
                    seen += weights[static_cast<std::size_t>(down + kBlurRadius)] *
                        weights[static_cast<std::size_t>(across + kBlurRadius)] *
                        Level(picture, x + across, y + down, 0);
                }
            }
            sum += std::fabs(seen / (total * total) - (left + (right - left) * (x + 0.5) / kSide));
            ++count;
        }
    }
    return sum / count;
}

// Dark light that rises slowly over a wall. Unmarked, the same wall has to fail.
void Gradient() {
    constexpr double kMostError = 0.05;
    constexpr int kDarkest = 10;
    constexpr int kBrightest = 60;
    constexpr int kStep = 5;
    constexpr unsigned char kTexture = 115; // 0.45
    GpuSession session;
    Open(session);
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        double noisyError = 0.0;
        double plainError = 0.0;
        Picture first;
        int walls = 0;
        for (int light = kDarkest; light < kBrightest; light += kStep) {
            auto wall = Flat(1.0f);
            Texture(wall, 0, Plain(kTexture));
            for (const std::size_t corner : {0, 1, 2, 3}) {
                const bool right = corner == 1 || corner == 2;
                const auto level = static_cast<float>((right ? light + kStep : light) / kFullLevel);
                wall.vertices[corner].color = {{level, level, level, 1.0f}};
            }
            const double left = light * kTexture / kFullLevel;
            const double right = (light + kStep) * kTexture / kFullLevel;
            noisyError += SeenError(Render(session, {Noisy(wall)}), left, right);
            plainError += SeenError(Render(session, {wall}), left, right);
            ++walls;
        }
        noisyError /= walls;
        plainError /= walls;
        std::printf("%ux: mean error %.4f levels with noise, %.4f without\n", session.SampleCount(), noisyError,
            plainError);
        CHECK(noisyError < kMostError);
        CHECK(plainError > 2.0 * kMostError);
    }
}

// The noise belongs to the pixel, so all of its samples get the same.
void SampleCounts() {
    GpuSession session;
    Open(session);
    const auto draw = Noisy(Flat(0.3f));
    const auto single = Render(session, {draw});
    for (const auto samples : kSampleCounts) {
        Open(session, samples);
        CheckSame(std::to_string(samples) + " samples", Render(session, {draw}), single);
    }
}

// Smooth light --------------------------------------------------------------------------------------------------------

struct Wall {
    int width = 0; // In luxels.
    int height = 0;
    std::shared_ptr<const TextureObject> page;
    std::array<light_test::Image, kColors> light;
    std::array<float, 4> place{}; // Left, bottom, right and top on the page.
};

constexpr int kPageTexels = 64;
constexpr int kBlockColumn = 5;
constexpr int kBlockRow = 7;
constexpr int kLightValues = 1024;

// A block of light on a page whose other texels belong to other surfaces.
Wall MakeWall(int width, int height, const std::function<int(int, int, int)>& light) {
    using cse::smoothlight::PageFormat;
    using cse::smoothlight::TexelsPerLuxel;
    std::vector<cse::smoothlight::Luxel> luxels;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            cse::smoothlight::Luxel luxel{};
            for (int color = 0; color < kColors; ++color) {
                luxel.color[color] = static_cast<std::uint16_t>(light(x, y, color));
            }
            luxels.push_back(luxel);
        }
    }
    constexpr std::uint32_t kOther = 0xffff00ffu;
    std::vector<std::uint32_t> texels(static_cast<std::size_t>(kPageTexels) * kPageTexels, kOther);
    auto* block = texels.data() + kBlockRow * kPageTexels + kBlockColumn;
    cse::smoothlight::WriteBlock(luxels.data(), width, height, PageFormat::RGBA8, block, kPageTexels);

    Wall wall;
    wall.width = width;
    wall.height = height;
    std::vector<unsigned char> bytes;
    for (const auto texel : texels) {
        for (const int shift : {0, 8, 16, 24}) {
            bytes.push_back(static_cast<unsigned char>(texel >> shift));
        }
    }
    wall.page = Image(kPageTexels, kPageTexels, bytes, Filter::Linear);
    for (int color = 0; color < kColors; ++color) {
        wall.light[static_cast<std::size_t>(color)] = light_test::ReadPage(block, kPageTexels,
            width * TexelsPerLuxel, height * TexelsPerLuxel, PageFormat::RGBA8, color);
    }
    // From the middle of the first luxel to the middle of the last one.
    const auto place = [](int start, int luxel) {
        return static_cast<float>(start + luxel * TexelsPerLuxel + 1) / kPageTexels;
    };
    wall.place = {{place(kBlockColumn, 0), place(kBlockRow, 0), place(kBlockColumn, width - 1),
        place(kBlockRow, height - 1)}};
    return wall;
}

// The part of the wall from one share of the view's width to its right edge.
DrawPacket Lit(const Wall& wall, SmoothColor mode, float from = 0.0f) {
    auto draw = Flat(1.0f);
    Texture(draw, 0, Plain(255));
    Texture(draw, 1, wall.page);
    const float left = wall.place[0] + (wall.place[2] - wall.place[0]) * from;
    for (const std::size_t corner : {0, 3}) {
        draw.vertices[corner].position[0] = -1.0f + 2.0f * from;
    }
    for (const std::size_t corner : {0, 1, 2, 3}) {
        const bool right = corner == 1 || corner == 2;
        const bool top = corner >= 2;
        draw.vertices[corner].texcoords[1] = {{right ? wall.place[2] : left, wall.place[top ? 3 : 1], 0.0f, 1.0f}};
    }
    return Marked(draw, mode);
}

DrawPacket Blended(DrawPacket draw) {
    Enable(draw, Capability::Blend);
    draw.raster.blendSource = BlendFactor::SourceAlpha;
    draw.raster.blendDestination = BlendFactor::InverseSourceAlpha;
    return draw;
}

using Reading = double (*)(const light_test::Image&, double, double);

// The share of colors within one level of the reference.
double ShareWithinLevel(const Picture& picture, const Wall& wall, Reading read) {
    int within = 0;
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const double s = (x + 0.5) / kSide * (wall.width - 1);
            const double t = (y + 0.5) / kSide * (wall.height - 1);
            for (int color = 0; color < kColors; ++color) {
                const double expected = kFullLevel * read(wall.light[static_cast<std::size_t>(color)], s, t);
                within += std::fabs(Level(picture, x, y, color) - expected) <= 1.0;
            }
        }
    }
    return static_cast<double>(within) / (kSide * kSide * kColors);
}

// The whole range of light with an edge between any two luxels.
Wall RandomWall(int width, int height, std::uint32_t seed) {
    std::mt19937 random(seed);
    return MakeWall(width, height, [&random](int, int, int) {
        return static_cast<int>(random() % kLightValues);
    });
}

void SmoothReading() {
    constexpr double kLeastShare = 0.999;
    constexpr std::array<std::array<int, 2>, 4> kSizes{{{{2, 2}}, {{9, 7}}, {{18, 18}}, {{3, 16}}}};
    GpuSession session;
    Open(session);
    std::uint32_t seed = 1;
    for (const auto samples : {1u, 4u}) {
        Open(session, samples);
        for (const auto& size : kSizes) {
            const auto wall = RandomWall(size[0], size[1], seed++);
            for (const bool blended : {false, true}) {
                const auto change = blended ? Blended : +[](DrawPacket draw) {
                    return draw;
                };
                const auto high = Render(session, {change(Lit(wall, SmoothColor::NoiseAndLight))});
                const auto low = Render(session, {change(Lit(wall, SmoothColor::Noise))});
                const double highShare = ShareWithinLevel(high, wall, light_test::ReadHigh);
                const double lowShare = ShareWithinLevel(low, wall, light_test::ReadLow);
                std::printf("%dx%d luxels at %ux%s: %.5f read four times, %.5f read once\n", size[0], size[1],
                    session.SampleCount(), blended ? ", blended" : "", highShare, lowShare);
                CHECK(highShare >= kLeastShare && lowShare >= kLeastShare);
                CHECK(ShareWithinLevel(low, wall, light_test::ReadHigh) < 0.9);
            }
        }
    }
}

// A decal repeats the light of its wall. Read in another way, it would stand out at the edge of a shadow.
void Decal() {
    constexpr int kDark = 80;
    constexpr int kBright = 900;
    constexpr float kFrom = 0.25f;
    const auto wall = MakeWall(8, 8, [](int x, int y, int) {
        return x + y / 2 < 6 ? kDark : kBright;
    });
    GpuSession session;
    Open(session);
    for (const auto samples : {1u, 4u}) {
        Open(session, samples);
        for (const auto mode : {SmoothColor::Noise, SmoothColor::NoiseAndLight}) {
            const auto bare = Render(session, {Lit(wall, mode)});
            const auto covered = Render(session, {Lit(wall, mode), Blended(Lit(wall, mode, kFrom))});
            CHECK(LargestDifference(bare, covered) <= 1);
        }
        const auto bare = Render(session, {Lit(wall, SmoothColor::NoiseAndLight)});
        const auto wrong = Render(session, {Lit(wall, SmoothColor::NoiseAndLight),
            Blended(Lit(wall, SmoothColor::Noise, kFrom))});
        CHECK(LargestDifference(bare, wrong) > 1);
    }
}

// Failures ------------------------------------------------------------------------------------------------------------

void CheckFailed(GpuSession& session, const std::vector<DrawPacket>& today, const Picture& picture) {
    const auto marked = [&today] {
        auto draws = today;
        for (auto& draw : draws) {
            draw.raster.smoothColor = SmoothColor::NoiseAndLight;
        }
        return draws;
    }();
    CHECK(!session.SmoothColorFailure());
    for (int frame = 0; frame < 3; ++frame) {
        CheckSame("After a failure", Render(session, marked), picture);
        CHECK(session.SmoothColorFailure() && !session.SmoothColorFailure()->empty());
    }
    CHECK(!session.PrepareSmoothColor(error) && error == *session.SmoothColorFailure());
}

// Without one of the shaders, or without the first pipeline, marked draws look as usual.
void Failures() {
    const std::vector<DrawPacket> draws{Lit(RandomWall(9, 7, 1), SmoothColor::Off)};
    for (unsigned failing = 1; failing <= kSmoothShaders + 1; ++failing) {
        GpuSession session;
        Open(session);
        const auto today = Render(session, draws);
        if (failing <= kSmoothShaders) {
            shadersUntilFailure = failing;
        } else {
            pipelinesUntilFailure = 1;
        }
        CheckFailed(session, draws, today);
        CHECK(shadersUntilFailure == 0 && pipelinesUntilFailure == 0);
    }
}

// The shaders belong to the device. A new one starts without them, also after a failure.
void Lifetime() {
    GpuSession session;
    CHECK(!session.PrepareSmoothColor(error) && !session.SmoothColorFailure());
    const auto draw = Flat(0.3f);
    for (int round = 0; round < 3; ++round) {
        Open(session);
        const auto today = Render(session, {draw});
        createdShaders = 0;
        CheckDifferent("Marked draw", Render(session, {Noisy(draw)}), today);
        CHECK(createdShaders == kSmoothShaders);
        CHECK(session.PrepareSmoothColor(error));
        CHECK(createdShaders == kSmoothShaders);
        session.Shutdown();
        Open(session);
        shadersUntilFailure = 1;
        CHECK(!session.PrepareSmoothColor(error) && session.SmoothColorFailure());
        CheckSame("Marked draw after a failure", Render(session, {Noisy(draw)}), today);
        session.Shutdown();
        CHECK(!session.SmoothColorFailure());
    }
}

struct Case {
    const char* name;
    void (*run)();
};
constexpr std::array<Case, 9> kCases{{{"untouched", Untouched}, {"shaders", Shaders}, {"greys", Greys},
    {"gradient", Gradient}, {"sample-counts", SampleCounts}, {"reading", SmoothReading}, {"decal", Decal},
    {"failures", Failures}, {"lifetime", Lifetime}}};

}

int main(int argc, char** argv) {
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    const std::string requested = argc == 2 ? argv[1] : "";
    for (const auto& item : kCases) {
        if (requested == item.name) {
            item.run();
            SDL_Quit();
            std::printf("PASS smooth-light-%s\n", item.name);
            return EXIT_SUCCESS;
        }
    }
    Fail("Unknown smooth light case: " + requested);
}
