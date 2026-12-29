// The scene's depth as a texture: every sample a shader reads must be the depth the scene wrote, the scene must go on
// with the same depth afterwards, and a pass that attaches the depth must not read it.
#include "depth_read.h"
#include "session_fixture.h"
#include <algorithm>
#include <cmath>
#include <vector>

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr int kWidth = 64;
constexpr int kHeight = 48;
constexpr std::size_t kChannels = 4;
constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

std::string error;

struct SamplePosition {
    double x;
    double y;
};

// The standard pattern that Direct3D 12 and Vulkan require and Metal uses by default, from the pixel's upper left.
std::vector<SamplePosition> SamplePositions(std::uint32_t samples) {
    if (samples == 1) {
        return {{0.5, 0.5}};
    }
    CHECK(samples == kSamplesPerTexel);
    return {{0.375, 0.125}, {0.875, 0.375}, {0.125, 0.625}, {0.625, 0.875}};
}

// A surface between two slanted or straight edges. Its depth changes only with the height on the screen: the depth
// that SwiftShader interpolates for a sample belongs to the mirrored x position, but its y position is right.
struct Surface {
    std::array<float, 3> color;
    // Pixels, with y upward. Corners at whole pixels do not move when a driver snaps them to its grid, which is as
    // coarse as a sixteenth of a pixel.
    double left;
    double rightAtBottom;
    double rightAtTop;
    double bottom;
    double top;
    double depthAtBottom;
    double depthAtTop;

    double Along(double y) const {
        return (y - bottom) / (top - bottom);
    }

    double Depth(double y) const {
        return depthAtBottom + (depthAtTop - depthAtBottom) * Along(y);
    }

    // The horizontal or vertical distance from the nearest edge, negative outside.
    double Inside(double x, double y) const {
        const double right = rightAtBottom + (rightAtTop - rightAtBottom) * Along(y);
        return std::min({x - left, right - x, y - bottom, top - y});
    }
};

// The first two are drawn before the first read. The third comes after it: behind the near one, before the far one.
constexpr Surface kFar{{{0, 1, 0}}, 0, kWidth, kWidth, 0, kHeight, 0.9, 0.7};
constexpr Surface kNear{{{1, 0, 0}}, 0, 19, 42, 0, kHeight, 0.2, 0.4};
constexpr Surface kMiddle{{{0, 0, 1}}, 6, 62, 51, 10, 40, 0.55, 0.45};

DrawPacket Draw(const Surface& surface) {
    const auto clip = [](double position, double extent) {
        return static_cast<float>(position / extent * 2 - 1);
    };
    auto draw = Solid(surface.color[0], surface.color[1], surface.color[2]);
    draw.raster.viewport = {{0, 0, kWidth, kHeight}};
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.depthFunction = Compare::LessEqual;
    const float left = clip(surface.left, kWidth);
    const float bottom = clip(surface.bottom, kHeight);
    const float top = clip(surface.top, kHeight);
    const float low = clip(surface.depthAtBottom, 1);
    const float high = clip(surface.depthAtTop, 1);
    draw.vertices[0].position = {{left, bottom, low, 1}};
    draw.vertices[1].position = {{clip(surface.rightAtBottom, kWidth), bottom, low, 1}};
    draw.vertices[2].position = {{clip(surface.rightAtTop, kWidth), top, high, 1}};
    draw.vertices[3].position = {{left, top, high, 1}};
    return draw;
}

FrameSnapshot Segment(const std::vector<Surface>& surfaces, bool clear) {
    FrameSnapshot frame;
    frame.info.width = kWidth;
    frame.info.height = kHeight;
    if (clear) {
        frame.events.push_back(MakeClear(kClearColor | kClearDepth, {{0, 0, 0, 1}}));
    }
    for (const auto& surface : surfaces) {
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(Draw(surface));
    }
    return frame;
}

struct Visible {
    double depth = 1;
    std::array<float, 3> color{};
    // Too close to an edge for the rasterizer's fixed-point positions.
    bool uncertain = false;
};

// What the depth test leaves at a sample. The row counts from the top.
Visible Expect(const std::vector<Surface>& surfaces, int column, int row, const SamplePosition& sample) {
    constexpr double kEdgePixels = 0.02;
    const double x = column + sample.x;
    const double y = kHeight - (row + sample.y);
    Visible visible;
    for (const auto& surface : surfaces) {
        const double inside = surface.Inside(x, y);
        visible.uncertain = visible.uncertain || std::fabs(inside) < kEdgePixels;
        if (inside > 0 && surface.Depth(y) <= visible.depth) {
            visible.depth = surface.Depth(y);
            visible.color = surface.color;
        }
    }
    return visible;
}

// Compares all samples of the scene's depth with the surfaces.
void CheckDepth(GpuSession& session, const std::string& name, const std::vector<Surface>& surfaces) {
    // Neighboring samples differ by at least 0.0008.
    constexpr double kTolerance = 0.00002;
    if (!session.EffectAccess().depth) {
        Fail(name + ": the scene's depth cannot be read");
    }
    const auto positions = SamplePositions(session.SampleCount());
    const std::vector<float> values = ReadDepthSamples(session, error);

    std::size_t compared = 0;
    double largest = 0;
    for (int row = 0; row < kHeight; ++row) {
        for (int column = 0; column < kWidth; ++column) {
            for (std::size_t index = 0; index < positions.size(); ++index) {
                const auto expected = Expect(surfaces, column, row, positions[index]);
                if (expected.uncertain) {
                    continue;
                }
                const auto texel = static_cast<std::size_t>(row * kWidth + column) * kSamplesPerTexel;
                const double actual = values[texel + index];
                // Written this way round, a value that is no number fails too.
                if (!(std::fabs(actual - expected.depth) <= kTolerance)) {
                    Fail(name + ", sample " + std::to_string(index) + " at " + std::to_string(column) + "," +
                        std::to_string(row) + ": read " + std::to_string(actual) + ", expected " +
                        std::to_string(expected.depth));
                }
                largest = std::max(largest, std::fabs(actual - expected.depth));
                ++compared;
            }
        }
    }
    const auto total = static_cast<std::size_t>(kWidth * kHeight) * positions.size();
    std::printf("%s: %zu of %zu samples, largest error %.2e\n", name.c_str(), compared, total, largest);
    CHECK(compared > total * 98 / 100);
}

using Picture = std::vector<unsigned char>;

Picture ReadPicture(GpuSession& session) {
    Picture picture(kWidth * kHeight * kChannels);
    CHECK(session.ReadPixels(0, 0, kWidth, kHeight, static_cast<unsigned>(kChannels), 1, picture.data(), error));
    return picture;
}

// Draws white over the scene, as opaque as the depth of each sample, while the scene's color is attached.
void BlendDepth(GpuSession& session) {
    const auto access = session.EffectAccess();
    auto* device = access.device;
    auto* sampler = CreateNearestSampler(device);
    auto* pipeline = CreateDepthPipeline(device,
        access.multisample ? DepthShader::BlendSamples : DepthShader::BlendSingle, kSceneFormat, access.samples, true);
    auto* command = session.Commands(error);
    CHECK(command);
    SDL_GPUColorTargetInfo color{};
    color.texture = access.multisample ? access.multisample : access.color;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    CHECK(pass.Begin(command, &color, 1, nullptr, error));
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    const SDL_GPUTextureSamplerBinding depth{access.depth, sampler};
    CHECK(pass.BindFragmentTextures(0, &depth, 1, error));
    SDL_DrawGPUPrimitives(pass.Handle(), 3, 1, 0, 0);
    pass.End();
    session.CountEffectDraw(0);
    SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
    SDL_ReleaseGPUSampler(device, sampler);
}

// Compares the resolved picture with the mean of what the samples show, optionally after BlendDepth.
void CheckPicture(const std::string& name, const Picture& picture, std::uint32_t samples,
    const std::vector<Surface>& surfaces, bool blended) {
    // Each sample is rounded to a byte before the resolve rounds again.
    constexpr double kLevels = 255;
    constexpr double kTolerance = 1.5;
    const auto positions = SamplePositions(samples);
    std::size_t compared = 0;
    for (int row = 0; row < kHeight; ++row) {
        for (int column = 0; column < kWidth; ++column) {
            std::array<double, 3> expected{};
            bool uncertain = false;
            for (const auto& position : positions) {
                const auto sample = Expect(surfaces, column, row, position);
                uncertain = uncertain || sample.uncertain;
                const double opacity = blended ? sample.depth : 0;
                for (std::size_t channel = 0; channel < expected.size(); ++channel) {
                    expected[channel] += (sample.color[channel] * (1 - opacity) + opacity) * kLevels /
                        static_cast<double>(positions.size());
                }
            }
            if (uncertain) {
                continue;
            }
            // ReadPixels returns the bottom row first.
            const auto offset = static_cast<std::size_t>((kHeight - 1 - row) * kWidth + column) * kChannels;
            for (std::size_t channel = 0; channel < expected.size(); ++channel) {
                if (std::fabs(picture[offset + channel] - expected[channel]) > kTolerance) {
                    Fail(name + " at " + std::to_string(column) + "," + std::to_string(row) + ", channel " +
                        std::to_string(channel) + ": got " + std::to_string(picture[offset + channel]) +
                        ", expected " + std::to_string(expected[channel]));
                }
            }
            ++compared;
        }
    }
    CHECK(compared > static_cast<std::size_t>(kWidth * kHeight) * 9 / 10);
}

// The scene in two segments, with the depth read after each if asked.
Picture DrawScene(GpuSession& session, const std::string& name, bool readDepth) {
    CHECK(session.Render(Segment({kFar, kNear}, true), error));
    if (readDepth) {
        CheckDepth(session, name + ", first part", {kFar, kNear});
    }
    // The depth of the first part decides where this surface shows, and the surface adds its own.
    CHECK(session.Render(Segment({kMiddle}, false), error));
    if (readDepth) {
        CheckDepth(session, name + ", second part", {kFar, kNear, kMiddle});
    }
    return ReadPicture(session);
}

void ReadScene(std::uint32_t samples) {
    const auto name = std::to_string(samples) + "x";
    const std::vector<Surface> all{kFar, kNear, kMiddle};
    // The picture of a depth target that shaders cannot read, as before this usage existed.
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    stripDepthSampling = true;
    CHECK(session.Resize(kWidth, kHeight, samples, error));
    stripDepthSampling = false;
    const Picture before = DrawScene(session, name, false);
    // The same session with a new device, as after a restart of the renderer.
    session.Shutdown();
    CHECK(!session.EffectAccess().depth);
    CHECK(OpenSession(session, nullptr, error));
    // The second round draws into the depth that the first one left readable. The third follows another size and the
    // fourth another sample count, each with a depth target of its own.
    constexpr int kRounds = 4;
    for (int round = 0; round < kRounds; ++round) {
        if (round == 2) {
            CHECK(session.Resize(kWidth / 2, kHeight, samples, error));
        } else if (round == 3) {
            const auto other = samples == 1 ? static_cast<std::uint32_t>(kSamplesPerTexel) : 1u;
            CHECK(session.Resize(kWidth, kHeight, other, error));
            CHECK(session.SampleCount() == other);
            const auto otherName = std::to_string(other) + "x before " + name;
            CheckPicture(otherName, DrawScene(session, otherName, true), other, all, false);
        }
        CHECK(session.Resize(kWidth, kHeight, samples, error));
        CHECK(session.SampleCount() == samples);
        CHECK(DrawScene(session, name, false) == before);
        CHECK(DrawScene(session, name, true) == before);
        CheckPicture(name + " scene", before, samples, all, false);
        BlendDepth(session);
        CheckPicture(name + " blend by depth", ReadPicture(session), samples, all, true);
        // Neither reading nor blending may have changed the depth.
        CheckDepth(session, name + ", after the blend", all);
    }
    session.Shutdown();
}

void ReadSingle() {
    ReadScene(1);
}

void ReadMultisample() {
    ReadScene(kSamplesPerTexel);
}

// The depth is offered at every sample count at which the backend can read it, and only there.
void Usage() {
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(!session.EffectAccess().depth);
    for (const std::uint32_t requested : {1u, 2u, 4u, 8u}) {
        createdDepthUsage = 0;
        CHECK(session.Resize(kWidth, kHeight, requested, error));
        const auto samples = session.SampleCount();
        const bool readable = !TestTraits().limitsDepthReads || samples == 1 || samples == 4;
        CHECK((session.EffectAccess().depth != nullptr) == readable);
        if (createdDepthUsage != 0) {
            const SDL_GPUTextureUsageFlags sampling = readable ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0;
            CHECK(createdDepthUsage == (SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | sampling));
        }
        std::printf("%u samples requested, %u used, depth readable: %d\n", requested, samples, readable);
    }
    session.Shutdown();
    CHECK(!session.EffectAccess().depth);
}

// A pass must not read what it attaches. SDL does not notice.
void Attached(std::uint32_t samples) {
    GpuSession session;
    CHECK(OpenSession(session, nullptr, error));
    CHECK(session.Resize(kWidth, kHeight, samples, error));
    CHECK(session.Render(Segment({kFar, kNear}, true), error));
    const auto access = session.EffectAccess();
    CHECK(access.depth);
    auto* sampler = CreateNearestSampler(access.device);
    auto* command = session.Commands(error);
    CHECK(command);
    SDL_GPUColorTargetInfo color{};
    color.texture = access.multisample ? access.multisample : access.color;
    color.resolve_texture = access.multisample ? access.color : nullptr;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = access.multisample ? SDL_GPU_STOREOP_RESOLVE_AND_STORE : SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = access.depth;
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPUTextureCreateInfo otherInfo{};
    otherInfo.type = SDL_GPU_TEXTURETYPE_2D;
    otherInfo.format = kSceneFormat;
    otherInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    otherInfo.width = 1;
    otherInfo.height = 1;
    otherInfo.layer_count_or_depth = 1;
    otherInfo.num_levels = 1;
    auto* other = SDL_CreateGPUTexture(access.device, &otherInfo);
    CHECK(other);
    const std::array<SDL_GPUTextureSamplerBinding, 2> depthSecond{{{other, sampler}, {access.depth, sampler}}};
    const SDL_GPUTextureSamplerBinding sceneColor{access.color, sampler};
    GpuEffectPass pass;
    const auto accepts = [&](const SDL_GPUTextureSamplerBinding* bindings, Uint32 count) {
        const auto binds = sceneBindings.samplers;
        error.clear();
        const bool accepted = pass.BindFragmentTextures(0, bindings, count, error);
        // A refusal says why and reaches no SDL function, so nothing is half bound.
        CHECK(accepted == error.empty());
        CHECK(sceneBindings.samplers == binds + (accepted ? 1 : 0));
        return accepted;
    };
    CHECK(!accepts(depthSecond.data(), 1));
    // With the depth attached: neither the depth nor the color, but still another texture.
    CHECK(pass.Begin(command, &color, 1, &depthTarget, error));
    CHECK(!accepts(&depthSecond[1], 1));
    CHECK(!accepts(depthSecond.data(), 2));
    CHECK(!accepts(&sceneColor, 1));
    CHECK(accepts(depthSecond.data(), 1));
    // A new pass ends the old one and forgets its attachments.
    CHECK(pass.Begin(command, &color, 1, nullptr, error));
    CHECK(accepts(depthSecond.data(), 2));
    CHECK(!accepts(&sceneColor, 1));
    pass.End();
    CHECK(!pass.Handle());
    CHECK(!accepts(depthSecond.data(), 1));
    // More color targets than SDL has cannot begin.
    const std::vector<SDL_GPUColorTargetInfo> many(9, color);
    error.clear();
    CHECK(!pass.Begin(command, many.data(), static_cast<Uint32>(many.size()), nullptr, error));
    CHECK(!error.empty() && !pass.Handle());
    SDL_ReleaseGPUTexture(access.device, other);
    SDL_ReleaseGPUSampler(access.device, sampler);
    CHECK(session.Finish(error));
    session.Shutdown();
}

void AttachedRefused() {
    Attached(1);
    Attached(kSamplesPerTexel);
}

struct Mode {
    const char* name;
    void (*run)();
};

constexpr std::array<Mode, 4> kModes{{
    {"single", ReadSingle},
    {"multisample", ReadMultisample},
    {"usage", Usage},
    {"attached", AttachedRefused},
}};

}

int main(int argc, char** argv) {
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
