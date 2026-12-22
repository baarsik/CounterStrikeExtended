// Cases where SDL's drivers differ: filters, row alignment, integer depth bias, descriptor heaps, blits and
// submissions that never present. Every driver must produce the same checked pixels.
#include "gpu_blit.h"
#include "shaders/shader_code.h"
#include "radar_renderer_gpu.h"
#include "session_fixture.h"
#include "../../../src/public/vgui_glass_optics.h"
#include <algorithm>
#include <cmath>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#endif

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr std::size_t kChannels = 4;
constexpr std::size_t kSamplersPerScenePass = 3;
// SDL's Direct3D 12 driver gives each command buffer sampler heaps of this size.
constexpr std::size_t kSamplerHeapDescriptors = 2048;

std::string error;
unsigned swapchainParameterChanges = 0;

// Rows run bottom-up, as glReadPixels returns them.
struct Pixels {
    int width = 0;
    std::vector<unsigned char> bytes;

    Pixel At(int x, int y) const {
        Pixel pixel{};
        const auto offset = (static_cast<std::size_t>(y) * width + x) * kChannels;
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), kChannels, pixel.begin());
        return pixel;
    }
};

std::string Text(const Pixel& pixel) {
    std::string text;
    for (const auto channel : pixel) {
        text += (text.empty() ? "" : ",") + std::to_string(channel);
    }
    return text;
}

void CheckPixel(const std::string& name, const Pixels& image, int x, int y, const Pixel& expected, int tolerance = 0) {
    const auto actual = image.At(x, y);
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        if (std::abs(int(actual[channel]) - int(expected[channel])) > tolerance) {
            Fail(name + " at " + std::to_string(x) + "," + std::to_string(y) + ": got " + Text(actual) +
                ", expected " + Text(expected));
        }
    }
}

Pixels ReadScene(GpuSession& session, int width, int height) {
    Pixels image;
    image.width = width;
    image.bytes.resize(static_cast<std::size_t>(width) * height * kChannels);
    CHECK(session.ReadPixels(0, 0, width, height, static_cast<unsigned>(kChannels), 1, image.bytes.data(), error));
    return image;
}

void Open(GpuSession& session, int side, SDL_Window* window = nullptr) {
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(static_cast<std::uint32_t>(side), static_cast<std::uint32_t>(side), 1, error));
}

FrameSnapshot BlackFrame(int side) {
    FrameSnapshot frame;
    frame.info.width = static_cast<std::uint32_t>(side);
    frame.info.height = static_cast<std::uint32_t>(side);
    frame.events = {MakeClear(kClearColor | kClearDepth, {{0, 0, 0, 1}})};
    return frame;
}

void AddDraw(FrameSnapshot& frame, DrawPacket draw) {
    FrameEvent event;
    event.drawIndex = frame.draws.size();
    frame.events.push_back(event);
    frame.draws.push_back(std::move(draw));
}

DrawPacket Textured(const std::shared_ptr<const TextureObject>& texture, int x, int y, int width, int height) {
    auto draw = Solid(1, 1, 1);
    draw.raster.viewport = {{x, y, width, height}};
    draw.textures[0].enabled2D = true;
    draw.textures[0].environment = EnvironmentMode::Replace;
    draw.resources[0].texture2D = texture;
    constexpr std::array<std::array<float, 4>, 4> kCorners{{{{0, 0, 0, 1}}, {{1, 0, 0, 1}}, {{1, 1, 0, 1}},
        {{0, 1, 0, 1}}}};
    for (std::size_t corner = 0; corner < kCorners.size(); ++corner) {
        draw.vertices[corner].texcoords[0] = kCorners[corner];
        draw.vertices[corner].texcoords[1] = kCorners[corner];
    }
    return draw;
}

// Unique to its texel, so a shifted or repeated row cannot match.
Pixel TexelColor(int x, int y, int seed) {
    constexpr int kByte = 256;
    return {{static_cast<unsigned char>((x * 2 + seed) % kByte), static_cast<unsigned char>((y * 3 + seed) % kByte),
        static_cast<unsigned char>((x * 7 + y * 13 + seed) % kByte), 255}};
}

std::vector<std::uint8_t> TexelBytes(int width, int height, int seed) {
    std::vector<std::uint8_t> bytes;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto color = TexelColor(x, y, seed);
            bytes.insert(bytes.end(), color.begin(), color.end());
        }
    }
    return bytes;
}

std::shared_ptr<TextureImage> ColorImage(int side, const Pixel& color) {
    auto image = std::make_shared<TextureImage>();
    image->width = side;
    image->height = side;
    image->defined = true;
    for (int texel = 0; texel < side * side; ++texel) {
        image->pixels.insert(image->pixels.end(), color.begin(), color.end());
    }
    return image;
}

std::shared_ptr<TextureObject> NearestTexture(std::shared_ptr<const TextureImage> image) {
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = std::move(image);
    texture->sampler.minification = Filter::Nearest;
    texture->sampler.magnification = Filter::Nearest;
    return texture;
}

// Requested anisotropy must not change point sampling, which Direct3D 12 cannot combine with it.
void Anisotropy() {
    constexpr int kSide = 64;
    constexpr int kTexels = 8;
    constexpr int kScale = kSide / kTexels;
    constexpr float kMaximumAnisotropy = 16;
    constexpr std::array<Pixel, 4> kLevelColors{{{{255, 0, 0, 255}}, {{0, 255, 0, 255}}, {{0, 0, 255, 255}},
        {{255, 255, 255, 255}}}};
    GpuSession session;
    Open(session, kSide);
    auto detail = std::make_shared<TextureImage>();
    detail->width = kTexels;
    detail->height = kTexels;
    detail->defined = true;
    detail->pixels = TexelBytes(kTexels, kTexels, 0);
    for (const auto minification : {Filter::Nearest, Filter::Linear, Filter::NearestMipmapNearest,
        Filter::NearestMipmapLinear, Filter::LinearMipmapNearest, Filter::LinearMipmapLinear}) {
        const auto name = "Magnified nearest filter with minification " +
            std::to_string(static_cast<unsigned>(minification));
        auto texture = NearestTexture(detail);
        texture->sampler.minification = minification;
        texture->sampler.requestedAnisotropy = kMaximumAnisotropy;
        for (int level = 1; kTexels >> level > 0; ++level) {
            texture->levels[level] = ColorImage(kTexels >> level, kLevelColors[static_cast<std::size_t>(level)]);
        }
        auto frame = BlackFrame(kSide);
        AddDraw(frame, Textured(texture, 0, 0, kSide, kSide));
        CHECK(session.Render(frame, error));
        const auto image = ReadScene(session, kSide, kSide);
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                CheckPixel(name, image, x, y, TexelColor(x / kScale, y / kScale, 0));
            }
        }
    }
    // A minified quad selects its exact mipmap level.
    for (const auto minification : {Filter::NearestMipmapNearest, Filter::NearestMipmapLinear}) {
        auto texture = NearestTexture(ColorImage(kTexels, kLevelColors[0]));
        texture->sampler.minification = minification;
        texture->sampler.requestedAnisotropy = kMaximumAnisotropy;
        for (int level = 1; kTexels >> level > 0; ++level) {
            texture->levels[level] = ColorImage(kTexels >> level, kLevelColors[static_cast<std::size_t>(level)]);
        }
        auto frame = BlackFrame(kSide);
        for (int level = 0; kTexels >> level > 0; ++level) {
            AddDraw(frame, Textured(texture, level * kTexels, 0, kTexels >> level, kTexels >> level));
        }
        CHECK(session.Render(frame, error));
        const auto image = ReadScene(session, kSide, kSide);
        for (int level = 0; kTexels >> level > 0; ++level) {
            CheckPixel("Minified nearest filter, level " + std::to_string(level), image, level * kTexels, 0,
                kLevelColors[static_cast<std::size_t>(level)]);
        }
    }
    session.Shutdown();
}

// Direct3D 12 needs rows of 256 bytes, which is 64 texels, so narrower uploads are padded.
void NarrowUploads() {
    constexpr int kSide = 128;
    constexpr int kHeight = 9;
    constexpr int kPatchSeed = 101;
    GpuSession session;
    Open(session, kSide);
    session.EnableDiagnostics(true);
    std::uint64_t patches = 0;
    for (const int width : {1, 2, 3, 5, 13, 31, 32, 33, 63, 64, 65, 100, 127, 128}) {
        LegacyState state;
        TextureStore store;
        CHECK(store.Bind(state, TextureTarget::Texture2D, 1) == Status::Ok);
        for (const auto parameter : {TextureParameter::MinFilter, TextureParameter::MagFilter}) {
            CHECK(store.Parameter(state, TextureTarget::Texture2D, parameter,
                static_cast<double>(Filter::Nearest)) == Status::Ok);
        }
        TextureUpload upload;
        upload.width = width;
        upload.height = kHeight;
        upload.bytes = TexelBytes(width, kHeight, 0);
        CHECK(store.Upload(state, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
        const auto render = [&]() {
            auto frame = BlackFrame(kSide);
            AddDraw(frame, Textured(store.Bound(state, TextureTarget::Texture2D), 0, 0, width, kHeight));
            CHECK(session.Render(frame, error));
            return ReadScene(session, kSide, kHeight);
        };
        const auto name = "Upload " + std::to_string(width) + " texels wide";
        const auto whole = render();
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < width; ++x) {
                CheckPixel(name, whole, x, y, TexelColor(x, y, 0));
            }
        }
        // Patch an interior rectangle; everything around it must stay.
        TextureUpload patch;
        patch.x = width / 3;
        patch.y = 2;
        patch.width = std::max(1, width / 2);
        patch.height = kHeight / 2;
        patch.bytes = TexelBytes(patch.width, patch.height, kPatchSeed);
        CHECK(store.Upload(state, TextureTarget::Texture2D, patch, {}, true) == Status::Ok);
        const auto patched = render();
        CHECK(session.Diagnostics().sampledTexturePatches == ++patches);
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool inside = x >= patch.x && x < patch.x + patch.width && y >= patch.y &&
                    y < patch.y + patch.height;
                CheckPixel(name + " after a patch", patched, x, y,
                    inside ? TexelColor(x - patch.x, y - patch.y, kPatchSeed) : TexelColor(x, y, 0));
            }
        }
    }
    session.Shutdown();
}

// Direct3D 12 takes a whole number of depth units. A decal with a smaller bias must still win over its wall.
void PolygonOffset() {
    constexpr int kSide = 16;
    GpuSession session;
    Open(session, kSide);
    const auto wins = [&](float slope, float factor, float units, Compare compare) {
        auto frame = BlackFrame(kSide);
        for (const bool decal : {false, true}) {
            auto draw = Solid(decal ? 0.0f : 1.0f, decal ? 1.0f : 0.0f, 0);
            draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
            draw.raster.depthFunction = compare;
            for (auto& vertex : draw.vertices) {
                vertex.position[2] = 0.3f + slope * vertex.position[0];
            }
            if (decal) {
                draw.raster.enabled.back() = true;
                draw.raster.polygonOffset = {{factor, units}};
            }
            AddDraw(frame, std::move(draw));
        }
        CHECK(session.Render(frame, error));
        const auto image = ReadScene(session, kSide, kSide);
        int green = 0;
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                green += image.At(x, y)[1] == 255 ? 1 : 0;
            }
        }
        return green;
    };
    constexpr int kAll = kSide * kSide;
    struct Case {
        float slope;
        float factor;
        float units;
        Compare compare;
        int expected;
    };
    constexpr float kSlope = 0.25f;
    const std::array<Case, 10> cases{{
        {0, 0, 0, Compare::Less, 0},
        {0, 0, 0, Compare::LessEqual, kAll},
        {0, 0, -4, Compare::Less, kAll},
        {0, 0, -1.5f, Compare::Less, kAll},
        {0, 0, 1.5f, Compare::LessEqual, 0},
        {0, 0, 4, Compare::LessEqual, 0},
        {kSlope, -0.5f, 0, Compare::Less, kAll},
        {kSlope, 0.5f, 0, Compare::LessEqual, 0},
        {kSlope, -1, -1.5f, Compare::Less, kAll},
        {kSlope, 1, 1.5f, Compare::LessEqual, 0},
    }};
    for (const auto& test : cases) {
        const int green = wins(test.slope, test.factor, test.units, test.compare);
        if (green != test.expected) {
            Fail("Polygon offset factor " + std::to_string(test.factor) + " units " + std::to_string(test.units) +
                " slope " + std::to_string(test.slope) + ": " + std::to_string(green) + " decal pixels, expected " +
                std::to_string(test.expected));
        }
    }
    // Less than one unit: an integer bias rounds away from zero. Other drivers may lose it to depth precision.
    for (const float units : {-0.5f, -0.25f}) {
        const int green = wins(0, 0, units, Compare::Less);
        std::printf("Depth bias %.2f: %d of %d decal pixels\n", units, green, kAll);
        CHECK(!TestTraits().integerDepthBias || green == kAll);
    }
    session.Shutdown();
}

constexpr std::uint32_t kSceneSamples = 4;

Pixels RenderScene(GpuSession& session, int side, std::uint32_t samples, std::vector<DrawPacket> draws) {
    CHECK(session.Resize(static_cast<std::uint32_t>(side), static_cast<std::uint32_t>(side), samples, error));
    auto frame = BlackFrame(side);
    for (auto& draw : draws) {
        AddDraw(frame, std::move(draw));
    }
    CHECK(session.Render(frame, error));
    return ReadScene(session, side, side);
}

// A white quad whose texture has the given alpha in each texel. Masked brushes add a lightmap and masked models do not,
// and the two use different shaders.
DrawPacket Masked(int side, int texels, const std::vector<unsigned char>& alpha, float tiles, float reference,
    bool lightmap) {
    auto image = std::make_shared<TextureImage>();
    image->width = texels;
    image->height = texels;
    image->defined = true;
    for (const auto value : alpha) {
        image->pixels.insert(image->pixels.end(), {255, 255, 255, value});
    }
    auto texture = NearestTexture(image);
    texture->sampler.minification = Filter::Linear;
    texture->sampler.magnification = Filter::Linear;
    auto draw = Textured(texture, 0, 0, side, side);
    for (auto& vertex : draw.vertices) {
        vertex.texcoords[0][0] *= tiles;
        vertex.texcoords[0][1] *= tiles;
    }
    if (lightmap) {
        auto white = std::make_shared<TextureImage>();
        white->width = 1;
        white->height = 1;
        white->defined = true;
        white->pixels = {255, 255, 255, 255};
        draw.textures[1].enabled2D = true;
        draw.textures[1].environment = EnvironmentMode::Modulate;
        draw.resources[1].texture2D = NearestTexture(white);
    }
    draw.raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = true;
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.alphaFunction = Compare::Greater;
    draw.raster.alphaReference = reference;
    return draw;
}

// Masked surfaces get smooth edges in a multisampled scene without moving the edge or changing clear and solid texels.
void MaskedCoverageOf(bool lightmap) {
    constexpr int kSide = 128;
    constexpr int kTexels = 4;
    constexpr int kRow = kSide / 2;
    constexpr int kFull = 255;
    constexpr float kSceneReference = 0.25f;
    constexpr float kModelReference = 0.5f;
    GpuSession session;
    Open(session, kSide);
    const auto intermediate = [](const Pixels& image) {
        int count = 0;
        for (std::size_t index = 0; index < image.bytes.size(); index += kChannels) {
            count += image.bytes[index] != 0 && image.bytes[index] != kFull ? 1 : 0;
        }
        return count;
    };
    // Columns of alpha 0, 0, 1, 1: magnified, alpha rises across one texel between the centers of columns 1 and 2.
    std::vector<unsigned char> step;
    for (int texel = 0; texel < kTexels * kTexels; ++texel) {
        step.push_back(texel % kTexels < kTexels / 2 ? 0 : kFull);
    }
    for (const float reference : {kSceneReference, kModelReference}) {
        const auto surface = Masked(kSide, kTexels, step, 1, reference, lightmap);
        const auto smooth = RenderScene(session, kSide, kSceneSamples, {surface});
        // The first and last texels wrap into each other, so only the middle of the row is measured.
        float solid = 0;
        int edges = 0;
        for (int x = kSide / 4; x < kSide * 3 / 4; ++x) {
            const int value = smooth.At(x, kRow)[0];
            solid += static_cast<float>(value) / kFull;
            edges += value != 0 && value != kFull ? 1 : 0;
        }
        const float edge = kSide * (1.5f + reference) / kTexels;
        const float measured = kSide * 0.75f - solid;
        std::printf("Lightmap %d, reference %.2f: edge at %.2f, expected %.2f, %d mixed columns\n", lightmap, reference,
            measured, edge, edges);
        CHECK(std::fabs(measured - edge) <= 0.5f);
        CHECK(edges <= 2);
        const auto hard = RenderScene(session, kSide, 1, {surface});
        CHECK(intermediate(hard) == 0);
    }
    // A diagonal edge must mix, or coverage is not in use at all.
    std::vector<unsigned char> diagonal;
    for (int texel = 0; texel < kTexels * kTexels; ++texel) {
        diagonal.push_back(texel % kTexels < texel / kTexels ? 0 : kFull);
    }
    const auto fence = Masked(kSide, kTexels, diagonal, 1, kSceneReference, lightmap);
    const int mixed = intermediate(RenderScene(session, kSide, kSceneSamples, {fence}));
    std::printf("Diagonal edge: %d mixed pixels\n", mixed);
    CHECK(mixed > kSide / 4);
    // 2D drawing has no depth test and keeps the exact test, and so do blended surfaces and a reference of zero.
    auto flat = fence;
    flat.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = false;
    CHECK(intermediate(RenderScene(session, kSide, kSceneSamples, {flat})) == 0);
    auto blended = fence;
    blended.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
    CHECK(intermediate(RenderScene(session, kSide, kSceneSamples, {blended})) == 0);
    auto skipsEmpty = fence;
    skipsEmpty.raster.alphaReference = 0;
    CHECK(intermediate(RenderScene(session, kSide, kSceneSamples, {skipsEmpty})) == 0);
    // Uncovered samples keep their depth: a red wall drawn later behind the fence fills exactly the rest.
    auto front = fence;
    auto wall = Solid(1, 0, 0);
    wall.raster.viewport = {{0, 0, kSide, kSide}};
    wall.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    for (auto& vertex : wall.vertices) {
        vertex.position[2] = 0.5f;
    }
    const auto alone = RenderScene(session, kSide, kSceneSamples, {front});
    const auto filled = RenderScene(session, kSide, kSceneSamples, {front, wall});
    for (std::size_t index = 0; index < filled.bytes.size(); index += kChannels) {
        CHECK(filled.bytes[index] >= kFull - 1);
        // Only the white fence has green, so the wall must leave it as it was.
        CHECK(std::abs(filled.bytes[index + 1] - alone.bytes[index + 1]) <= 1);
    }
    // Far away without mipmaps, texels alternate between pixels. Clear ones must not gain coverage, nor solid ones
    // lose any.
    std::vector<unsigned char> checker;
    for (int texel = 0; texel < kTexels * kTexels; ++texel) {
        checker.push_back((texel % kTexels + texel / kTexels) % 2 == 0 ? kFull : 0);
    }
    constexpr float kOneTexelPerPixel = static_cast<float>(kSide) / kTexels;
    for (const float reference : {kSceneReference, kModelReference}) {
        const auto distant = Masked(kSide, kTexels, checker, kOneTexelPerPixel, reference, lightmap);
        CHECK(RenderScene(session, kSide, kSceneSamples, {distant}).bytes ==
            RenderScene(session, kSide, 1, {distant}).bytes);
    }
    session.Shutdown();
}

void MaskedCoverage() {
    MaskedCoverageOf(false);
    MaskedCoverageOf(true);
}

// Water moves each pixel's coordinate by the software renderer's wave, whatever the polygon's size.
void WaterRipple() {
    constexpr int kSide = 256;
    constexpr int kTexels = 64;
    constexpr float kTiles = 3;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kAmplitudeTexels = 8;
    constexpr double kWaveTexels = 128;
    // Pixels this close to a texel's edge may take either texel.
    constexpr double kEdgeTexels = 0.02;
    auto image = std::make_shared<TextureImage>();
    image->width = kTexels;
    image->height = kTexels;
    image->defined = true;
    image->pixels = TexelBytes(kTexels, kTexels, 0);
    const auto texture = NearestTexture(image);
    GpuSession session;
    Open(session, kSide);
    const auto surface = [&](bool ripple, float phase) {
        auto draw = Textured(texture, 0, 0, kSide, kSide);
        for (auto& vertex : draw.vertices) {
            vertex.texcoords[0][0] *= kTiles;
            vertex.texcoords[0][1] *= kTiles;
        }
        draw.raster.waterWarp = ripple;
        draw.raster.waterPhase = phase;
        return draw;
    };
    for (const std::uint32_t samples : {1u, kSceneSamples}) {
        for (const float phase : {0.0f, 1.25f, 6.0f}) {
            const auto water = RenderScene(session, kSide, samples, {surface(true, phase)});
            int compared = 0;
            for (int y = 0; y < kSide; ++y) {
                for (int x = 0; x < kSide; ++x) {
                    const double s = (x + 0.5) * kTiles * kTexels / kSide;
                    const double t = (y + 0.5) * kTiles * kTexels / kSide;
                    const double warpedS = s + kAmplitudeTexels * std::sin(t * 2 * kPi / kWaveTexels + phase);
                    const double warpedT = t + kAmplitudeTexels * std::sin(s * 2 * kPi / kWaveTexels + phase);
                    if (std::fabs(warpedS - std::round(warpedS)) < kEdgeTexels ||
                        std::fabs(warpedT - std::round(warpedT)) < kEdgeTexels) {
                        continue;
                    }
                    const int texelS = (static_cast<int>(std::floor(warpedS)) + kTexels) % kTexels;
                    const int texelT = (static_cast<int>(std::floor(warpedT)) + kTexels) % kTexels;
                    CheckPixel("Water phase " + std::to_string(phase), water, x, y, TexelColor(texelS, texelT, 0));
                    ++compared;
                }
            }
            CHECK(compared > kSide * kSide * 9 / 10);
        }
    }
    // The next surface is still again, and translucent water still blends.
    const auto still = RenderScene(session, kSide, 1, {surface(false, 0)});
    CHECK(RenderScene(session, kSide, 1, {surface(true, 1), surface(false, 0)}).bytes == still.bytes);
    auto translucent = surface(true, 0);
    translucent.textures[0].environment = EnvironmentMode::Modulate;
    translucent.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
    translucent.raster.blendSource = BlendFactor::SourceAlpha;
    translucent.raster.blendDestination = BlendFactor::InverseSourceAlpha;
    for (auto& vertex : translucent.vertices) {
        vertex.color[3] = 0.5f;
    }
    const auto opaque = RenderScene(session, kSide, 1, {surface(true, 0)});
    const auto half = RenderScene(session, kSide, 1, {translucent});
    for (std::size_t index = 0; index < half.bytes.size(); index += kChannels) {
        CHECK(std::abs(half.bytes[index] * 2 - opaque.bytes[index]) <= 2);
    }
    session.Shutdown();
}

// Batches without a clip shape use an enormous radius whose inner and outer edges are the same float.
void UnclippedRadar() {
    constexpr int kSide = 64;
    constexpr std::uint64_t kEpoch = 3;
    GpuSession session;
    Open(session, kSide);
    auto& effects = session.RadarEffects(kEpoch);
    RasterState raster;
    raster.viewport = {{0, 0, kSide, kSide}};
    const auto draw = [&](unsigned shape, const CseRadarClip& clip) {
        CHECK(session.Render(BlackFrame(kSide), error));
        std::array<CseRadarPrimitiveVertex, 4> vertices{};
        constexpr float kEnd = static_cast<float>(kSide);
        constexpr std::array<std::array<float, 2>, 4> kCorners{{{{0, 0}}, {{kEnd, 0}}, {{kEnd, kEnd}}, {{0, kEnd}}}};
        for (std::size_t corner = 0; corner < vertices.size(); ++corner) {
            auto& vertex = vertices[corner];
            std::copy(kCorners[corner].begin(), kCorners[corner].end(), vertex.position);
            vertex.shape[0] = static_cast<float>(shape);
            vertex.shape[1] = 1;
            vertex.shape[2] = kEnd / 4;
            vertex.center[0] = kEnd / 2;
            vertex.center[1] = kEnd / 2;
            vertex.color[0] = 1;
            vertex.color[1] = 0.2f;
            vertex.color[2] = 0.6f;
            vertex.color[3] = 1;
        }
        CseRadarPrimitiveBatch batch{};
        batch.size = sizeof(batch);
        batch.rendererEpoch = kEpoch;
        batch.hud = {kSide, kSide};
        batch.clip = clip;
        batch.quadCount = 1;
        batch.vertices = vertices.data();
        CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_OK);
        return ReadScene(session, kSide, kSide);
    };
    constexpr float kRemoteRadius = 4096;
    for (const unsigned shape : {CSE_RADAR_PRIMITIVE_SOLID, CSE_RADAR_PRIMITIVE_DISC}) {
        const auto unclipped = draw(shape, {});
        for (const unsigned clipShape : {CSE_RADAR_SHAPE_CIRCLE, CSE_RADAR_SHAPE_SQUARE}) {
            CseRadarClip remote{};
            remote.radius = kRemoteRadius;
            remote.shape = clipShape;
            CHECK(draw(shape, remote).bytes == unclipped.bytes);
        }
        const auto center = unclipped.At(kSide / 2, kSide / 2);
        const Pixel expected{{255, 51, 153, 255}};
        CHECK(center == expected);
        const Pixel corner = shape == CSE_RADAR_PRIMITIVE_SOLID ? expected : Pixel{{0, 0, 0, 255}};
        CheckPixel("Unclipped radar corner", unclipped, 0, 0, corner);
        CheckPixel("Unclipped radar corner", unclipped, kSide - 1, kSide - 1, corner);
        // A clip that ends inside the quad must still cut it.
        CseRadarClip inner{};
        inner.center[0] = kSide / 2;
        inner.center[1] = kSide / 2;
        inner.radius = kSide / 8;
        inner.shape = CSE_RADAR_SHAPE_CIRCLE;
        const auto clipped = draw(shape, inner);
        CheckPixel("Clipped radar center", clipped, kSide / 2, kSide / 2, expected);
        CheckPixel("Clipped radar edge", clipped, kSide / 2 + kSide / 5, kSide / 2, {{0, 0, 0, 255}});
    }
    session.Shutdown();
}

// Draws one pixel per three-sampler bind, with textures that decide its color, across several sampler heaps.
void SceneDescriptorHeaps() {
    constexpr int kSide = 64;
    constexpr std::size_t kDraws = static_cast<std::size_t>(kSide) * kSide * 3 / 4;
    static_assert(kDraws * kSamplersPerScenePass > 4 * kSamplerHeapDescriptors, "Cross several heap boundaries");
    constexpr std::size_t kShades = 16;
    constexpr std::size_t kShadeStep = 17;
    GpuSession session;
    Open(session, kSide);
    std::array<std::shared_ptr<const TextureObject>, kShades> reds;
    std::array<std::shared_ptr<const TextureObject>, kShades> greens;
    for (std::size_t shade = 0; shade < kShades; ++shade) {
        const auto value = static_cast<unsigned char>(shade * kShadeStep);
        reds[shade] = NearestTexture(ColorImage(1, {{value, 255, 0, 255}}));
        greens[shade] = NearestTexture(ColorImage(1, {{255, value, 0, 255}}));
    }
    auto frame = BlackFrame(kSide);
    for (std::size_t index = 0; index < kDraws; ++index) {
        auto draw = Textured(reds[index % kShades], static_cast<int>(index % kSide), static_cast<int>(index / kSide),
            1, 1);
        draw.textures[1].enabled2D = true;
        draw.textures[1].environment = EnvironmentMode::Modulate;
        draw.resources[1].texture2D = greens[index / kShades % kShades];
        AddDraw(frame, std::move(draw));
    }
    for (unsigned round = 0; round < 2; ++round) {
        sceneBindings = {};
        presentationProbe = {};
        presentationProbe.active = true;
        CHECK(session.Render(frame, error));
        CHECK(presentationProbe.submissions == 0);
        presentationProbe.active = false;
        CHECK(sceneBindings.samplers == kDraws && sceneBindings.singleSamplerBinds == 0);
        const auto image = ReadScene(session, kSide, kSide);
        for (std::size_t index = 0; index < kDraws; ++index) {
            CheckPixel("Draw " + std::to_string(index) + " of one command buffer", image,
                static_cast<int>(index % kSide), static_cast<int>(index / kSide),
                {{static_cast<unsigned char>(index % kShades * kShadeStep),
                    static_cast<unsigned char>(index / kShades % kShades * kShadeStep), 0, 255}});
        }
    }
    session.Shutdown();
}

// The glass composite also samples in its vertex shader, so a heap can fill between a draw's two tables.
void GlassDescriptorHeaps() {
    constexpr int kSide = 256;
    constexpr int kPanelSide = 8;
    constexpr int kPanelsPerRow = kSide / kPanelSide;
    constexpr int kPanels = kPanelsPerRow * kPanelsPerRow;
    static_assert(static_cast<std::size_t>(kPanels) * kSamplersPerScenePass > kSamplerHeapDescriptors,
        "Cross a heap boundary");
    constexpr int kStripes = 16;
    constexpr int kReferencePanelsPerSubmission = 64;
    constexpr std::uint64_t kEpoch = 5;
    GpuSession session;
    Open(session, kSide);
    auto& effects = session.RadarEffects(kEpoch);
    RasterState raster;
    raster.viewport = {{0, 0, kSide, kSide}};
    auto scene = BlackFrame(kSide);
    for (int stripe = 0; stripe < kStripes; ++stripe) {
        const float shade = static_cast<float>(stripe) / kStripes;
        auto clear = MakeClear(kClearColor, {{shade, 1 - shade, 0.5f, 1}});
        clear.clear.scissorEnabled = true;
        clear.clear.scissor = {{stripe * kSide / kStripes, 0, kSide / kStripes, kSide}};
        scene.events.push_back(clear);
    }
    const cse::ui::BackdropStyle style{1, 1, 0};
    constexpr float kRadius = 2;
    constexpr float kCeiling = 0.5f;
    const auto material = cse::ui::GlassMaterialFor(true, kPanelSide, kPanelSide, kSide);
    const auto composite = [&](int panelsPerSubmission) {
        CHECK(session.Render(scene, error));
        effects.BeginSmokedFrame();
        const cse::ui::BackdropRect whole{0, 0, kSide, kSide};
        effects.DrawSmoked(whole, whole, kSide, kSide, style, 0, raster, kCeiling, &material);
        CHECK(effects.CaptureSmoked(0, 0, kSide, kSide));
        CHECK(session.Finish(error));
        presentationProbe = {};
        presentationProbe.active = true;
        for (int index = 0; index < kPanels; ++index) {
            const cse::ui::BackdropRect panel{index % kPanelsPerRow * kPanelSide, index / kPanelsPerRow * kPanelSide,
                kPanelSide, kPanelSide};
            CHECK(effects.DrawSmoked(panel, panel, kSide, kSide, style, kRadius, raster, kCeiling, &material));
            if (panelsPerSubmission && (index + 1) % panelsPerSubmission == 0) {
                CHECK(session.Finish(error));
            }
        }
        presentationProbe.active = false;
        return ReadScene(session, kSide, kSide);
    };
    vertexSamplerBinds = 0;
    const auto together = composite(0);
    CHECK(presentationProbe.submissions == 0);
    CHECK(vertexSamplerBinds >= static_cast<unsigned>(kPanels));
    const auto separate = composite(kReferencePanelsPerSubmission);
    CHECK(presentationProbe.submissions == static_cast<unsigned>(kPanels / kReferencePanelsPerSubmission));
    std::size_t different = 0;
    for (std::size_t offset = 0; offset < together.bytes.size(); ++offset) {
        different += together.bytes[offset] != separate.bytes[offset] ? 1 : 0;
    }
    if (different) {
        Fail("Glass across a descriptor heap: " + std::to_string(different) + " of " +
            std::to_string(together.bytes.size()) + " bytes differ from separate submissions");
    }
    // The panels must have drawn something other than the plain scene.
    CHECK(session.Render(scene, error));
    CHECK(ReadScene(session, kSide, kSide).bytes != together.bytes);
    session.Shutdown();
}

struct BlitCase {
    SDL_Rect source;
    SDL_Rect destination;
    SDL_GPUFilter filter;
};

// Compares scaled copies with the sampling rules computed here. Where the renderer's own pipeline is optional, both
// it and SDL's blit must follow them.
void ScaledBlit() {
    constexpr int kSourceWidth = 40;
    constexpr int kSourceHeight = 24;
    constexpr int kTargetWidth = 96;
    constexpr int kTargetHeight = 64;
    // Neighboring texels differ by at most eleven levels, so eight-bit filter weights stay within one level.
    constexpr int kLinearTolerance = 1;
    constexpr std::array<unsigned char, 4> kBars{{255, 0, 255, 255}};
    GpuSession session;
    Open(session, kTargetSize);
    auto* device = session.EffectAccess().device;
    const auto color = [](int x, int y) {
        return Pixel{{static_cast<unsigned char>(x * 5), static_cast<unsigned char>(y * 9),
            static_cast<unsigned char>(x * 3 + y * 2), 255}};
    };
    const auto createTexture = [&](int width, int height, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = format;
        info.usage = usage;
        info.width = static_cast<Uint32>(width);
        info.height = static_cast<Uint32>(height);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        auto* texture = SDL_CreateGPUTexture(device, &info);
        CHECK(texture);
        return texture;
    };
    constexpr auto kSourceFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    auto* source = createTexture(kSourceWidth, kSourceHeight, kSourceFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    {
        const auto layout = PlanUpload(session.Traits(), kSourceWidth, kSourceHeight);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = static_cast<Uint32>(layout.bytes);
        auto* transfer = SDL_CreateGPUTransferBuffer(device, &info);
        CHECK(transfer);
        std::vector<std::uint8_t> texels;
        for (int y = 0; y < kSourceHeight; ++y) {
            for (int x = 0; x < kSourceWidth; ++x) {
                const auto texel = color(x, y);
                texels.insert(texels.end(), texel.begin(), texel.end());
            }
        }
        auto* mapped = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device, transfer, false));
        CHECK(mapped);
        CopyUploadRows(layout, texels.data(), kSourceWidth * kChannels, kSourceWidth, kSourceHeight, mapped);
        SDL_UnmapGPUTransferBuffer(device, transfer);
        auto* command = SDL_AcquireGPUCommandBuffer(device);
        CHECK(command);
        auto* pass = SDL_BeginGPUCopyPass(command);
        SDL_GPUTextureTransferInfo from{};
        from.transfer_buffer = transfer;
        from.pixels_per_row = layout.pixelsPerRow;
        from.rows_per_layer = kSourceHeight;
        SDL_GPUTextureRegion to{};
        to.texture = source;
        to.w = kSourceWidth;
        to.h = kSourceHeight;
        to.d = 1;
        SDL_UploadToGPUTexture(pass, &from, &to, false);
        SDL_EndGPUCopyPass(pass);
        CHECK(SDL_SubmitGPUCommandBuffer(command));
        SDL_ReleaseGPUTransferBuffer(device, transfer);
    }
    const auto readTarget = [&](SDL_GPUTexture* target) {
        // A width of 96 texels is not a whole number of 256-byte rows, which SDL's download handles.
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = kTargetWidth * kTargetHeight * kChannels;
        auto* transfer = SDL_CreateGPUTransferBuffer(device, &info);
        CHECK(transfer);
        auto* command = SDL_AcquireGPUCommandBuffer(device);
        CHECK(command);
        auto* pass = SDL_BeginGPUCopyPass(command);
        SDL_GPUTextureRegion from{};
        from.texture = target;
        from.w = kTargetWidth;
        from.h = kTargetHeight;
        from.d = 1;
        SDL_GPUTextureTransferInfo to{};
        to.transfer_buffer = transfer;
        SDL_DownloadFromGPUTexture(pass, &from, &to);
        SDL_EndGPUCopyPass(pass);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        CHECK(fence);
        CHECK(SDL_WaitForGPUFences(device, true, &fence, 1));
        SDL_ReleaseGPUFence(device, fence);
        Pixels image;
        image.width = kTargetWidth;
        image.bytes.resize(info.size);
        const void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
        CHECK(mapped);
        SDL_memcpy(image.bytes.data(), mapped, image.bytes.size());
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return image;
    };
    const SDL_Rect all{0, 0, kSourceWidth, kSourceHeight};
    const SDL_Rect target{0, 0, kTargetWidth, kTargetHeight};
    const std::array<BlitCase, 8> cases{{
        {all, {0, 0, kSourceWidth, kSourceHeight}, SDL_GPU_FILTER_NEAREST},
        {all, {0, 0, kSourceWidth, kSourceHeight}, SDL_GPU_FILTER_LINEAR},
        {all, target, SDL_GPU_FILTER_LINEAR},
        {all, {8, 4, 80, 48}, SDL_GPU_FILTER_NEAREST},
        {all, {8, 4, 80, 48}, SDL_GPU_FILTER_LINEAR},
        {all, {13, 7, 61, 37}, SDL_GPU_FILTER_LINEAR},
        {all, {30, 20, 20, 12}, SDL_GPU_FILTER_LINEAR},
        {{8, 6, 20, 12}, {16, 0, 60, 36}, SDL_GPU_FILTER_NEAREST},
    }};
    const auto compare = [&](bool owned, SDL_GPUTextureFormat format) {
        const std::string name = std::string(owned ? "Owned" : "Default") + " blit ";
        GpuBlit blit;
        CHECK(blit.Initialize(device, session.Traits(), error, owned));
        auto* output = createTexture(kTargetWidth, kTargetHeight, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
        for (std::size_t index = 0; index < cases.size(); ++index) {
            const auto& test = cases[index];
            SDL_GPUBlitInfo info{};
            info.source.texture = source;
            info.source.x = static_cast<Uint32>(test.source.x);
            info.source.y = static_cast<Uint32>(test.source.y);
            info.source.w = static_cast<Uint32>(test.source.w);
            info.source.h = static_cast<Uint32>(test.source.h);
            info.destination.texture = output;
            info.destination.x = static_cast<Uint32>(test.destination.x);
            info.destination.y = static_cast<Uint32>(test.destination.y);
            info.destination.w = static_cast<Uint32>(test.destination.w);
            info.destination.h = static_cast<Uint32>(test.destination.h);
            info.load_op = SDL_GPU_LOADOP_CLEAR;
            info.clear_color = {1, 0, 1, 1};
            info.filter = test.filter;
            auto* command = SDL_AcquireGPUCommandBuffer(device);
            CHECK(command);
            CHECK(blit.Blit(command, info, kSourceWidth, kSourceHeight, format, error));
            CHECK(SDL_SubmitGPUCommandBuffer(command));
            const auto image = readTarget(output);
            const bool linear = test.filter == SDL_GPU_FILTER_LINEAR;
            for (int y = 0; y < kTargetHeight; ++y) {
                for (int x = 0; x < kTargetWidth; ++x) {
                    const auto& destination = test.destination;
                    Pixel expected = kBars;
                    if (x >= destination.x && x < destination.x + destination.w && y >= destination.y &&
                        y < destination.y + destination.h) {
                        const float u = test.source.x +
                            (x - destination.x + 0.5f) * test.source.w / destination.w;
                        const float v = test.source.y +
                            (y - destination.y + 0.5f) * test.source.h / destination.h;
                        if (linear) {
                            const float left = std::clamp(u - 0.5f, 0.0f, kSourceWidth - 1.0f);
                            const float top = std::clamp(v - 0.5f, 0.0f, kSourceHeight - 1.0f);
                            // The colors are linear in both coordinates, so bilinear filtering reproduces them.
                            expected = {{static_cast<unsigned char>(std::lround(left * 5)),
                                static_cast<unsigned char>(std::lround(top * 9)),
                                static_cast<unsigned char>(std::lround(left * 3 + top * 2)), 255}};
                        } else {
                            expected = color(static_cast<int>(u), static_cast<int>(v));
                        }
                    }
                    if (format != kSourceFormat) {
                        std::swap(expected[0], expected[2]);
                    }
                    CheckPixel(name + std::to_string(index), image, x, y, expected,
                        linear ? kLinearTolerance : 0);
                }
            }
        }
        SDL_ReleaseGPUTexture(device, output);
    };
    for (const auto format : {kSourceFormat, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM}) {
        compare(false, format);
        // Metal always uses SDL's blit, so it has no shaders for another one.
        if (ShaderCode(session.Traits().shaderFormat, GpuShaderId::BlitVertex).data) {
            compare(true, format);
        }
    }
    SDL_ReleaseGPUTexture(device, source);
    session.Shutdown();
}

std::size_t ResidentBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    CHECK(K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)));
    return counters.PagefileUsage;
#elif defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    CHECK(task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS);
    return static_cast<std::size_t>(info.phys_footprint);
#else
    return 0;
#endif
}

// A minimized window renders without presenting. Drivers that recycle resources only at a presentation would grow
// without bound, and SDL's Vulkan driver must reclaim command buffers, uploads and descriptor pools as it goes.
void UnpresentedSubmissions() {
    constexpr int kWarmupFrames = 500;
    constexpr int kFrames = 4000;
    constexpr int kTexels = 64;
    constexpr int kFramesPerCheck = 97;
    constexpr std::size_t kMebibyte = 1024 * 1024;
    // The frames upload sixty times this much in total.
    constexpr std::size_t kAllowedGrowth = 16 * kMebibyte;
    auto* window = SDL_CreateWindow("GPU hidden fixture", kTargetSize, kTargetSize,
        SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS);
    CHECK(window);
    GpuSession session;
    Open(session, kTargetSize, window);
    LegacyState state;
    TextureStore store;
    CHECK(store.Bind(state, TextureTarget::Texture2D, 1) == Status::Ok);
    for (const auto parameter : {TextureParameter::MinFilter, TextureParameter::MagFilter}) {
        CHECK(store.Parameter(state, TextureTarget::Texture2D, parameter, static_cast<double>(Filter::Nearest)) ==
            Status::Ok);
    }
    std::size_t warm = 0;
    presentationProbe = {};
    presentationProbe.active = true;
    for (int index = 0; index < kFrames; ++index) {
        const auto shade = static_cast<unsigned char>(index);
        const Pixel color{{shade, static_cast<unsigned char>(255 - shade), 0, 255}};
        TextureUpload upload;
        upload.width = kTexels;
        upload.height = kTexels;
        upload.bytes = ColorImage(kTexels, color)->pixels;
        CHECK(store.Upload(state, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
        auto frame = BlackFrame(kTargetSize);
        AddDraw(frame, Textured(store.Bound(state, TextureTarget::Texture2D), 0, 0, kTargetSize, kTargetSize));
        CHECK(session.Render(frame, error));
        CHECK(session.Present(false, true, error));
        CHECK(!session.LastPresentation().attempted);
        if (index % kFramesPerCheck == 0) {
            CHECK(ReadScenePixel(session, kTargetSize / 2, kTargetSize / 2, error) == color);
            CHECK(ReadPresentedPixel(session, kTargetSize / 2, kTargetSize / 2, error) == color);
        }
        if (index == kWarmupFrames) {
            warm = ResidentBytes();
        }
    }
    CHECK(presentationProbe.swapchainCalls == 0 && presentationProbe.nonblockingCalls == 0);
    CHECK(presentationProbe.submissions >= static_cast<unsigned>(kFrames));
    // The frames ask for no VSync, but the present mode must wait for a window that can show it: a swapchain that
    // Direct3D 12 creates for a minimized window has the size of its empty client area, and nothing resizes it later.
    CHECK(swapchainParameterChanges == 0);
    presentationProbe.active = false;
    const auto end = ResidentBytes();
    const auto growth = end > warm ? end - warm : 0;
    std::printf("%d submissions without presenting: memory %.1f MiB, then %.1f MiB\n", kFrames,
        static_cast<double>(warm) / kMebibyte, static_cast<double>(end) / kMebibyte);
    CHECK(growth <= kAllowedGrowth);
    CHECK(session.Finish(error));
    session.Shutdown();
    SDL_DestroyWindow(window);
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 10> kModes{{
    {"nearest-anisotropy", Anisotropy},
    {"narrow-uploads", NarrowUploads},
    {"polygon-offset", PolygonOffset},
    {"masked-coverage", MaskedCoverage},
    {"water-ripple", WaterRipple},
    {"radar-unclipped", UnclippedRadar},
    {"scene-descriptor-heaps", SceneDescriptorHeaps},
    {"glass-descriptor-heaps", GlassDescriptorHeaps},
    {"scaled-blit", ScaledBlit},
    {"unpresented-submissions", UnpresentedSubmissions},
}};

}

extern "C" bool SDL_SetGPUSwapchainParameters(SDL_GPUDevice* device, SDL_Window* window,
    SDL_GPUSwapchainComposition composition, SDL_GPUPresentMode mode) {
    ++swapchainParameterChanges;
    return Original<decltype(&SDL_SetGPUSwapchainParameters)>("SDL_SetGPUSwapchainParameters")(
        device, window, composition, mode);
}

int main(int argc, char** argv) {
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    const std::string requested = argc == 2 ? argv[1] : "";
    for (const auto& mode : kModes) {
        if (requested == mode.name) {
            mode.run();
            SDL_Quit();
            std::printf("%s passed\n", mode.name);
            return EXIT_SUCCESS;
        }
    }
    Fail("Unknown driver case: " + requested);
}
