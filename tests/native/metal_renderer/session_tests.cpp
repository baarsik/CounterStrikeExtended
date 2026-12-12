#include "metal_session.h"
#include "metal_drawable.h"
#include "radar_renderer_gpu.h"
#include "surface_mesh.h"
#include <SDL3/SDL.h>
#include <objc/runtime.h>
#include <array>
#include <atomic>
#include <cstdlib>
#include <dlfcn.h>
#include <iostream>
#include <limits>
#include <vector>
using namespace cse::render;

namespace {
std::atomic<unsigned> missingLayerDrawables{0};

// Replaces -[CAMetalLayer nextDrawable] while the fixture models a compositor that supplies no drawable.
void* MissingLayerDrawable(void*, SEL) {
    ++missingLayerDrawables;
    return nullptr;
}
}

#define CHECK(x) do { \
    if (!(x)) { \
        std::cerr << __LINE__ << ": " #x << " " << error << "\n"; \
        std::exit(1); \
    } \
} while (false)

namespace {
constexpr int kTargetSize = 16;
unsigned sceneDrawCalls = 0;
unsigned sceneIndexedDrawCalls = 0;
unsigned sceneIndexBindings = 0;
unsigned geometryUploads = 0;
bool countDepthAttachments = false;
unsigned depthAttachments = 0;
bool mixedGeometryBufferUsage = false;
// Fails the given upcoming GPU buffer allocation while nonzero.
unsigned buffersUntilFailure = 0;
// Texels written by texture uploads.
std::size_t uploadedTexels = 0;
struct SceneBindings {
    unsigned pipelines = 0;
    unsigned samplers = 0;
    unsigned singleSamplerBinds = 0;
    unsigned vertexUniforms = 0;
    unsigned fragmentUniforms = 0;
} sceneBindings;
// Narrow link seam around presentation allocation and command retirement. All successful calls use real SDL.
struct PresentationProbe {
    bool active = false;
    bool mismatch = false;
    bool zeroWindowPixels = false;
    bool noSwapchainTexture = false;
    // Report the window hidden and occluded, as SDL does after a missed AppKit notification.
    bool staleWindowFlags = false;
    unsigned allocationsUntilFailure = 0;
    unsigned swapchainCalls = 0;
    // Acquisitions that skip rather than wait, and those that returned a prefetched drawable.
    unsigned nonblockingCalls = 0;
    unsigned nonblockingAcquisitions = 0;
    // Submissions already made when the latest drawable wait began.
    unsigned submissionsBeforeAcquire = 0;
    unsigned acquisitions = 0;
    unsigned cancellations = 0;
    unsigned submissions = 0;
    unsigned blits = 0;
    unsigned clears = 0;
    unsigned fullOverwrites = 0;
} presentationProbe;

template<typename Function> Function Original(const char* name) {
    auto function = reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
    if (!function) {
        std::cerr << "Cannot resolve real SDL function " << name << "\n";
        std::exit(1);
    }
    return function;
}
}

extern "C" SDL_GPURenderPass* SDL_BeginGPURenderPass(SDL_GPUCommandBuffer* command,
    const SDL_GPUColorTargetInfo* colors, Uint32 count, const SDL_GPUDepthStencilTargetInfo* depth) {
    if (countDepthAttachments && depth) {
        ++depthAttachments;
    }
    return Original<decltype(&SDL_BeginGPURenderPass)>("SDL_BeginGPURenderPass")(command, colors, count, depth);
}

extern "C" void SDL_BindGPUGraphicsPipeline(SDL_GPURenderPass* pass, SDL_GPUGraphicsPipeline* pipeline) {
    ++sceneBindings.pipelines;
    Original<decltype(&SDL_BindGPUGraphicsPipeline)>("SDL_BindGPUGraphicsPipeline")(pass, pipeline);
}

extern "C" void SDL_BindGPUFragmentSamplers(SDL_GPURenderPass* pass, Uint32 slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 count) {
    ++sceneBindings.samplers;
    sceneBindings.singleSamplerBinds += count == 1;
    Original<decltype(&SDL_BindGPUFragmentSamplers)>("SDL_BindGPUFragmentSamplers")(pass, slot, bindings, count);
}

extern "C" void SDL_PushGPUVertexUniformData(SDL_GPUCommandBuffer* command, Uint32 slot,
    const void* data, Uint32 bytes) {
    ++sceneBindings.vertexUniforms;
    Original<decltype(&SDL_PushGPUVertexUniformData)>("SDL_PushGPUVertexUniformData")(command, slot, data, bytes);
}

extern "C" void SDL_PushGPUFragmentUniformData(SDL_GPUCommandBuffer* command, Uint32 slot,
    const void* data, Uint32 bytes) {
    ++sceneBindings.fragmentUniforms;
    Original<decltype(&SDL_PushGPUFragmentUniformData)>("SDL_PushGPUFragmentUniformData")(command, slot, data, bytes);
}

extern "C" void SDL_DrawGPUPrimitives(SDL_GPURenderPass* pass, Uint32 vertices, Uint32 instances,
    Uint32 firstVertex, Uint32 firstInstance) {
    ++sceneDrawCalls;
    Original<decltype(&SDL_DrawGPUPrimitives)>("SDL_DrawGPUPrimitives")(
        pass, vertices, instances, firstVertex, firstInstance);
}

extern "C" void SDL_BindGPUIndexBuffer(SDL_GPURenderPass* pass, const SDL_GPUBufferBinding* binding,
    SDL_GPUIndexElementSize size) {
    ++sceneIndexBindings;
    Original<decltype(&SDL_BindGPUIndexBuffer)>("SDL_BindGPUIndexBuffer")(pass, binding, size);
}

extern "C" void SDL_DrawGPUIndexedPrimitives(SDL_GPURenderPass* pass, Uint32 indices, Uint32 instances,
    Uint32 firstIndex, Sint32 vertexOffset, Uint32 firstInstance) {
    ++sceneIndexedDrawCalls;
    Original<decltype(&SDL_DrawGPUIndexedPrimitives)>("SDL_DrawGPUIndexedPrimitives")(
        pass, indices, instances, firstIndex, vertexOffset, firstInstance);
}

extern "C" void SDL_UploadToGPUBuffer(SDL_GPUCopyPass* pass, const SDL_GPUTransferBufferLocation* source,
    const SDL_GPUBufferRegion* destination, bool cycle) {
    ++geometryUploads;
    Original<decltype(&SDL_UploadToGPUBuffer)>("SDL_UploadToGPUBuffer")(pass, source, destination, cycle);
}

extern "C" void SDL_UploadToGPUTexture(SDL_GPUCopyPass* pass, const SDL_GPUTextureTransferInfo* source,
    const SDL_GPUTextureRegion* destination, bool cycle) {
    uploadedTexels += static_cast<std::size_t>(destination->w) * destination->h * destination->d;
    Original<decltype(&SDL_UploadToGPUTexture)>("SDL_UploadToGPUTexture")(pass, source, destination, cycle);
}

extern "C" SDL_GPUTexture* SDL_CreateGPUTexture(SDL_GPUDevice* device, const SDL_GPUTextureCreateInfo* info) {
    if (presentationProbe.active && presentationProbe.allocationsUntilFailure > 0 &&
        --presentationProbe.allocationsUntilFailure == 0) {
        SDL_SetError("fixture final-color allocation failure");
        return nullptr;
    }
    return Original<decltype(&SDL_CreateGPUTexture)>("SDL_CreateGPUTexture")(device, info);
}

extern "C" SDL_GPUBuffer* SDL_CreateGPUBuffer(SDL_GPUDevice* device, const SDL_GPUBufferCreateInfo* info) {
    if ((info->usage & SDL_GPU_BUFFERUSAGE_VERTEX) && (info->usage & SDL_GPU_BUFFERUSAGE_INDEX)) {
        mixedGeometryBufferUsage = true;
    }
    if (buffersUntilFailure > 0 && --buffersUntilFailure == 0) {
        SDL_SetError("fixture buffer allocation failure");
        return nullptr;
    }
    return Original<decltype(&SDL_CreateGPUBuffer)>("SDL_CreateGPUBuffer")(device, info);
}

extern "C" bool SDL_WaitAndAcquireGPUSwapchainTexture(SDL_GPUCommandBuffer* command, SDL_Window* window,
    SDL_GPUTexture** texture, Uint32* width, Uint32* height) {
    if (presentationProbe.active) {
        ++presentationProbe.swapchainCalls;
        presentationProbe.submissionsBeforeAcquire = presentationProbe.submissions;
    }
    if (presentationProbe.active && presentationProbe.noSwapchainTexture) {
        *texture = nullptr;
        int windowWidth = 0;
        int windowHeight = 0;
        if (!SDL_GetWindowSizeInPixels(window, &windowWidth, &windowHeight)) {
            return false;
        }
        *width = static_cast<Uint32>(windowWidth);
        *height = static_cast<Uint32>(windowHeight);
        return true;
    }
    const bool result = Original<decltype(&SDL_WaitAndAcquireGPUSwapchainTexture)>(
        "SDL_WaitAndAcquireGPUSwapchainTexture")(command, window, texture, width, height);
    if (result && *texture && presentationProbe.active) {
        ++presentationProbe.acquisitions;
        if (presentationProbe.mismatch) {
            ++*width; // Model a drawable-size change between preflight and acquisition; no blit may follow failure.
        }
    }
    return result;
}

extern "C" bool SDL_AcquireGPUSwapchainTexture(SDL_GPUCommandBuffer* command, SDL_Window* window,
    SDL_GPUTexture** texture, Uint32* width, Uint32* height) {
    const bool result = Original<decltype(&SDL_AcquireGPUSwapchainTexture)>(
        "SDL_AcquireGPUSwapchainTexture")(command, window, texture, width, height);
    if (presentationProbe.active) {
        ++presentationProbe.nonblockingCalls;
        presentationProbe.nonblockingAcquisitions += result && *texture;
    }
    return result;
}

extern "C" SDL_WindowFlags SDL_GetWindowFlags(SDL_Window* window) {
    const auto flags = Original<decltype(&SDL_GetWindowFlags)>("SDL_GetWindowFlags")(window);
    if (presentationProbe.active && presentationProbe.staleWindowFlags) {
        return flags | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED;
    }
    return flags;
}

extern "C" bool SDL_GetWindowSizeInPixels(SDL_Window* window, int* width, int* height) {
    if (presentationProbe.active && presentationProbe.zeroWindowPixels) {
        if (width) {
            *width = 0;
        }
        if (height) {
            *height = 0;
        }
        return true;
    }
    return Original<decltype(&SDL_GetWindowSizeInPixels)>("SDL_GetWindowSizeInPixels")(window, width, height);
}

extern "C" bool SDL_CancelGPUCommandBuffer(SDL_GPUCommandBuffer* command) {
    if (presentationProbe.active) {
        ++presentationProbe.cancellations;
    }
    return Original<decltype(&SDL_CancelGPUCommandBuffer)>("SDL_CancelGPUCommandBuffer")(command);
}

extern "C" void SDL_BlitGPUTexture(SDL_GPUCommandBuffer* command, const SDL_GPUBlitInfo* info) {
    if (presentationProbe.active) {
        ++presentationProbe.blits;
        presentationProbe.clears += info->load_op == SDL_GPU_LOADOP_CLEAR;
        presentationProbe.fullOverwrites += info->load_op == SDL_GPU_LOADOP_DONT_CARE;
    }
    Original<decltype(&SDL_BlitGPUTexture)>("SDL_BlitGPUTexture")(command, info);
}

extern "C" bool SDL_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer* command) {
    if (presentationProbe.active) {
        ++presentationProbe.submissions;
    }
    return Original<decltype(&SDL_SubmitGPUCommandBuffer)>("SDL_SubmitGPUCommandBuffer")(command);
}

DrawPacket Solid(float red, float green, float blue) {
    DrawPacket draw;
    draw.primitive = Primitive::Quads;
    draw.raster.viewport = {{0, 0, kTargetSize, kTargetSize}};
    draw.vertices.resize(4);
    draw.vertices[0].position = {{-1, -1, 0, 1}};
    draw.vertices[1].position = {{1, -1, 0, 1}};
    draw.vertices[2].position = {{1, 1, 0, 1}};
    draw.vertices[3].position = {{-1, 1, 0, 1}};
    for (auto& vertex : draw.vertices) {
        vertex.color = {{red, green, blue, 1}};
    }
    for (auto& matrix : draw.textureMatrices) {
        matrix = Matrix4::Identity();
    }
    return draw;
}

void IndexedQuads(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    frame.events = {clear, FrameEvent{}};
    frame.draws = {Solid(1, 1, 1)};
    auto& draw = frame.draws[0];
    draw.vertices.clear();
    draw.shade = Shade::Flat;
    draw.raster.shade = Shade::Flat;
    for (float center : {-0.67f, 0.0f, 0.67f}) {
        auto quad = Solid(1, 1, 1);
        for (auto& vertex : quad.vertices) {
            vertex.position[0] = center + 0.28f * vertex.position[0];
        }
        quad.vertices.back().color = center < 0 ?
            std::array<float, 4>{{1, 0, 0, 1}} : std::array<float, 4>{{0, 1, 0, 1}};
        if (center == 0) {
            quad.vertices[3].position[0] = std::numeric_limits<float>::quiet_NaN();
        }
        draw.vertices.insert(draw.vertices.end(), quad.vertices.begin(), quad.vertices.end());
    }
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    constexpr std::size_t kValidQuads = 2;
    constexpr std::size_t kVerticesPerQuad = 4;
    constexpr std::size_t kIndicesPerQuad = 6;
    constexpr std::size_t kCompactStride = 36;
    CHECK(session.Diagnostics().streamedVertexBytes == kValidQuads * kVerticesPerQuad * kCompactStride);
    CHECK(session.Diagnostics().streamedIndexBytes == kValidQuads * kIndicesPerQuad * sizeof(std::uint32_t));
    CHECK(session.Diagnostics().gpuDraws == 1);
    std::array<unsigned char, 4> pixel{};
    constexpr int middle = kTargetSize / 2;
    for (int y : {middle / 2, middle + middle / 2}) {
        CHECK(session.ReadPixels(2, y, 1, 1, 4, 1, pixel.data(), error));
        CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
        CHECK(session.ReadPixels(middle, y, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 0);
        CHECK(session.ReadPixels(kTargetSize - 3, y, 1, 1, 4, 1, pixel.data(), error));
        CHECK((pixel == std::array<unsigned char, 4>{{0, 255, 0, 255}}));
    }
    session.EnableDiagnostics(false);
}

void HudPreservesSceneDepth(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor | kClearDepth;
    frame.events = {clear, FrameEvent{}};
    auto world = Solid(1, 0, 0);
    constexpr auto depthTest = static_cast<std::size_t>(Capability::DepthTest);
    world.raster.enabled[depthTest] = true;
    world.raster.depthFunction = Compare::Less;
    for (auto& vertex : world.vertices) {
        vertex.position[2] = -0.5f;
    }
    frame.draws = {world};
    CHECK(session.Render(frame, error));

    frame.events = {FrameEvent{}};
    frame.draws = {Solid(0, 0, 1)};
    const auto scissorTest = static_cast<std::size_t>(Capability::ScissorTest);
    frame.draws[0].raster.enabled[scissorTest] = true;
    constexpr int kHalf = kTargetSize / 2;
    frame.draws[0].raster.scissor = {{0, 0, kHalf, kTargetSize}};
    depthAttachments = 0;
    countDepthAttachments = true;
    CHECK(session.Render(frame, error));
    countDepthAttachments = false;

    auto behind = world;
    for (auto& vertex : behind.vertices) {
        vertex.position[2] = 0.5f;
        vertex.color = {{0, 1, 0, 1}};
    }
    frame.draws = {behind};
    CHECK(session.Render(frame, error));
    std::array<unsigned char, 4> pixel{};
    CHECK(session.ReadPixels(4, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{0, 0, 255, 255}}));
    CHECK(session.ReadPixels(12, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
    CHECK(depthAttachments == 0);
}

void ConsecutiveDraws(MetalSession& session, std::string& error) {
    constexpr int kHalfSize = kTargetSize / 2;
    constexpr int kLeftSample = kTargetSize / 4;
    constexpr int kRightSample = kTargetSize - kLeftSample;
    constexpr unsigned char kOpaqueChannel = 255;
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.draws = {Solid(1, 0, 0), Solid(0, 1, 0)};
    FrameEvent first;
    FrameEvent second;
    second.drawIndex = 1;
    frame.events = {first, second};
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.position[0] = (vertex.position[0] - 1) * 0.5f;
    }
    for (auto& vertex : frame.draws[1].vertices) {
        vertex.position[0] = (vertex.position[0] + 1) * 0.5f;
    }
    // Functions and factors left over from prior draws cannot affect a disabled operation.
    auto& disabled = frame.draws[1].raster;
    disabled.blendSource = BlendFactor::SourceAlpha;
    disabled.blendDestination = BlendFactor::InverseDestinationColor;
    disabled.cull = Cull::Front;
    disabled.depthWrite = false;
    disabled.depthFunction = Compare::Never;
    disabled.polygonOffset = {{1, -1}};
    disabled.scissor = {{1, 2, 3, 4}};
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 1);
    const auto& counters = session.Diagnostics();
    CHECK(counters.textureLookups == 1 && counters.samplerLookups == 1 && counters.pipelineLookups == 1);
    session.EnableDiagnostics(false);
    std::array<unsigned char, 4> pixel{};
    CHECK(session.ReadPixels(kLeftSample, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
    CHECK(session.ReadPixels(kRightSample, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 0 && pixel[1] == kOpaqueChannel);
    // The discard-capable shader needs a distinct pipeline, with the same sampler and vertex bindings.
    frame.draws = {Solid(1, 0, 0), Solid(0, 1, 0)};
    frame.draws[1].raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = true;
    frame.draws[1].raster.alphaFunction = Compare::Greater;
    frame.draws[1].raster.alphaReference = 0.5f;
    for (auto& vertex : frame.draws[1].vertices) {
        vertex.color[3] = 0.25f;
    }
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    sceneBindings = {};
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 2);
    CHECK(sceneBindings.pipelines == 2 && sceneBindings.samplers == 1);
    CHECK(sceneBindings.vertexUniforms == 1 && sceneBindings.fragmentUniforms == 2);
    CHECK(session.ReadPixels(kHalfSize, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
    // Alpha functions and references remain uniforms on the same alpha-tested pipeline.
    frame.draws[0].raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = true;
    frame.draws[0].raster.alphaFunction = Compare::Greater;
    frame.draws[0].raster.alphaReference = 0.25f;
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    sceneBindings = {};
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 2);
    CHECK(sceneBindings.pipelines == 1 && sceneBindings.samplers == 1);
    CHECK(sceneBindings.vertexUniforms == 1 && sceneBindings.fragmentUniforms == 2);
    CHECK(session.ReadPixels(kHalfSize, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
    frame.draws[0].raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = false;
    // Projection and dynamic scissor state are independent of the pipeline cache key too.
    for (bool scissor : {false, true}) {
        frame.draws[1] = Solid(0, 1, 0);
        if (scissor) {
            frame.draws[1].raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)] = true;
            frame.draws[1].raster.scissor = {{kHalfSize, 0, kHalfSize, kTargetSize}};
        } else {
            frame.draws[1].projection.values[12] = 1;
        }
        sceneDrawCalls = 0;
        sceneIndexedDrawCalls = 0;
        CHECK(session.Render(frame, error));
        CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 2);
        CHECK(session.ReadPixels(kLeftSample, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
        CHECK(session.ReadPixels(kRightSample, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == 0 && pixel[1] == kOpaqueChannel);
    }
    // Equal uniforms do not permit merging distinct texture bindings.
    for (std::size_t index = 0; index < frame.draws.size(); ++index) {
        auto image = std::make_shared<TextureImage>();
        image->width = 1;
        image->height = 1;
        image->defined = true;
        image->pixels.assign(pixel.size(), 0);
        image->pixels[index] = kOpaqueChannel;
        image->pixels.back() = kOpaqueChannel;
        auto object = std::make_shared<TextureObject>();
        object->levels[0] = image;
        frame.draws[index] = Solid(1, 1, 1);
        frame.draws[index].textures[0].enabled2D = true;
        frame.draws[index].resources[0].texture2D = object;
    }
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    sceneBindings = {};
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 2);
    CHECK(sceneBindings.pipelines == 1 && sceneBindings.samplers == 2);
    CHECK(sceneBindings.vertexUniforms == 1 && sceneBindings.fragmentUniforms == 1);
    CHECK(session.Diagnostics().samplerLookups == 2);
    session.EnableDiagnostics(false);
    CHECK(session.ReadPixels(kHalfSize, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 0 && pixel[1] == kOpaqueChannel);
    // Merging translucent primitives must retain their original compositing order.
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 0, 1, 1}};
    frame.events = {clear, first, second};
    frame.draws = {Solid(1, 0, 0), Solid(0, 1, 0)};
    for (auto& draw : frame.draws) {
        draw.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
        draw.raster.blendSource = BlendFactor::SourceAlpha;
        draw.raster.blendDestination = BlendFactor::InverseSourceAlpha;
        for (auto& vertex : draw.vertices) {
            vertex.color[3] = 0.5f;
        }
    }
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls + sceneIndexedDrawCalls == 1);
    CHECK(session.ReadPixels(kHalfSize, kHalfSize, 1, 1, 4, 1, pixel.data(), error));
    constexpr int kQuarterChannel = 64;
    constexpr int kHalfChannel = 128;
    CHECK(std::abs(int(pixel[0]) - kQuarterChannel) <= 1);
    CHECK(std::abs(int(pixel[1]) - kHalfChannel) <= 1);
    CHECK(std::abs(int(pixel[2]) - kQuarterChannel) <= 1);
}

void NonfiniteGeometry(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 0, 0, 1}};
    frame.events = {clear, FrameEvent{}};
    auto left = Solid(1, 0, 0);
    auto right = Solid(0, 1, 0);
    for (auto& vertex : left.vertices) {
        vertex.position[0] = (vertex.position[0] - 1) * 0.5f;
    }
    for (auto& vertex : right.vertices) {
        vertex.position[0] = (vertex.position[0] + 1) * 0.5f;
    }
    auto clean = left;
    clean.vertices.insert(clean.vertices.end(), right.vertices.begin(), right.vertices.end());
    frame.draws = {clean};
    constexpr std::size_t kImageBytes = kTargetSize * kTargetSize * 4;
    std::array<unsigned char, kImageBytes> expected{};
    std::array<unsigned char, kImageBytes> actual{};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, expected.data(), error));
    for (const bool indexed : {false, true}) {
        auto mixed = left;
        auto bad = Solid(0, 0, 1);
        bad.vertices[1].position[0] = std::numeric_limits<float>::infinity();
        mixed.vertices.insert(mixed.vertices.end(), bad.vertices.begin(), bad.vertices.end());
        mixed.vertices.insert(mixed.vertices.end(), right.vertices.begin(), right.vertices.end());
        if (indexed) {
            mixed.primitive = Primitive::Triangles;
            // Both bad triangles use the invalid vertex. The unrelated left/right quads survive.
            mixed.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 7, 5, 8, 9, 10, 8, 10, 11};
        }
        frame.draws = {mixed};
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, actual.data(), error));
        CHECK(actual == expected);
    }
    // Invalid transforms affect their packet; a later valid packet must still render normally.
    auto badTransform = Solid(0, 0, 1);
    badTransform.modelView.values[12] = std::numeric_limits<float>::quiet_NaN();
    frame.draws = {badTransform, clean};
    FrameEvent second;
    second.drawIndex = 1;
    frame.events = {clear, FrameEvent{}, second};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, actual.data(), error));
    CHECK(actual == expected);
}

void PreparationReuse(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.draws = {Solid(1, 0, 0)};
    frame.events.resize(1);
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    const auto allocations = session.Diagnostics().preparationAllocations;
    for (unsigned index = 0; index < 8; ++index) {
        CHECK(session.Render(frame, error));
    }
    CHECK(session.Diagnostics().preparationAllocations == allocations);
    CHECK(session.Finish(error));
    session.EnableDiagnostics(false);
}

void BatchedUiPixels(MetalSession& session, std::string& error) {
    for (unsigned samples : {1u, 4u}) {
        CHECK(session.Resize(kTargetSize, kTargetSize, samples, error));
        for (auto shade : {Shade::Flat, Shade::Smooth}) {
            for (auto polygon : {PolygonMode::Fill, PolygonMode::Line}) {
                std::vector<unsigned char> expected(kTargetSize * kTargetSize * 4);
                std::vector<unsigned char> actual(expected.size());
                for (bool batch : {false, true}) {
                    Recorder recorder;
                    const auto send = [&recorder, &error](Op operation, std::uint32_t argument,
                        std::array<double, 6> values) {
                        Command command;
                        command.op = operation;
                        command.argument = argument;
                        command.values = values;
                        CHECK(recorder.Submit(command) == Status::Ok);
                    };
                    send(Op::Viewport, 0, {{0, 0, kTargetSize, kTargetSize, 0, 0}});
                    send(Op::ShadeModel, static_cast<unsigned>(shade), {});
                    Command mode;
                    mode.op = Op::PolygonMode;
                    mode.argument = static_cast<unsigned>(Cull::FrontAndBack);
                    mode.second = static_cast<unsigned>(polygon);
                    CHECK(recorder.Submit(mode) == Status::Ok);
                    send(Op::Enable, static_cast<unsigned>(Capability::Blend), {{1, 0, 0, 0, 0, 0}});
                    Command blend;
                    blend.op = Op::BlendFunction;
                    blend.argument = static_cast<unsigned>(BlendFactor::SourceAlpha);
                    blend.second = static_cast<unsigned>(BlendFactor::InverseSourceAlpha);
                    CHECK(recorder.Submit(blend) == Status::Ok);
                    for (unsigned index = 0; index < 3; ++index) {
                        const auto source = Solid(1, 1, 1);
                        std::array<Vertex, 4> quad;
                        std::copy(source.vertices.begin(), source.vertices.end(), quad.begin());
                        for (auto& vertex : quad) {
                            vertex.position[0] = vertex.position[0] * 0.75f + (index == 0 ? -0.25f : 0.25f);
                        }
                        if (index == 1) {
                            quad[0].position[0] = std::numeric_limits<float>::infinity();
                        }
                        send(Op::Color, 0, {{index == 0 ? 1.0 : 0.0, 0, index == 2 ? 1.0 : 0.0, 0.5, 0, 0}});
                        CHECK(recorder.SubmitQuad(quad) == Status::Ok);
                        if (!batch) {
                            recorder.EndQuadBatch();
                        }
                    }
                    FrameSnapshot frame;
                    frame.info.width = kTargetSize;
                    frame.info.height = kTargetSize;
                    CHECK(recorder.TakeFrameDraws(frame.draws) == Status::Ok);
                    CHECK(frame.draws.size() == (batch ? 1u : 3u));
                    FrameEvent clear;
                    clear.kind = FrameEventKind::Clear;
                    clear.clear.mask = kClearColor | kClearDepth;
                    frame.events.push_back(clear);
                    for (std::size_t index = 0; index < frame.draws.size(); ++index) {
                        FrameEvent event;
                        event.drawIndex = index;
                        frame.events.push_back(event);
                    }
                    CHECK(session.Render(frame, error));
                    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1,
                        batch ? actual.data() : expected.data(), error));
                }
                CHECK(actual == expected);
            }
        }
    }
    CHECK(session.Resize(kTargetSize, kTargetSize, 1, error));
}

void PersistentMesh(MetalSession& session, std::string& error) {
    auto source = Solid(1, 1, 1);
    auto mesh = SurfaceMesh::Create(source.vertices, error);
    CHECK(mesh && mesh->Indices().size() == 6);
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.draws = {source};
    frame.draws[0].vertices.clear();
    frame.draws[0].mesh = mesh;
    frame.draws[0].meshColor = {{0, 1, 0, 1}};
    frame.events.resize(1);
    std::array<unsigned char, 4> pixel{};
    session.EnableDiagnostics(true);
    for (unsigned repeat = 0; repeat < 4; ++repeat) {
        geometryUploads = 0;
        const auto copyPasses = session.Diagnostics().copyPasses;
        CHECK(session.Render(frame, error));
        CHECK(geometryUploads == (repeat == 0 ? 2u : 0u));
        CHECK(repeat == 0 || session.Diagnostics().copyPasses == copyPasses);
        CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == 0 && pixel[1] == 255 && pixel[2] == 0);
    }
    session.EnableDiagnostics(false);
    // Adjacent resident surfaces with identical state retain batching, including nonzero page offsets.
    FrameSnapshot batched = frame;
    batched.draws.resize(2, batched.draws[0]);
    for (std::size_t side = 0; side < batched.draws.size(); ++side) {
        auto vertices = source.vertices;
        for (auto& vertex : vertices) {
            vertex.position[0] = (vertex.position[0] + (side == 0 ? -1 : 1)) * 0.5f;
        }
        batched.draws[side].mesh = SurfaceMesh::Create(std::move(vertices), error);
    }
    FrameEvent second;
    second.drawIndex = 1;
    batched.events.push_back(second);
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(batched, error));
    CHECK(sceneIndexedDrawCalls == 1);
    CHECK(session.ReadPixels(2, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 0 && pixel[1] == 255);
    CHECK(session.ReadPixels(14, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 0 && pixel[1] == 255);
    batched.draws[1].meshColor = {{1, 0, 0, 1}};
    sceneIndexedDrawCalls = 0;
    sceneIndexBindings = 0;
    geometryUploads = 0;
    CHECK(session.Render(batched, error));
    CHECK(sceneIndexedDrawCalls == 2 && sceneIndexBindings == 1 && geometryUploads == 0);
    CHECK(session.ReadPixels(14, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 255 && pixel[1] == 0);
    // Combining overlapping translucent surfaces must retain their compositing order.
    auto orderImage = std::make_shared<TextureImage>();
    orderImage->width = 2;
    orderImage->height = 1;
    orderImage->defined = true;
    orderImage->pixels = {255, 0, 0, 255, 0, 255, 0, 255};
    auto orderTexture = std::make_shared<TextureObject>();
    orderTexture->levels[0] = orderImage;
    orderTexture->sampler.minification = Filter::Nearest;
    orderTexture->sampler.magnification = Filter::Nearest;
    for (std::size_t index = 0; index < batched.draws.size(); ++index) {
        auto& draw = batched.draws[index];
        auto vertices = source.vertices;
        for (auto& vertex : vertices) {
            vertex.texcoords[0] = {{index == 0 ? 0.25f : 0.75f, 0.5f, 0, 1}};
        }
        draw.mesh = SurfaceMesh::Create(std::move(vertices), error);
        draw.meshColor = {{1, 1, 1, 0.5f}};
        draw.textures[0].enabled2D = true;
        draw.resources[0].texture2D = orderTexture;
        draw.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
        draw.raster.blendSource = BlendFactor::SourceAlpha;
        draw.raster.blendDestination = BlendFactor::InverseSourceAlpha;
    }
    FrameEvent blueClear;
    blueClear.kind = FrameEventKind::Clear;
    blueClear.clear.mask = kClearColor;
    blueClear.clear.color = {{0, 0, 1, 1}};
    batched.events.insert(batched.events.begin(), blueClear);
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(batched, error));
    CHECK(sceneIndexedDrawCalls == 1);
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, pixel.data(), error));
    constexpr int kHalfChannel = 128;
    constexpr int kQuarterChannel = 64;
    CHECK(std::abs(int(pixel[0]) - kQuarterChannel) <= 1);
    CHECK(std::abs(int(pixel[1]) - kHalfChannel) <= 1);
    CHECK(std::abs(int(pixel[2]) - kQuarterChannel) <= 1);
    // Compare static meshes with the same immediate polygon, including scrolling, detail matrices,
    // entity color, fog, blend and polygon boundary wireframe. No pixel tolerance is relaxed.
    auto textured = Solid(1, 1, 1);
    for (auto& vertex : textured.vertices) {
        vertex.texcoords[0] = {{(vertex.position[0] + 1) * 0.5f, (vertex.position[1] + 1) * 0.5f, 0, 1}};
        vertex.texcoords[1] = vertex.texcoords[0];
        vertex.texcoords[2] = vertex.texcoords[0];
    }
    for (std::size_t unit = 0; unit < kTextureUnits; ++unit) {
        auto image = std::make_shared<TextureImage>();
        image->width = 2;
        image->height = 2;
        image->defined = true;
        image->pixels = {255, 128, 64, 255, 128, 255, 128, 255, 64, 128, 255, 255, 255, 255, 255, 255};
        auto object = std::make_shared<TextureObject>();
        object->levels[0] = image;
        object->sampler.minification = Filter::Linear;
        object->sampler.magnification = Filter::Linear;
        textured.textures[unit].enabled2D = true;
        textured.resources[unit].texture2D = object;
    }
    textured.textureMatrices[2].values[0] = 2;
    textured.textureMatrices[2].values[5] = 2;
    textured.raster.enabled[static_cast<std::size_t>(Capability::Fog)] = true;
    textured.raster.fogColor = {{0.5f, 0.25f, 0.75f, 1}};
    textured.raster.fogDensity = 0.25f;
    textured.modelView.values[14] = -0.25f;
    textured.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
    textured.raster.blendSource = BlendFactor::SourceAlpha;
    textured.raster.blendDestination = BlendFactor::InverseSourceAlpha;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 0, 1, 1}};
    FrameSnapshot comparison;
    comparison.info = frame.info;
    comparison.events = {clear, FrameEvent{}};
    const auto textureMesh = SurfaceMesh::Create(textured.vertices, error);
    constexpr std::size_t kImageBytes = kTargetSize * kTargetSize * 4;
    for (bool wire : {false, true}) {
        auto direct = textured;
        direct.vertices.clear();
        direct.mesh = textureMesh;
        direct.meshColor = {{0.25f, 0.5f, 0.75f, 0.5f}};
        direct.meshUvOffset[0][0] = 0.125f;
        direct.meshUvOffset[2][0] = 0.125f;
        direct.shade = Shade::Flat;
        direct.raster.shade = Shade::Flat;
        if (wire) {
            direct.raster.polygonMode = {{PolygonMode::Line, PolygonMode::Line}};
        }
        comparison.draws = {direct};
        CHECK(session.Render(comparison, error));
        std::array<unsigned char, kImageBytes> actual{};
        std::array<unsigned char, kImageBytes> expected{};
        CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, actual.data(), error));
        auto immediate = direct;
        immediate.mesh.reset();
        immediate.vertices = textured.vertices;
        for (auto& vertex : immediate.vertices) {
            vertex.color = direct.meshColor;
            vertex.texcoords[0][0] += direct.meshUvOffset[0][0];
            vertex.texcoords[2][0] += direct.meshUvOffset[2][0];
        }
        comparison.draws = {immediate};
        CHECK(session.Render(comparison, error));
        CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, expected.data(), error));
        CHECK(actual == expected);
    }
    // An owned frame keeps its geometry alive after the map owner retires it.
    mesh.reset();
    CHECK(session.Render(frame, error));
    frame.draws[0].mesh.reset();
    source.vertices[1].position[0] = 0;
    source.vertices[2].position[0] = 0;
    frame.draws[0].mesh = SurfaceMesh::Create(source.vertices, error);
    frame.draws[0].meshColor = {{1, 0, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(2, 8, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == 255 && pixel[1] == 0);
}

void IndexedDraws(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.draws = {Solid(1, 0, 0)};
    frame.draws[0].primitive = Primitive::Triangles;
    frame.draws[0].indices = {0, 1, 2, 0, 2, 3};
    frame.events.resize(1);
    sceneDrawCalls = 0;
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(frame, error));
    CHECK(sceneDrawCalls == 0 && sceneIndexedDrawCalls == 1);
    CHECK(!mixedGeometryBufferUsage);
    std::array<unsigned char, 4> pixel{};
    constexpr int kLeftSample = kTargetSize / 4;
    constexpr int kRightSample = kTargetSize - kLeftSample;
    constexpr int kMiddle = kTargetSize / 2;
    constexpr unsigned char kOpaqueChannel = 255;
    CHECK(session.ReadPixels(kMiddle, kMiddle, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
    // Mixed draws give the indexed mesh nonzero vertex/index offsets and exercise all streaming slots.
    constexpr unsigned kStreamReuseDraws = 9;
    for (unsigned cycle = 0; cycle < kStreamReuseDraws; ++cycle) {
        frame.draws = {Solid(1, 0, 0), Solid(0, cycle % 2 == 0 ? 1 : 0, cycle % 2 == 0 ? 0 : 1), Solid(0, 0, 1)};
        for (auto& vertex : frame.draws[0].vertices) {
            vertex.position[0] = (vertex.position[0] - 1) * 0.5f;
        }
        for (auto& vertex : frame.draws[1].vertices) {
            vertex.position[0] = (vertex.position[0] + 1) * 0.5f;
        }
        frame.draws[1].primitive = Primitive::Triangles;
        frame.draws[1].indices = {0, 1, 2, 0, 2, 3};
        FrameEvent second;
        second.drawIndex = 1;
        FrameEvent third;
        third.drawIndex = 2;
        frame.draws[2].raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)] = true;
        frame.draws[2].raster.scissor = {{0, 0, 1, 1}};
        frame.events = {FrameEvent{}, second, third};
        sceneDrawCalls = 0;
        sceneIndexedDrawCalls = 0;
        CHECK(session.Render(frame, error));
        CHECK(sceneDrawCalls == 0 && sceneIndexedDrawCalls == 2);
        CHECK(session.ReadPixels(kLeftSample, kMiddle, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == kOpaqueChannel && pixel[1] == 0);
        CHECK(session.ReadPixels(kRightSample, kMiddle, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == 0 && pixel[cycle % 2 == 0 ? 1 : 2] == kOpaqueChannel);
        CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, pixel.data(), error));
        CHECK(pixel[0] == 0 && pixel[1] == 0 && pixel[2] == kOpaqueChannel);
    }
    // Two indexed ranges share each stream but must retain separate offsets and compositing order.
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 0, 1, 1}};
    FrameEvent second;
    second.drawIndex = 1;
    frame.draws = {Solid(1, 0, 0), Solid(0, 1, 0)};
    frame.events = {clear, FrameEvent{}, second};
    for (auto& draw : frame.draws) {
        draw.primitive = Primitive::Triangles;
        draw.indices = {0, 1, 2, 0, 2, 3};
        draw.raster.enabled[static_cast<std::size_t>(Capability::Blend)] = true;
        draw.raster.blendSource = BlendFactor::SourceAlpha;
        draw.raster.blendDestination = BlendFactor::InverseSourceAlpha;
        for (auto& vertex : draw.vertices) {
            vertex.color[3] = 0.5f;
        }
    }
    frame.draws[1].raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)] = true;
    frame.draws[1].raster.scissor = {{0, 0, kTargetSize, kTargetSize}};
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(frame, error));
    CHECK(sceneIndexedDrawCalls == 2);
    CHECK(session.ReadPixels(kMiddle, kMiddle, 1, 1, 4, 1, pixel.data(), error));
    const auto orderedPixel = pixel;
    constexpr int kQuarterChannel = 64;
    constexpr int kHalfChannel = 128;
    CHECK(std::abs(int(pixel[0]) - kQuarterChannel) <= 1);
    CHECK(std::abs(int(pixel[1]) - kHalfChannel) <= 1);
    CHECK(std::abs(int(pixel[2]) - kQuarterChannel) <= 1);
    frame.draws[1].raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)] = false;
    frame.draws[1].raster.scissor = frame.draws[0].raster.scissor;
    sceneIndexedDrawCalls = 0;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(kMiddle, kMiddle, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel == orderedPixel);
    CHECK(sceneIndexedDrawCalls == 1);
    // Indexed flat and wireframe fallback must match the exact expanded triangle image.
    frame.draws = {Solid(1, 0, 0)};
    frame.draws[0].primitive = Primitive::Triangles;
    frame.draws[0].indices = {0, 1, 2, 0, 2, 3};
    frame.draws[0].vertices[2].color = {{0, 1, 0, 1}};
    frame.draws[0].vertices[3].color = {{0, 0, 1, 1}};
    frame.events = {clear, FrameEvent{}};
    constexpr std::size_t kImageBytes = kTargetSize * kTargetSize * 4;
    const auto source = frame.draws[0];
    for (bool wire : {false, true}) {
        auto indexed = source;
        indexed.shade = Shade::Flat;
        indexed.raster.shade = Shade::Flat;
        indexed.raster.polygonMode = wire ? std::array<PolygonMode, 2>{{PolygonMode::Line, PolygonMode::Line}} :
            std::array<PolygonMode, 2>{{PolygonMode::Fill, PolygonMode::Fill}};
        frame.draws[0] = indexed;
        CHECK(session.Render(frame, error));
        std::array<unsigned char, kImageBytes> actual{};
        std::array<unsigned char, kImageBytes> expected{};
        CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, actual.data(), error));
        auto expanded = indexed;
        expanded.vertices.clear();
        expanded.indices.clear();
        for (auto index : indexed.indices) {
            expanded.vertices.push_back(indexed.vertices[index]);
        }
        frame.draws[0] = expanded;
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, expected.data(), error));
        CHECK(actual == expected);
    }
}

void IndexedTextureLayout(MetalSession& session, std::string& error) {
    auto image = std::make_shared<TextureImage>();
    image->width = 2;
    image->height = 2;
    image->defined = true;
    image->pixels = {255, 64, 0, 255, 255, 0, 64, 255, 255, 128, 128, 255, 255, 32, 224, 255};
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = image;
    texture->sampler.minification = Filter::Linear;
    texture->sampler.magnification = Filter::Linear;
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    frame.events = {clear, FrameEvent{}};
    auto draw = Solid(0.75f, 0.5f, 1);
    draw.primitive = Primitive::Triangles;
    draw.indices = {0, 1, 2, 0, 2, 3};
    draw.textures[0].enabled2D = true;
    draw.resources[0].texture2D = texture;
    constexpr float kPositionW = 2.0f;
    for (auto& vertex : draw.vertices) {
        auto& position = vertex.position;
        vertex.texcoords[0] = {{0.25f + position[0], 0.5f + position[1], 0.65f, 2.0f}};
        vertex.texcoords[1] = {{0, 0, 0, 1}};
        vertex.position = {{position[0] * kPositionW, position[1] * kPositionW, 0, kPositionW}};
    }
    frame.draws = {draw};
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    constexpr std::size_t kCompactStride = 48;
    CHECK(session.Diagnostics().streamedVertexBytes == draw.vertices.size() * kCompactStride);
    constexpr std::size_t kPixelBytes = kTargetSize * kTargetSize * 4;
    std::array<unsigned char, kPixelBytes> packed{};
    std::array<unsigned char, kPixelBytes> reference{};
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, packed.data(), error));
    auto canonical = draw;
    for (auto& vertex : canonical.vertices) {
        for (std::size_t component = 0; component < 3; ++component) {
            vertex.position[component] /= kPositionW;
        }
        vertex.position[3] = 1.0f;
        vertex.texcoords[0][0] /= kPositionW;
        vertex.texcoords[0][1] /= kPositionW;
        vertex.texcoords[0][2] = 0.0f;
        vertex.texcoords[0][3] = 1.0f;
    }
    frame.draws[0] = canonical;
    const auto beforeCanonical = session.Diagnostics().streamedVertexBytes;
    CHECK(session.Render(frame, error));
    constexpr std::size_t kCanonicalStride = 36;
    CHECK(session.Diagnostics().streamedVertexBytes - beforeCanonical == canonical.vertices.size() * kCanonicalStride);
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, reference.data(), error));
    CHECK(packed == reference);
    frame.draws[0] = draw;
    auto& expanded = frame.draws[0];
    expanded.vertices.clear();
    for (auto index : draw.indices) {
        expanded.vertices.push_back(draw.vertices[index]);
    }
    expanded.indices.clear();
    const auto beforeExpanded = session.Diagnostics().streamedVertexBytes;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, reference.data(), error));
    CHECK(packed == reference);
    CHECK(session.Diagnostics().streamedVertexBytes - beforeExpanded == expanded.vertices.size() * kCompactStride);

    // A complete white second unit forces the full vertex layout without changing the result.
    auto whiteImage = std::make_shared<TextureImage>();
    whiteImage->width = 1;
    whiteImage->height = 1;
    whiteImage->defined = true;
    whiteImage->pixels.assign(4, 255);
    auto white = std::make_shared<TextureObject>(*texture);
    white->levels[0] = std::move(whiteImage);
    expanded.textures[1].enabled2D = true;
    expanded.resources[1].texture2D = white;
    const auto beforeFull = session.Diagnostics().streamedVertexBytes;
    CHECK(session.Render(frame, error));
    CHECK(session.Diagnostics().streamedVertexBytes - beforeFull == expanded.vertices.size() * sizeof(Vertex));
    CHECK(session.ReadPixels(0, 0, kTargetSize, kTargetSize, 4, 1, reference.data(), error));
    CHECK(packed == reference);

    // An actual second texture uses its own full per-vertex coordinates in the same indexed path.
    auto green = std::make_shared<TextureImage>(*image);
    for (std::size_t index = 0; index < green->pixels.size(); index += 4) {
        green->pixels[index] = 0;
        green->pixels[index + 1] = 255;
        green->pixels[index + 2] = 0;
    }
    auto second = std::make_shared<TextureObject>(*texture);
    second->levels[0] = green;
    draw.resources[1].texture2D = second;
    draw.textures[1].enabled2D = true;
    draw.textures[1].environment = EnvironmentMode::Replace;
    frame.draws[0] = draw;
    const auto previousBytes = session.Diagnostics().streamedVertexBytes;
    CHECK(session.Render(frame, error));
    CHECK(session.Diagnostics().streamedVertexBytes - previousBytes == draw.vertices.size() * sizeof(Vertex));
    std::array<unsigned char, 4> pixel{};
    CHECK(session.ReadPixels(kTargetSize / 2, kTargetSize / 2, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{0, 255, 0, 255}}));
    session.EnableDiagnostics(false);
}

extern "C" SDL_GPUFence* SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer* command) {
    if (presentationProbe.active) {
        ++presentationProbe.submissions;
    }
    return Original<decltype(&SDL_SubmitGPUCommandBufferAndAcquireFence)>(
        "SDL_SubmitGPUCommandBufferAndAcquireFence")(command);
}

void AttachmentClears(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent color;
    color.kind = FrameEventKind::Clear;
    color.clear.mask = kClearColor;
    color.clear.color = {{0, 1, 0, 1}};
    FrameEvent depth;
    depth.kind = FrameEventKind::Clear;
    depth.clear.mask = kClearDepth;
    depth.clear.depth = 0;
    frame.events = {color, depth};
    session.EnableDiagnostics(true);
    CHECK(session.Render(frame, error));
    CHECK(session.Diagnostics().gpuDraws == 0);
    CHECK(session.Diagnostics().copyPasses == 0);
    CHECK(session.Diagnostics().renderPasses == 1);
    frame.draws = {Solid(1, 0, 0)};
    frame.draws[0].raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    frame.events = {FrameEvent{}};
    CHECK(session.Render(frame, error));
    std::array<unsigned char, 4> pixel{};
    constexpr auto center = kTargetSize / 2;
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{0, 255, 0, 255}}));
    depth.clear.depth = 1;
    frame.events = {depth, FrameEvent{}};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
    frame.events.clear();
    frame.draws.clear();
    const auto passes = session.Diagnostics().renderPasses;
    CHECK(session.Render(frame, error));
    CHECK(session.Diagnostics().renderPasses == passes);
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
    session.EnableDiagnostics(false);
}

void SingleSamplerTransitions(MetalSession& session, std::string& error) {
    const auto sampled = [](std::vector<std::uint8_t> pixels) {
        auto texture = std::make_shared<TextureObject>();
        texture->sampler.minification = Filter::Nearest;
        texture->sampler.magnification = Filter::Nearest;
        auto image = std::make_shared<TextureImage>();
        image->defined = true;
        image->width = 1;
        image->height = 1;
        image->pixels = std::move(pixels);
        texture->levels[0] = std::move(image);
        return texture;
    };
    const auto white = sampled({255, 255, 255, 255});
    const auto green = sampled({0, 255, 0, 255});
    const auto transparentBlue = sampled({0, 0, 255, 0});
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    frame.events = {clear};
    for (unsigned layer = 0; layer < 3; ++layer) {
        auto draw = Solid(1, layer != 0, layer != 0);
        draw.textures[0].enabled2D = true;
        draw.resources[0].texture2D = layer == 2 ? transparentBlue : white;
        const bool right = layer == 1;
        for (auto& vertex : draw.vertices) {
            vertex.position[0] = (vertex.position[0] + (right ? 1 : -1)) * 0.5f;
        }
        if (right) {
            draw.textures[1].enabled2D = true;
            draw.resources[1].texture2D = green;
        }
        if (layer == 2) {
            draw.raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = true;
            draw.raster.alphaFunction = Compare::Greater;
            draw.raster.alphaReference = 0.5f;
        }
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.draws.push_back(std::move(draw));
        frame.events.push_back(event);
    }
    sceneBindings = {};
    CHECK(session.Render(frame, error));
    constexpr int kQuarter = kTargetSize / 4;
    std::array<unsigned char, 4> pixel{};
    CHECK(session.ReadPixels(kQuarter, kQuarter, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
    CHECK(session.ReadPixels(3 * kQuarter, kQuarter, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{0, 255, 0, 255}}));
    CHECK(sceneBindings.samplers == 3);
    CHECK(sceneBindings.singleSamplerBinds == 2);
}

void SamplingVariants(MetalSession& session, std::string& error) {
    auto image = std::make_shared<TextureImage>();
    image->width = 1;
    image->height = 1;
    image->defined = true;
    image->internal = InternalFormat::RGBA;
    image->pixels = {255, 0, 0, 255};
    auto edge = std::make_shared<TextureObject>();
    edge->sampler.minification = Filter::Linear;
    edge->sampler.magnification = Filter::Linear;
    edge->sampler.wrapS = Wrap::ClampToEdge;
    edge->levels[0] = image;
    auto border = std::make_shared<TextureObject>(*edge);
    border->sampler.wrapS = Wrap::Clamp;
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 0, 1, 1}};
    frame.events.push_back(clear);
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
        const bool right = (quadrant & 1) != 0;
        const bool upper = (quadrant & 2) != 0;
        auto draw = Solid(1, 1, 1);
        constexpr std::size_t unit = kTextureUnits - 1;
        draw.textures[unit].enabled2D = true;
        draw.textures[unit].environment = EnvironmentMode::Replace;
        draw.resources[unit].texture2D = right ? border : edge;
        draw.raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = upper;
        draw.raster.alphaFunction = Compare::Greater;
        draw.raster.alphaReference = 0.75f;
        for (auto& vertex : draw.vertices) {
            vertex.position[0] = (vertex.position[0] + (right ? 1 : -1)) * 0.5f;
            vertex.position[1] = (vertex.position[1] + (upper ? 1 : -1)) * 0.5f;
            vertex.texcoords[unit] = {{0, 0.5f, 0, 1}};
        }
        FrameEvent event;
        event.drawIndex = frame.draws.size();
        frame.events.push_back(event);
        frame.draws.push_back(std::move(draw));
    }
    sceneBindings = {};
    CHECK(session.Render(frame, error));
    std::array<unsigned char, 4> pixel{};
    constexpr int near = kTargetSize / 4;
    constexpr int far = kTargetSize - near;
    for (int y : {near, far}) {
        CHECK(session.ReadPixels(near, y, 1, 1, 4, 1, pixel.data(), error));
        CHECK((pixel == std::array<unsigned char, 4>{{255, 0, 0, 255}}));
    }
    CHECK(session.ReadPixels(far, near, 1, 1, 4, 1, pixel.data(), error));
    CHECK(pixel[0] >= 127 && pixel[0] <= 128 && pixel[1] == 0 && pixel[2] == 0);
    CHECK(pixel[3] == pixel[0]);
    CHECK(session.ReadPixels(far, far, 1, 1, 4, 1, pixel.data(), error));
    CHECK((pixel == std::array<unsigned char, 4>{{0, 0, 255, 255}}));
    CHECK(sceneBindings.pipelines == 4);
}

DrawPacket TexturedQuad(const std::shared_ptr<const TextureObject>& texture, int left, int width) {
    auto draw = Solid(1, 1, 1);
    draw.raster.viewport = {{left, 0, width, kTargetSize}};
    draw.textures[0].enabled2D = true;
    draw.textures[0].environment = EnvironmentMode::Replace;
    draw.resources[0].texture2D = texture;
    draw.vertices[0].texcoords[0] = {{0, 0, 0, 1}};
    draw.vertices[1].texcoords[0] = {{1, 0, 0, 1}};
    draw.vertices[2].texcoords[0] = {{1, 1, 0, 1}};
    draw.vertices[3].texcoords[0] = {{0, 1, 0, 1}};
    return draw;
}

std::array<unsigned char, 4> Pixel(MetalSession& session, int x, int y, std::string& error) {
    std::array<unsigned char, 4> pixel{};
    CHECK(session.ReadPixels(x, y, 1, 1, 4, 1, pixel.data(), error));
    return pixel;
}

std::shared_ptr<const TextureObject> SolidTexture(unsigned char red, unsigned char green) {
    auto image = std::make_shared<TextureImage>();
    image->defined = true;
    image->width = 1;
    image->height = 1;
    image->pixels = {red, green, 0, 255};
    auto object = std::make_shared<TextureObject>();
    object->levels[0] = image;
    object->sampler.minification = Filter::Nearest;
    object->sampler.magnification = Filter::Nearest;
    return object;
}

// A subimage version patches the cached GPU image of its predecessor without disturbing
// draws that already sampled the predecessor or that sample it in the same segment.
void TextureRegionPatches(MetalSession& session, std::string& error) {
    constexpr int kTexels = 4;
    constexpr int kHalf = kTargetSize / 2;
    constexpr std::array<unsigned char, 4> kRed{{255, 0, 0, 255}};
    constexpr std::array<unsigned char, 4> kBlue{{0, 0, 255, 255}};
    constexpr std::array<unsigned char, 4> kGreen{{0, 255, 0, 255}};
    LegacyState state;
    TextureStore store;
    CHECK(store.Bind(state, TextureTarget::Texture2D, 1) == Status::Ok);
    for (auto filter : {TextureParameter::MinFilter, TextureParameter::MagFilter}) {
        CHECK(store.Parameter(state, TextureTarget::Texture2D, filter, static_cast<double>(Filter::Nearest)) ==
            Status::Ok);
    }
    TextureUpload upload;
    upload.width = kTexels;
    upload.height = kTexels;
    for (int texel = 0; texel < kTexels * kTexels; ++texel) {
        upload.bytes.insert(upload.bytes.end(), kRed.begin(), kRed.end());
    }
    CHECK(store.Upload(state, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
    // The changed corner covers texels [0, 2) on both axes: target pixels below eight in a full quad.
    TextureUpload corner;
    corner.width = kTexels / 2;
    corner.height = kTexels / 2;
    const auto subimage = [&](const std::array<unsigned char, 4>& color) {
        corner.bytes.clear();
        for (int texel = 0; texel < corner.width * corner.height; ++texel) {
            corner.bytes.insert(corner.bytes.end(), color.begin(), color.end());
        }
        CHECK(store.Upload(state, TextureTarget::Texture2D, corner, {}, true) == Status::Ok);
        return store.Bound(state, TextureTarget::Texture2D);
    };
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.events.resize(1);
    frame.draws = {TexturedQuad(store.Bound(state, TextureTarget::Texture2D), 0, kTargetSize)};
    session.EnableDiagnostics(true);
    const auto& counters = session.Diagnostics();
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 2, 2, error) == kRed);
    auto allocations = counters.sampledTextureAllocations;
    uploadedTexels = 0;
    frame.draws[0] = TexturedQuad(subimage(kBlue), 0, kTargetSize);
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 2, 2, error) == kBlue && Pixel(session, 13, 13, error) == kRed);
    CHECK(counters.sampledTexturePatches == 1 && counters.sampledTextureAllocations == allocations);
    CHECK(uploadedTexels == static_cast<std::size_t>(corner.width * corner.height));
    // A sampler-only version reuses the image without an upload.
    CHECK(store.Parameter(state, TextureTarget::Texture2D, TextureParameter::WrapS,
        static_cast<double>(Wrap::ClampToEdge)) == Status::Ok);
    uploadedTexels = 0;
    frame.draws[0] = TexturedQuad(store.Bound(state, TextureTarget::Texture2D), 0, kTargetSize);
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 2, 2, error) == kBlue);
    CHECK(counters.sampledTexturePatches == 2 && uploadedTexels == 0);
    // An earlier pending segment sampled blue before a later segment patches the same image green.
    frame.draws[0] = TexturedQuad(store.Bound(state, TextureTarget::Texture2D), 0, kHalf);
    CHECK(session.Render(frame, error));
    frame.draws[0] = TexturedQuad(subimage(kGreen), kHalf, kHalf);
    CHECK(session.Render(frame, error));
    CHECK(counters.sampledTexturePatches == 3);
    CHECK(Pixel(session, 1, 2, error) == kBlue && Pixel(session, kHalf + 1, 2, error) == kGreen);
    // In one segment a draw of the old version keeps it, so the new version gets its own image.
    const auto green = store.Bound(state, TextureTarget::Texture2D);
    const auto red = subimage(kRed);
    frame.draws = {TexturedQuad(green, 0, kHalf), TexturedQuad(red, kHalf, kHalf)};
    frame.events.resize(2);
    frame.events[1].drawIndex = 1;
    allocations = counters.sampledTextureAllocations;
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 1, 2, error) == kGreen && Pixel(session, kHalf + 1, 2, error) == kRed);
    CHECK(counters.sampledTexturePatches == 3 && counters.sampledTextureAllocations == allocations + 1);
    // An older version never patches a newer cached image.
    frame.draws = {TexturedQuad(green, 0, kTargetSize)};
    frame.events.resize(1);
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 2, 2, error) == kGreen);
    frame.draws = {TexturedQuad(red, 0, kTargetSize)};
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 2, 2, error) == kRed && counters.sampledTexturePatches == 3);
    CHECK(session.Finish(error));
    session.EnableDiagnostics(false);
}

// Capacity eviction removes the least recently used image and keeps recently sampled ones resident.
void TextureCacheRecency(MetalSession& session, std::string& error) {
    constexpr std::size_t kLargestEntryBudget = 2048;
    constexpr std::size_t kFinishInterval = 256;
    constexpr unsigned char kOldestRed = 2;
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.events.resize(1);
    session.EnableDiagnostics(true);
    const auto& counters = session.Diagnostics();
    const auto render = [&](const std::shared_ptr<const TextureObject>& object) {
        frame.draws = {TexturedQuad(object, 0, kTargetSize)};
        CHECK(session.Render(frame, error));
    };
    // Other fixtures may have left entries; capacity eviction must take the oldest of these first.
    std::vector<std::shared_ptr<const TextureObject>> textures;
    const auto recent = SolidTexture(1, 0);
    const auto oldest = SolidTexture(kOldestRed, 0);
    CHECK(session.Finish(error));
    render(oldest);
    render(recent);
    const auto evictions = counters.sampledTextureCapacityEvictions;
    for (std::size_t index = 0; index <= kLargestEntryBudget && counters.sampledTextureCapacityEvictions == evictions;
        ++index) {
        textures.push_back(SolidTexture(0, static_cast<unsigned char>(index)));
        render(textures.back());
        if (index % kFinishInterval == 0) {
            render(recent);
            CHECK(session.Finish(error));
        }
    }
    CHECK(counters.sampledTextureCapacityEvictions > evictions);
    const auto allocations = counters.sampledTextureAllocations;
    render(recent);
    CHECK(counters.sampledTextureAllocations == allocations);
    // The oldest entry may have been evicted already, but not the recently sampled one.
    render(textures.back());
    CHECK(counters.sampledTextureAllocations == allocations);
    CHECK(session.Finish(error));
    session.EnableDiagnostics(false);
}

// Allocation failures below the cache budget release unused cache entries or stream geometry.
void AllocationRecovery(MetalSession& session, std::string& error) {
    FrameSnapshot frame;
    frame.info.width = kTargetSize;
    frame.info.height = kTargetSize;
    frame.events.resize(1);
    const auto first = SolidTexture(0, 64);
    const auto second = SolidTexture(0, 128);
    frame.draws = {TexturedQuad(first, 0, kTargetSize)};
    CHECK(session.Render(frame, error));
    session.EnableDiagnostics(true);
    const auto& counters = session.Diagnostics();
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.allocationsUntilFailure = 1;
    frame.draws = {TexturedQuad(second, 0, kTargetSize)};
    CHECK(session.Render(frame, error));
    CHECK(presentationProbe.allocationsUntilFailure == 0);
    presentationProbe.active = false;
    CHECK(Pixel(session, 8, 8, error)[1] == 128);
    // The retry released the unused first image, so it is created again.
    const auto allocations = counters.sampledTextureAllocations;
    frame.draws = {TexturedQuad(first, 0, kTargetSize)};
    CHECK(session.Render(frame, error));
    CHECK(Pixel(session, 8, 8, error)[1] == 64 && counters.sampledTextureAllocations == allocations + 1);
    session.EnableDiagnostics(false);
    // A failed resident mesh page streams the surface instead of failing the frame.
    auto source = Solid(1, 1, 1);
    frame.draws = {source};
    frame.draws[0].vertices.clear();
    frame.draws[0].mesh = SurfaceMesh::Create(source.vertices, error);
    frame.draws[0].meshColor = {{0, 0, 1, 1}};
    CHECK(frame.draws[0].mesh);
    buffersUntilFailure = 1;
    CHECK(session.Render(frame, error));
    CHECK(buffersUntilFailure == 0);
    CHECK((Pixel(session, 8, 8, error) == std::array<unsigned char, 4>{{0, 0, 255, 255}}));
    CHECK(session.Finish(error));
}

void StreamSubmissionLimit(MetalSession& session, std::string& error) {
    // Mirrors the session's per-submission stream limit. Metal fails a command buffer that references tens of
    // thousands of buffers, and every later submission with it, so many small uploads split across submissions.
    constexpr std::size_t kStreamsPerSubmission = 1024;
    constexpr std::size_t kFullSubmissions = 3;
    const std::array<float, 4> vertex{{1, 2, 3, 4}};
    SDL_GPUBufferBinding binding{};
    CHECK(session.Finish(error));
    session.EnableDiagnostics(true);
    const auto& counters = session.Diagnostics();
    for (std::size_t index = 0; index < kStreamsPerSubmission; ++index) {
        CHECK(session.UploadEffectVertices(vertex.data(), sizeof(vertex), binding, error));
    }
    CHECK(counters.commandBuffers == 0);
    for (std::size_t index = kStreamsPerSubmission; index < kStreamsPerSubmission * kFullSubmissions + 1; ++index) {
        CHECK(session.UploadEffectVertices(vertex.data(), sizeof(vertex), binding, error));
    }
    CHECK(counters.commandBuffers == kFullSubmissions);
    CHECK(session.Finish(error));
    CHECK(counters.commandBuffers == kFullSubmissions + 1);
    session.EnableDiagnostics(false);
}

int main() {
    std::string error;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    SDL_SetAssertionHandler([](const SDL_AssertData* assertion, void*) {
        std::cerr << "SDL assertion: " << assertion->condition << "\n";
        return SDL_ASSERTION_ABORT;
    }, nullptr);
    MetalSession session;
    CHECK(session.Initialize(nullptr, true, error));
    CHECK(session.Resize(16, 16, 1, error));
    PreparationReuse(session, error);
    IndexedQuads(session, error);
    ConsecutiveDraws(session, error);
    for (unsigned samples : {1u, 4u}) {
        CHECK(session.Resize(kTargetSize, kTargetSize, samples, error));
        HudPreservesSceneDepth(session, error);
    }
    CHECK(session.Resize(kTargetSize, kTargetSize, 1, error));
    IndexedDraws(session, error);
    IndexedTextureLayout(session, error);
    NonfiniteGeometry(session, error);
    BatchedUiPixels(session, error);
    PersistentMesh(session, error);
    AttachmentClears(session, error);
    SamplingVariants(session, error);
    SingleSamplerTransitions(session, error);
    TextureRegionPatches(session, error);
    TextureCacheRecency(session, error);
    AllocationRecovery(session, error);
    StreamSubmissionLimit(session, error);
    FrameSnapshot frame;
    frame.info.width = 16;
    frame.info.height = 16;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor | kClearDepth;
    clear.clear.color = {{0, 0, 0, 1}};
    frame.events.push_back(clear);
    frame.draws.push_back(Solid(1, 0, 0));
    FrameEvent draw;
    frame.events.push_back(draw);
    clear.clear.color = {{0, 1, 0, 1}};
    clear.clear.mask = kClearColor;
    clear.clear.scissorEnabled = true;
    clear.clear.scissor = {{0, 0, 16, 8}};
    frame.events.push_back(clear);
    CHECK(session.Render(frame, error));
    std::vector<unsigned char> rgba(16 * 16 * 4);
    CHECK(session.ReadPixels(0, 0, 16, 16, 4, 4, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255 && rgba[2] == 0);
    CHECK(rgba[16 * 15 * 4] == 255 && rgba[16 * 15 * 4 + 1] == 0);
    // Incremental calls preserve target and readback returns RGB with pack padding untouched.
    std::vector<unsigned char> rgb(24, 91);
    CHECK(session.ReadPixels(0, 0, 3, 2, 3, 4, rgb.data(), error));
    CHECK(rgb[0] == 0 && rgb[1] == 255 && rgb[9] == 91 && rgb[12 + 1] == 255);
    frame.events.clear();
    frame.draws[0] = Solid(0, 0, 1);
    frame.events.push_back(draw);
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 255);
    CHECK(!session.ReadPixels(-1, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(session.Finish(error));
    CHECK(session.Resize(16, 16, 4, error));
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[2] == 255);
    CHECK(session.Resize(16, 16, 1, error));
    // Incomplete fixed-function units are disabled, including REPLACE (white is not a substitute).
    for (unsigned kind = 0; kind < 3; ++kind) {
        auto incomplete = std::make_shared<TextureObject>();
        if (kind == 2) {
            auto base = std::make_shared<TextureImage>();
            base->defined = true;
            base->width = 2;
            base->height = 2;
            base->internal = InternalFormat::RGBA;
            base->pixels.assign(16, 255);
            incomplete->levels[0] = base;
            incomplete->sampler.minification = Filter::NearestMipmapNearest;
        }
        frame.draws[0] = Solid(1, 0, 1);
        frame.draws[0].textures[0].enabled2D = true;
        frame.draws[0].textures[0].environment = EnvironmentMode::Replace;
        if (kind != 0) {
            frame.draws[0].resources[0].texture2D = incomplete;
        }
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, rgba.data(), error));
        CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 255 && rgba[3] == 255);
    }
    // Explicit border anisotropy integrates four distinct nearest taps at source columns18/22/26/30.
    // The center-only sample at column24 is blue, whereas two of the four taps are red.
    for (unsigned anisotropy : {1u, 4u}) {
        auto source = std::make_shared<TextureImage>();
        source->defined = true;
        source->width = 64;
        source->height = 64;
        source->internal = InternalFormat::RGBA;
        for (int y = 0; y < source->height; ++y) {
            for (int x = 0; x < source->width; ++x) {
                const bool red = x == 18 || x == 22;
                source->pixels.insert(source->pixels.end(), {static_cast<unsigned char>(red ? 255 : 0), 0,
                    static_cast<unsigned char>(red ? 0 : 255), 255});
            }
        }
        auto anisotropic = std::make_shared<TextureObject>();
        anisotropic->levels[0] = source;
        anisotropic->sampler.minification = Filter::Nearest;
        anisotropic->sampler.magnification = Filter::Nearest;
        anisotropic->sampler.wrapS = Wrap::Clamp;
        anisotropic->sampler.wrapT = Wrap::Clamp;
        anisotropic->sampler.requestedAnisotropy = float(anisotropy);
        frame.draws[0] = Solid(1, 1, 1);
        auto& packet = frame.draws[0];
        packet.textures[0].enabled2D = true;
        packet.resources[0].texture2D = anisotropic;
        for (auto& vertex : packet.vertices) {
            vertex.texcoords[0] = {{(vertex.position[0] + 1) * 2, (vertex.position[1] + 1) * 0.5f, 0, 1}};
        }
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(1, 8, 1, 1, 4, 1, rgba.data(), error));
        CHECK(rgba[0] == (anisotropy == 1 ? 0 : 128));
        CHECK(rgba[2] == (anisotropy == 1 ? 255 : 128));
    }
    // Oversized requests must sample the same pixels as the supported maximum in
    // both the device sampler and the explicit border-sampling shader path.
    for (Wrap wrap : {Wrap::ClampToEdge, Wrap::Clamp}) {
        std::vector<unsigned char> maximumPixels;
        for (float requested : {16.0f, 32.0f}) {
            auto anisotropic = std::make_shared<TextureObject>(*frame.draws[0].resources[0].texture2D);
            anisotropic->sampler.wrapS = wrap;
            anisotropic->sampler.wrapT = wrap;
            anisotropic->sampler.requestedAnisotropy = requested;
            frame.draws[0].resources[0].texture2D = anisotropic;
            CHECK(session.Render(frame, error));
            CHECK(session.ReadPixels(0, 0, 16, 16, 4, 4, rgba.data(), error));
            if (requested == 16) {
                maximumPixels = rgba;
            } else {
                CHECK(rgba == maximumPixels);
            }
        }
    }
    // Owned versions remain immutable while successive command buffers are pending.
    auto image = std::make_shared<TextureImage>();
    image->defined = true;
    image->width = 2;
    image->height = 2;
    image->internal = InternalFormat::RGBA;
    image->pixels = {255, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
    auto texture = std::make_shared<TextureObject>();
    texture->sampler.minification = Filter::Nearest;
    texture->sampler.magnification = Filter::Nearest;
    texture->sampler.wrapS = Wrap::ClampToEdge;
    texture->sampler.wrapT = Wrap::ClampToEdge;
    texture->levels[0] = image;
    auto textured = Solid(1, 1, 1);
    textured.textures[0].enabled2D = true;
    textured.textures[0].environment = EnvironmentMode::Replace;
    textured.resources[0].texture2D = texture;
    textured.vertices[0].texcoords[0] = {{0, 0, 0, 1}};
    textured.vertices[1].texcoords[0] = {{1, 0, 0, 1}};
    textured.vertices[2].texcoords[0] = {{1, 1, 0, 1}};
    textured.vertices[3].texcoords[0] = {{0, 1, 0, 1}};
    frame.draws[0] = textured;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, 16, 16, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    CHECK(rgba[16 * 15 * 4] == 0 && rgba[16 * 15 * 4 + 1] == 255);
    auto edited = std::make_shared<TextureImage>(*image);
    edited->pixels.assign(16, 255);
    auto version = std::make_shared<TextureObject>(*texture);
    version->generation = 2;
    version->levels[0] = edited;
    frame.draws[0].resources[0].texture2D = version;
    CHECK(session.Render(frame, error));
    frame.draws[0] = textured;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0);
    // Real TextureStore subimages fork versions retained by already captured packets.
    LegacyState capturedState;
    TextureStore store;
    CHECK(store.Bind(capturedState, TextureTarget::Texture2D, 1) == Status::Ok);
    CHECK(store.Parameter(capturedState, TextureTarget::Texture2D, TextureParameter::MinFilter,
        static_cast<double>(Filter::Nearest)) == Status::Ok);
    TextureUpload upload;
    upload.width = 1;
    upload.height = 1;
    upload.bytes = {255, 0, 0, 255};
    CHECK(store.Upload(capturedState, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
    auto beforeSubimage = store.Bound(capturedState, TextureTarget::Texture2D);
    upload.bytes = {0, 0, 255, 255};
    CHECK(store.Upload(capturedState, TextureTarget::Texture2D, upload, {}, true) == Status::Ok);
    frame.draws[0] = textured;
    frame.draws[0].resources[0].texture2D = store.Bound(capturedState, TextureTarget::Texture2D);
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[2] == 255);
    frame.draws[0].resources[0].texture2D = beforeSubimage;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[2] == 0);
    // Clamp-to-border differs from edge clamp even with the engine's default anisotropy16.
    frame.draws[0] = textured;
    auto border = std::make_shared<TextureObject>(*texture);
    border->sampler.minification = Filter::Linear;
    border->sampler.magnification = Filter::Linear;
    border->sampler.requestedAnisotropy = 16;
    border->sampler.wrapS = Wrap::Clamp;
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.texcoords[0] = {{0, 0.25f, 0, 1}};
    }
    frame.draws[0].resources[0].texture2D = border;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] >= 127 && rgba[0] <= 128 && rgba[1] == 0 && rgba[3] >= 127 && rgba[3] <= 128);
    // Nearest GL_CLAMP selects the final texel at and beyond the upper endpoint.
    auto nearestClamp = std::make_shared<TextureObject>(*texture);
    nearestClamp->sampler.wrapS = Wrap::Clamp;
    nearestClamp->sampler.wrapT = Wrap::Clamp;
    frame.draws[0] = textured;
    frame.draws[0].resources[0].texture2D = nearestClamp;
    for (float endpoint : {1.0f, 2.0f}) {
        for (auto& vertex : frame.draws[0].vertices) {
            vertex.texcoords[0] = {{endpoint, endpoint, 0, 1}};
        }
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
        CHECK(rgba[0] == 0 && rgba[1] == 255 && rgba[3] == 255);
    }
    auto nearestRectangle = std::make_shared<TextureObject>(*nearestClamp);
    nearestRectangle->target = TextureTarget::Rectangle;
    frame.draws[0].textures[0].enabled2D = false;
    frame.draws[0].textures[0].enabledRectangle = true;
    frame.draws[0].resources[0].rectangle = nearestRectangle;
    for (float endpoint : {2.0f, 4.0f}) {
        for (auto& vertex : frame.draws[0].vertices) {
            vertex.texcoords[0] = {{endpoint, endpoint, 0, 1}};
        }
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
        CHECK(rgba[0] == 0 && rgba[1] == 255 && rgba[3] == 255);
    }
    // Linear border filtering cannot introduce components absent from the legacy internal format.
    for (auto mode : {EnvironmentMode::Modulate, EnvironmentMode::Combine}) {
        for (auto format : {InternalFormat::RGB, InternalFormat::Alpha}) {
            auto componentImage = std::make_shared<TextureImage>();
            componentImage->defined = true;
            componentImage->width = 1;
            componentImage->height = 1;
            componentImage->internal = format;
            componentImage->pixels = format == InternalFormat::RGB ?
                std::vector<std::uint8_t>{255, 128, 64, 255} : std::vector<std::uint8_t>{255, 255, 255, 128};
            auto componentTexture = std::make_shared<TextureObject>();
            componentTexture->levels[0] = componentImage;
            componentTexture->sampler.minification = Filter::Linear;
            componentTexture->sampler.magnification = Filter::Linear;
            componentTexture->sampler.wrapS = Wrap::Clamp;
            componentTexture->sampler.wrapT = Wrap::ClampToEdge;
            frame.draws[0] = textured;
            frame.draws[0].textures[0].environment = mode;
            frame.draws[0].resources[0].texture2D = componentTexture;
            for (auto& vertex : frame.draws[0].vertices) {
                vertex.color = {{0.8f, 0.6f, 0.4f, 0.5f}};
                vertex.texcoords[0] = {{0, 0.5f, 0, 1}};
            }
            CHECK(session.Render(frame, error));
            CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
            if (format == InternalFormat::RGB) {
                CHECK(rgba[0] == 102 && rgba[1] == 38 && rgba[2] == 13 && rgba[3] == 128);
            } else if (mode == EnvironmentMode::Combine) {
                CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 32);
            } else {
                CHECK(rgba[0] == 204 && rgba[1] == 153 && rgba[2] == 102 && rgba[3] == 32);
            }
        }
    }
    // A single physical level still uses MIN_NEAREST when its derivatives minify.
    auto singleImage = std::make_shared<TextureImage>();
    singleImage->defined = true;
    singleImage->width = 2;
    singleImage->height = 1;
    singleImage->internal = InternalFormat::RGBA;
    singleImage->pixels = {255, 0, 0, 255, 0, 255, 0, 255};
    auto singleTexture = std::make_shared<TextureObject>();
    singleTexture->levels[0] = singleImage;
    singleTexture->sampler.minification = Filter::Nearest;
    singleTexture->sampler.magnification = Filter::Linear;
    for (auto wrap : {Wrap::Repeat, Wrap::ClampToEdge, Wrap::Clamp}) {
        singleTexture->sampler.wrapS = wrap;
        singleTexture->sampler.wrapT = wrap;
        frame.draws[0] = textured;
        // Cross 32 texels in 16 pixels, centered on u=.4 at pixel (8,8).
        frame.draws[0].resources[0].texture2D = std::make_shared<TextureObject>(*singleTexture);
        for (auto& vertex : frame.draws[0].vertices) {
            vertex.texcoords[0] = {{vertex.position[0] * 8.0f - 0.1f, 0.5f, 0, 1}};
        }
        CHECK(session.Render(frame, error));
        CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
        CHECK(rgba[0] == 255 && rgba[1] == 0);
    }
    // R_SetupGL can extend the viewport one pixel below the scene during view-rectangle rounding.
    // Cropping must preserve the original projection/UV mapping, not stretch the visible portion.
    auto viewportImage = std::make_shared<TextureImage>();
    viewportImage->defined = true;
    viewportImage->width = 2;
    viewportImage->height = 2;
    viewportImage->internal = InternalFormat::RGBA;
    viewportImage->pixels = {255, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
    auto viewportTexture = std::make_shared<TextureObject>();
    viewportTexture->levels[0] = viewportImage;
    viewportTexture->sampler.minification = Filter::Nearest;
    viewportTexture->sampler.magnification = Filter::Nearest;
    viewportTexture->sampler.wrapS = Wrap::ClampToEdge;
    viewportTexture->sampler.wrapT = Wrap::ClampToEdge;
    frame.draws[0] = textured;
    frame.draws[0].resources[0].texture2D = viewportTexture;
    frame.draws[0].raster.viewport = {{0, -2, 16, 18}};
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.texcoords[0] = {{0.5f, vertex.position[1] * 0.5f + 0.5f, 0, 1}};
    }
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 7, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255);
    // Smooth color interpolation also detects stretching at the exact one-pixel rounding margin.
    frame.draws[0] = Solid(0, 0, 0);
    frame.draws[0].shade = Shade::Smooth;
    frame.draws[0].raster.shade = Shade::Smooth;
    frame.draws[0].raster.viewport = {{0, -1, 16, 17}};
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.color[1] = vertex.position[1] * 0.5f + 0.5f;
    }
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 7, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] >= 127 && rgba[1] <= 128);
    frame.draws[0] = textured;
    frame.draws[0].resources[0].texture2D = viewportTexture;
    // Horizontal overflow also retains the source texture scale.
    frame.draws[0].raster.viewport = {{4, 0, 16, 16}};
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.texcoords[0] = {{0.5f, vertex.position[0] * 0.5f + 0.5f, 0, 1}};
    }
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(10, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    frame.draws[0] = Solid(0, 1, 0);
    frame.draws[0].raster.viewport = {{16, 0, 16, 16}};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(10, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    // Reject events with no result destination rather than accepting lost readback bytes.
    FrameEvent readback;
    readback.kind = FrameEventKind::Readback;
    frame.events.push_back(readback);
    CHECK(!session.Render(frame, error));
    frame.events.pop_back();
    clear.clear.mask = kClearStencil;
    frame.events.push_back(clear);
    CHECK(!session.Render(frame, error));
    frame.events.pop_back();
    // Mips select owned level1, rather than silently falling back to the red base image.
    auto mipBase = std::make_shared<TextureImage>();
    mipBase->defined = true;
    mipBase->width = 4;
    mipBase->height = 4;
    mipBase->internal = InternalFormat::RGBA8;
    mipBase->pixels.resize(64);
    for (unsigned pixel = 0; pixel < 16; ++pixel) {
        mipBase->pixels[pixel * 4] = 255;
        mipBase->pixels[pixel * 4 + 3] = 255;
    }
    auto mipOne = std::make_shared<TextureImage>();
    mipOne->defined = true;
    mipOne->width = 2;
    mipOne->height = 2;
    mipOne->internal = InternalFormat::RGBA8;
    mipOne->pixels = {0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
    auto mipTexture = std::make_shared<TextureObject>();
    mipTexture->levels[0] = mipBase;
    mipTexture->levels[1] = mipOne;
    mipTexture->sampler.minification = Filter::NearestMipmapNearest;
    mipTexture->sampler.maximumLevel = 1;
    frame.draws[0] = textured;
    frame.draws[0].raster.viewport = {{0, 0, 2, 2}};
    frame.draws[0].resources[0].texture2D = mipTexture;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(0, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[2] == 255);
    // Palette identity participates in the immutable GPU texture cache key.
    auto indexImage = std::make_shared<TextureImage>();
    indexImage->defined = true;
    indexImage->width = 1;
    indexImage->height = 1;
    indexImage->internal = InternalFormat::ColorIndex8;
    indexImage->pixels = {7};
    auto indexed = std::make_shared<TextureObject>();
    indexed->levels[0] = indexImage;
    indexed->sampler.minification = Filter::Nearest;
    auto paletteRed = std::make_shared<SharedPalette>();
    (*paletteRed)[21] = 255;
    auto paletteGreen = std::make_shared<SharedPalette>();
    (*paletteGreen)[22] = 255;
    frame.draws[0] = textured;
    frame.draws[0].resources[0].texture2D = indexed;
    frame.draws[0].palette = paletteRed;
    // Per-texture palettes are unsupported: the draw is skipped and the rest of the frame renders.
    CHECK(session.Render(frame, error) && error.empty());
    frame.draws[0].sharedTexturePalette = true;
    CHECK(session.Render(frame, error));
    frame.draws[0].palette = paletteGreen;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255);
    frame.draws[0].palette = paletteRed;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    // Captured indexed draws can use the same image and different palettes in one render segment.
    auto secondPaletteDraw = frame.draws[0];
    secondPaletteDraw.palette = paletteGreen;
    frame.draws.push_back(std::move(secondPaletteDraw));
    FrameEvent secondPaletteEvent;
    secondPaletteEvent.drawIndex = 1;
    frame.events.push_back(secondPaletteEvent);
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255);
    // An unsupported later draw is skipped without discarding the earlier draw in the segment.
    frame.draws[0].palette = paletteRed;
    frame.draws[1].sharedTexturePalette = false;
    CHECK(session.Render(frame, error) && error.empty());
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    frame.events.pop_back();
    frame.draws.pop_back();
    // Reversed depth range is exercised by the engine's z-trick owner.
    frame.draws[0] = Solid(1, 0, 0);
    frame.draws[0].raster.enabled[static_cast<unsigned>(Capability::DepthTest)] = true;
    frame.draws[0].raster.depthFunction = Compare::GreaterEqual;
    frame.draws[0].raster.depthRange = {{1, 0.5}};
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.position[2] = -0.5f;
    }
    clear.clear.mask = kClearColor | kClearDepth;
    clear.clear.depth = 0;
    clear.clear.scissorEnabled = false;
    frame.events.insert(frame.events.begin(), clear);
    CHECK(session.Render(frame, error));
    frame.draws[0].vertices[0].position[2] = 0.5f;
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.position[2] = 0.5f;
        vertex.color = {{0, 1, 0, 1}};
    }
    frame.events.erase(frame.events.begin());
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    // Masked clear preserves red while replacing green, and ignores the scene viewport.
    clear.clear.mask = kClearColor;
    clear.clear.color = {{0, 1, 1, 1}};
    clear.clear.colorWrite = {{false, true, false, false}};
    frame.events = {clear};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 255 && rgba[2] == 0);
    // Back-face culling retains the engine's CCW front face; front culling removes it.
    frame.draws[0] = Solid(1, 0, 0);
    frame.draws[0].raster.enabled[static_cast<unsigned>(Capability::CullFace)] = true;
    frame.draws[0].raster.cull = Cull::Back;
    clear.clear.color = {{0, 0, 0, 1}};
    clear.clear.colorWrite = {{true, true, true, true}};
    frame.events = {clear, draw};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255);
    frame.draws[0].raster.cull = Cull::Front;
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0);
    // Quad wireframe has no triangulation diagonal through the center.
    frame.draws[0].raster.enabled[static_cast<unsigned>(Capability::CullFace)] = false;
    frame.draws[0].raster.polygonMode = {{PolygonMode::Line, PolygonMode::Line}};
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0);
    // Rectangle coordinates remain homogeneous until fragment division by Q.
    auto rectangle = std::make_shared<TextureObject>(*texture);
    rectangle->target = TextureTarget::Rectangle;
    frame.draws[0] = textured;
    frame.draws[0].textures[0].enabled2D = false;
    frame.draws[0].textures[0].enabledRectangle = true;
    frame.draws[0].resources[0].rectangle = rectangle;
    for (auto& vertex : frame.draws[0].vertices) {
        vertex.texcoords[0] = {{1, 3, 0, 2}};
    }
    CHECK(session.Render(frame, error));
    CHECK(session.ReadPixels(8, 8, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255);
    session.Shutdown();
    // Presented readback retains drawable-sized letterboxing after swapchain submission.
    auto* window = SDL_CreateWindow("Metal presentation fixture", 32, 16, SDL_WINDOW_HIDDEN);
    CHECK(window);
    CHECK(session.Initialize(window, true, error));
    CHECK(session.Resize(16, 16, 1, error));
    frame.events = {draw};
    frame.draws[0] = Solid(1, 0, 0);
    CHECK(session.Render(frame, error));
    presentationProbe = {};
    presentationProbe.active = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0);
    presentationProbe.active = false;
    std::vector<unsigned char> presented(32 * 16 * 4);
    CHECK(session.ReadPresentedPixels(0, 0, 32, 16, 4, 1, presented.data(), error));
    CHECK(presented[0] == 0 && presented[3] == 255);
    CHECK(presented[16 * 4] == 255 && presented[16 * 4 + 1] == 0);
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.zeroWindowPixels = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0);
    presentationProbe.active = false;
    CHECK(session.ReadPresentedPixels(16, 8, 1, 1, 4, 1, presented.data(), error));
    CHECK(presented[0] == 255 && presented[1] == 0);
    CHECK(SDL_ShowWindow(window));
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.zeroWindowPixels = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0);
    presentationProbe.active = false;
    CHECK(session.ReadPresentedPixels(16, 8, 1, 1, 4, 1, presented.data(), error));
    CHECK(presented[0] == 255 && presented[1] == 0);
    // Stale SDL flags do not stop presentation to a window AppKit shows; a window AppKit cannot
    // show here, such as one covered on this desktop, keeps the wait-free skip.
    CHECK(SDL_SyncWindow(window));
    // AppKit reports a fixture window unoccluded only once its application is active.
    CHECK(SDL_RaiseWindow(window));
    MetalWindowVisibility visibility;
    // The window server reports a newly shown window's occlusion asynchronously.
    constexpr int kOcclusionPolls = 50;
    constexpr Uint32 kOcclusionPollMilliseconds = 20;
    for (int poll = 0; poll < kOcclusionPolls; ++poll) {
        SDL_PumpEvents();
        CHECK(QueryMetalWindowVisibility(window, visibility));
        if (visibility.occlusionVisible) {
            break;
        }
        SDL_Delay(kOcclusionPollMilliseconds);
    }
    CHECK(visibility.visible && !visibility.miniaturized);
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.staleWindowFlags = true;
    CHECK(session.Present(true, true, error));
    presentationProbe.active = false;
    // Occlusion can change after the poll, so compare with the state Present read.
    const auto& presentation = session.LastPresentation();
    CHECK(presentation.sdlNonpresenting && presentation.appKitKnown && presentation.appKitVisible);
    CHECK(!presentation.appKitMiniaturized);
    CHECK(presentation.attempted == presentation.appKitOcclusionVisible);
    CHECK(presentationProbe.swapchainCalls == (presentation.attempted ? 1u : 0u));
    CHECK(presentation.consecutiveDrawableMisses == 0);
    const int defaultDrawableCount = MetalDrawableCount(window);
    CHECK(defaultDrawableCount == 3);
    session.EnableDiagnostics(true);
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.noSwapchainTexture = true;
    CHECK(session.Present(true, true, error));
    CHECK(session.Diagnostics().drawableMisses == 1);
    CHECK(presentationProbe.acquisitions == 0);
    presentationProbe.active = false;
    // Uncapped presentation never waits for a drawable on the render thread: it skips until the
    // helper thread has one ready, then presents it. An unready drawable is not a layer miss.
    presentationProbe = {};
    presentationProbe.active = true;
    constexpr int kPrefetchPresentations = 200;
    constexpr Uint32 kPrefetchPollMilliseconds = 10;
    for (int attempt = 0; attempt < kPrefetchPresentations && presentationProbe.nonblockingAcquisitions == 0;
        ++attempt) {
        CHECK(session.Present(false, true, error));
        if (presentationProbe.nonblockingAcquisitions == 0) {
            SDL_Delay(kPrefetchPollMilliseconds);
        }
    }
    presentationProbe.active = false;
    CHECK(presentationProbe.swapchainCalls == 0);
    CHECK(presentationProbe.nonblockingAcquisitions == 1);
    CHECK(presentationProbe.blits >= 1);
    CHECK(session.Diagnostics().drawableMisses == 1);
    CHECK(session.Diagnostics().drawablesNotReady == presentationProbe.nonblockingCalls - 1);
    CHECK(session.LastPresentation().consecutiveDrawableMisses == 0);
    // Drawables the layer fails to supply to the helper thread are drawable misses, not unready drawables.
    {
        auto* nextDrawable = class_getInstanceMethod(objc_getClass("CAMetalLayer"), sel_registerName("nextDrawable"));
        CHECK(nextDrawable);
        const auto missesBefore = session.Diagnostics().drawableMisses;
        constexpr unsigned kHelperMisses = 3;
        const IMP original = method_setImplementation(nextDrawable, reinterpret_cast<IMP>(&MissingLayerDrawable));
        for (int attempt = 0; attempt < kPrefetchPresentations && missingLayerDrawables < kHelperMisses; ++attempt) {
            CHECK(session.Present(false, true, error));
            SDL_Delay(kPrefetchPollMilliseconds);
        }
        method_setImplementation(nextDrawable, original);
        CHECK(missingLayerDrawables >= kHelperMisses);
        // Present until the helper supplies a drawable again, which also ends its run of misses.
        presentationProbe = {};
        presentationProbe.active = true;
        for (int attempt = 0; attempt < kPrefetchPresentations && presentationProbe.nonblockingAcquisitions == 0;
            ++attempt) {
            CHECK(session.Present(false, true, error));
            if (presentationProbe.nonblockingAcquisitions == 0) {
                SDL_Delay(kPrefetchPollMilliseconds);
            }
        }
        presentationProbe.active = false;
        CHECK(presentationProbe.nonblockingAcquisitions == 1);
        CHECK(session.Diagnostics().drawableMisses - missesBefore == missingLayerDrawables);
        CHECK(session.LastPresentation().consecutiveDrawableMisses == 0);
    }
    // Titled windows keep the default drawable pool while prefetching.
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    CHECK(session.ReadPresentedPixels(0, 0, 32, 16, 4, 1, presented.data(), error));
    CHECK(presented[0] == 0 && presented[3] == 255);
    CHECK(presented[16 * 4] == 255 && presented[16 * 4 + 1] == 0);
    CHECK(SDL_SetWindowBordered(window, false));
    CHECK(SDL_SyncWindow(window));
    CHECK(session.Present(false, true, error));
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    CHECK(SDL_SetWindowBordered(window, true));
    CHECK(SDL_SyncWindow(window));
    CHECK(session.Present(false, true, error));
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    // VSync waits for the layer's next drawable again.
    presentationProbe = {};
    presentationProbe.active = true;
    CHECK(session.Present(true, true, error));
    presentationProbe.active = false;
    CHECK(presentationProbe.swapchainCalls == 1 && presentationProbe.nonblockingCalls == 0);
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    CHECK(session.ReadPresentedPixels(0, 0, 32, 16, 4, 1, presented.data(), error));
    CHECK(presented[0] == 0 && presented[3] == 255);
    CHECK(presented[16 * 4] == 255 && presented[16 * 4 + 1] == 0);
    CHECK(SDL_SetWindowSize(window, 40, 16));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    // Feasible allocation failures happen before acquiring a swapchain image.
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.allocationsUntilFailure = 1;
    CHECK(!session.Present(true, true, error));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    CHECK(presentationProbe.cancellations == 0 && presentationProbe.acquisitions == 0);
    presentationProbe.active = false;
    CHECK(session.Present(true, true, error));
    // A post-acquisition drawable change must retire by submission, preserving the allocation diagnostic.
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.mismatch = true;
    presentationProbe.allocationsUntilFailure = 1;
    CHECK(!session.Present(true, true, error));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    CHECK(presentationProbe.acquisitions == 1);
    // The scene was committed before the drawable wait; the failed presentation commands still submit.
    CHECK(presentationProbe.submissionsBeforeAcquire == 1);
    CHECK(presentationProbe.cancellations == 0 && presentationProbe.submissions == 2);
    presentationProbe.active = false;
    CHECK(session.Present(true, true, error));
    CHECK(session.Finish(error));
    session.Shutdown();
    CHECK(SDL_SetWindowSize(window, kTargetSize, kTargetSize));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    CHECK(session.Initialize(window, true, error));
    CHECK(session.Resize(kTargetSize, kTargetSize, 4, error));
    const auto center = kTargetSize / 2;
    frame.draws[0] = Solid(1, 0, 0);
    CHECK(session.Render(frame, error));
    presentationProbe = {};
    presentationProbe.active = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.acquisitions == 1 && presentationProbe.blits == 1);
    CHECK(presentationProbe.fullOverwrites == 1 && presentationProbe.clears == 0);
    // The GPU renders the scene while the CPU waits for a drawable; only the drawable copy follows.
    CHECK(presentationProbe.submissionsBeforeAcquire == 1 && presentationProbe.submissions == 2);
    presentationProbe.active = false;
    // Reading the next resolved scene must preserve the last presented pixels.
    frame.draws[0] = Solid(0, 1, 0);
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.allocationsUntilFailure = 1;
    CHECK(!session.Render(frame, error, SceneOutput::Resolved));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    presentationProbe.active = false;
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    CHECK(session.ReadPresentedPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    presentationProbe.allocationsUntilFailure = 1;
    presentationProbe.active = true;
    CHECK(session.Render(frame, error, SceneOutput::ResolvedIfAvailable));
    CHECK(error.empty() && presentationProbe.allocationsUntilFailure == 0);
    presentationProbe.active = false;
    // The backdrop must sample the new resolve, even when the first allocation failed.
    constexpr std::uint64_t kBackdropEpoch = 1;
    CseRadarBackdropDraw backdrop{};
    backdrop.size = sizeof(backdrop);
    backdrop.rendererEpoch = kBackdropEpoch;
    backdrop.hud = {kTargetSize, kTargetSize};
    backdrop.extent = kTargetSize;
    backdrop.shape = CSE_RADAR_SHAPE_SQUARE;
    backdrop.darken = 1;
    backdrop.opacity = 1;
    CHECK(session.RadarEffects(kBackdropEpoch).DrawRadarBackdrop(backdrop, frame.draws[0].raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255);
    CHECK(session.ReadPresentedPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0);
    CHECK(session.Present(true, true, error));
    // Resolve in the draw pass. Reusing the original resolve target must
    // preserve the most recent presentation and the new scene's exact pixels.
    session.EnableDiagnostics(true);
    frame.draws[0] = Solid(0, 0, 1);
    CHECK(session.Render(frame, error, SceneOutput::Resolved));
    CHECK(session.ReadPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 255 && rgba[3] == 255);
    CHECK(session.Diagnostics().renderPasses == 1 && session.Diagnostics().sceneResolves == 1);
    CHECK(session.Resize(kTargetSize * 2, kTargetSize, 4, error));
    CHECK(session.ReadPresentedPixels(center, center, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[1] == 255 && rgba[2] == 0);
    session.Shutdown();
    // Matching aspect ratios must cover every drawable pixel even at a non-integral scale.
    constexpr int sceneWidth = 800;
    constexpr int sceneHeight = 600;
    constexpr int drawableWidth = 228;
    constexpr int drawableHeight = 171;
    CHECK(SDL_SetWindowSize(window, drawableWidth, drawableHeight));
    CHECK(SDL_SyncWindow(window));
    CHECK(session.Initialize(window, true, error));
    CHECK(session.Resize(sceneWidth, sceneHeight, 1, error));
    FrameSnapshot solid;
    solid.info = {1, 1, sceneWidth, sceneHeight};
    FrameEvent red;
    red.kind = FrameEventKind::Clear;
    red.clear.mask = kClearColor;
    red.clear.color = {{1, 0, 0, 1}};
    solid.events.push_back(red);
    CHECK(session.Render(solid, error));
    CHECK(session.Present(true, true, error));
    CHECK(session.ReadPresentedPixels(drawableWidth - 1, 0, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0);
    session.Shutdown();
    // An unscaled single-sample scene is copied, not blitted, into the retained presentation,
    // which stays readable while the next scene loads and overwrites the scene color.
    CHECK(session.Initialize(window, true, error));
    CHECK(session.Resize(drawableWidth, drawableHeight, 1, error));
    solid.info = {1, 1, drawableWidth, drawableHeight};
    CHECK(session.Render(solid, error));
    presentationProbe = {};
    presentationProbe.active = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.blits == (presentationProbe.acquisitions ? 1u : 0u));
    presentationProbe.active = false;
    solid.events[0].clear.color = {{0, 0, 1, 1}};
    CHECK(session.Render(solid, error));
    CHECK(session.ReadPresentedPixels(drawableWidth - 1, drawableHeight - 1, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0);
    CHECK(session.ReadPixels(drawableWidth - 1, drawableHeight - 1, 1, 1, 4, 1, rgba.data(), error));
    CHECK(rgba[0] == 0 && rgba[2] == 255);
    session.Shutdown();
    session.Shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "Actual Metal session passed\n";
}
