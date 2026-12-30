#pragma once

// Surfaces for each fragment shader of the scene, their pictures and what a frame of them costs.

#include "session_fixture.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cse {
namespace render {
namespace fixture {

constexpr int kSide = 64;
constexpr std::size_t kChannels = 4;
constexpr float kFarthest = 8192.0f;
constexpr int kTextureTexels = 8;
constexpr std::array<std::uint32_t, 4> kSampleCounts{{1, 2, 4, 8}};
constexpr std::array<int, 3> kFogColor{{200, 190, 170}};
constexpr float kDensity = 0.0005f;

using Picture = std::vector<unsigned char>;

inline std::string error;

inline void Enable(DrawPacket& draw, Capability capability) {
    draw.raster.enabled[static_cast<std::size_t>(capability)] = true;
}

inline std::shared_ptr<const TextureObject> Checkered(Wrap wrap, Filter filter = Filter::Nearest) {
    auto image = std::make_shared<TextureImage>();
    image->width = kTextureTexels;
    image->height = kTextureTexels;
    image->defined = true;
    for (int y = 0; y < kTextureTexels; ++y) {
        for (int x = 0; x < kTextureTexels; ++x) {
            constexpr int kStep = 28;
            const auto alpha = static_cast<unsigned char>((x + y) % 3 == 0 ? 0 : 255);
            image->pixels.insert(image->pixels.end(), {static_cast<unsigned char>(40 + x * kStep / 2),
                static_cast<unsigned char>(20 + y * kStep), static_cast<unsigned char>(250 - x * kStep), alpha});
        }
    }
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = std::move(image);
    texture->sampler.minification = filter;
    texture->sampler.magnification = filter;
    texture->sampler.wrapS = wrap;
    texture->sampler.wrapT = wrap;
    return texture;
}

inline void Texture(DrawPacket& draw, std::size_t unit, const std::shared_ptr<const TextureObject>& texture) {
    constexpr std::array<std::array<float, 4>, 4> kCorners{{{{0, 0, 0, 1}}, {{1, 0, 0, 1}}, {{1, 1, 0, 1}},
        {{0, 1, 0, 1}}}};
    draw.textures[unit].enabled2D = true;
    draw.textures[unit].environment = EnvironmentMode::Modulate;
    draw.resources[unit].texture2D = texture;
    for (std::size_t corner = 0; corner < kCorners.size(); ++corner) {
        draw.vertices[corner].texcoords[unit] = kCorners[corner];
    }
}

// Fills the view. Its depth changes evenly from the left to the right edge.
inline DrawPacket Surface(float left, float right, FogGrid mode) {
    auto draw = Solid(1, 1, 1);
    draw.raster.viewport = {{0, 0, kSide, kSide}};
    draw.projection.values[10] = -1.0f / kFarthest;
    const std::array<float, 4> depths{{left, right, right, left}};
    for (std::size_t corner = 0; corner < depths.size(); ++corner) {
        draw.vertices[corner].position[2] = -depths[corner];
    }
    Enable(draw, Capability::Fog);
    draw.raster.fogMode = FogMode::ExponentialSquared;
    draw.raster.fogDensity = kDensity;
    draw.raster.fogColor = {{kFogColor[0] / 255.0f, kFogColor[1] / 255.0f, kFogColor[2] / 255.0f, 1.0f}};
    draw.raster.fogGrid = mode;
    return draw;
}

struct Variant {
    std::string name;
    DrawPacket draw;
    bool coverage = false;
};

// One draw for each of the nine fragment shaders of the scene. Those with coverage need several samples; at one sample
// they use the alpha test.
inline std::vector<Variant> Variants() {
    constexpr float kNear = 100.0f;
    constexpr float kFar = 5000.0f;
    std::vector<Variant> variants;
    for (const int textures : {1, 2}) {
        for (const bool border : {false, true}) {
            for (const bool alphaTest : {false, true}) {
                auto draw = Surface(kNear, kFar, FogGrid::Surface);
                for (int unit = 0; unit < textures; ++unit) {
                    Texture(draw, static_cast<std::size_t>(unit), Checkered(border ? Wrap::Clamp : Wrap::Repeat));
                }
                if (alphaTest) {
                    Enable(draw, Capability::AlphaTest);
                    draw.raster.alphaFunction = Compare::Greater;
                    draw.raster.alphaReference = 0.5f;
                }
                std::string name = std::to_string(textures) + (textures == 1 ? " texture" : " textures");
                name += border ? ", border" : "";
                name += alphaTest ? ", alpha test" : "";
                variants.push_back({name, draw, false});
                if (alphaTest && !border) {
                    // Coverage only shows where the alpha changes smoothly.
                    for (int unit = 0; unit < textures; ++unit) {
                        Texture(draw, static_cast<std::size_t>(unit), Checkered(Wrap::Repeat, Filter::Linear));
                    }
                    Enable(draw, Capability::DepthTest);
                    draw.raster.depthWrite = true;
                    variants.push_back({name + ", coverage", draw, true});
                }
            }
        }
    }
    auto water = Surface(kNear, kFar, FogGrid::Surface);
    Texture(water, 0, Checkered(Wrap::Repeat));
    water.raster.waterWarp = true;
    water.raster.waterPhase = 1.25f;
    variants.push_back({"water", water, false});
    return variants;
}

// With a depth test, every alpha test turns into coverage at several samples.
inline Variant DepthTested(Variant variant) {
    Enable(variant.draw, Capability::DepthTest);
    variant.draw.raster.depthFunction = Compare::LessEqual;
    variant.coverage = variant.draw.raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)];
    return variant;
}

inline Picture Render(GpuSession& session, const std::vector<DrawPacket>& draws) {
    FrameSnapshot frame;
    frame.info.width = kSide;
    frame.info.height = kSide;
    frame.events = {MakeClear(kClearColor | kClearDepth, {{0, 0, 0, 1}})};
    for (const auto& draw : draws) {
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(draw);
    }
    CHECK(session.Render(frame, error));
    Picture picture(static_cast<std::size_t>(kSide) * kSide * kChannels);
    CHECK(session.ReadPixels(0, 0, kSide, kSide, static_cast<unsigned>(kChannels), 1, picture.data(), error));
    return picture;
}

inline void Open(GpuSession& session, std::uint32_t samples = 1) {
    if (!session.EffectAccess().device) {
        CHECK(OpenSession(session, nullptr, error));
    }
    CHECK(session.Resize(kSide, kSide, samples, error));
}

inline void CheckSame(const std::string& name, const Picture& left, const Picture& right) {
    if (left != right) {
        Fail(name + ": the pictures differ");
    }
}

inline void CheckDifferent(const std::string& name, const Picture& left, const Picture& right) {
    if (left == right) {
        Fail(name + ": the pictures are the same");
    }
}

#ifdef CSE_DEBUG_SHADERS
constexpr int kSeamRows = kSide;
#else
constexpr int kSeamRows = 0;
#endif

// Coverage depends on the change of alpha between neighbouring pixels. Where the two triangles of a surface meet, the
// Metal driver takes it differently once a shader that was not optimized reads one more texture. Those pixels do not
// count then: this takes them from the other picture. Optimized shaders, which the game has, have to agree everywhere.
inline Picture WithoutSeam(const Variant& variant, Picture picture, const Picture& today) {
    // Within one pixel of the diagonal, on which the triangles meet.
    const int rows = variant.coverage ? kSeamRows : 0;
    for (int y = 0; y < rows; ++y) {
        for (int x = std::max(y - 1, 0); x <= std::min(y + 1, kSide - 1); ++x) {
            const auto offset = static_cast<std::ptrdiff_t>((y * kSide + x) * static_cast<int>(kChannels));
            std::copy_n(today.begin() + offset, kChannels, picture.begin() + offset);
        }
    }
    return picture;
}

inline void CheckSameSurface(const Variant& variant, const std::string& name, const Picture& picture,
    const Picture& today) {
    CheckSame(name, WithoutSeam(variant, picture, today), today);
}

// What a frame costs.
struct Cost {
    std::uint64_t packets = 0;
    std::uint64_t draws = 0;
    std::uint64_t passes = 0;
    std::uint64_t copies = 0;
    std::uint64_t pipelineLookups = 0;
    std::uint64_t samplerLookups = 0;
    SceneBindings bindings;

    bool operator==(const Cost& other) const {
        return packets == other.packets && draws == other.draws && passes == other.passes &&
            copies == other.copies && pipelineLookups == other.pipelineLookups &&
            samplerLookups == other.samplerLookups && bindings.pipelines == other.bindings.pipelines &&
            bindings.samplers == other.bindings.samplers &&
            bindings.singleSamplerBinds == other.bindings.singleSamplerBinds &&
            bindings.vertexUniforms == other.bindings.vertexUniforms &&
            bindings.fragmentUniforms == other.bindings.fragmentUniforms;
    }
};

inline Cost Measure(GpuSession& session, const std::vector<DrawPacket>& draws) {
    // Uploads belong to the first time that a texture is seen.
    Render(session, draws);
    const auto before = session.Diagnostics();
    sceneBindings = {};
    Render(session, draws);
    const auto& after = session.Diagnostics();
    Cost cost;
    cost.packets = after.drawPackets - before.drawPackets;
    cost.draws = after.gpuDraws - before.gpuDraws;
    cost.passes = after.renderPasses - before.renderPasses;
    cost.copies = after.copyPasses - before.copyPasses;
    cost.pipelineLookups = after.pipelineLookups - before.pipelineLookups;
    cost.samplerLookups = after.samplerLookups - before.samplerLookups;
    cost.bindings = sceneBindings;
    return cost;
}

inline std::vector<DrawPacket> Draws(const std::vector<Variant>& variants,
    const std::function<DrawPacket(DrawPacket)>& change) {
    std::vector<DrawPacket> draws;
    for (const auto& variant : variants) {
        draws.push_back(change(variant.draw));
    }
    return draws;
}

}
}
}
