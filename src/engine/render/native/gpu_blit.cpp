#include "gpu_blit.h"
#include "gpu_shader_catalog.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_surface.h>

namespace cse {
namespace render {
namespace {

// The source rectangle in normalized texture coordinates, as BlitFragment declares it.
struct BlitUniforms {
    float left;
    float top;
    float width;
    float height;
};
static_assert(sizeof(BlitUniforms) == 16, "Blit shader uniform layout");

constexpr Uint32 kFullscreenTriangleVertices = 3;

SDL_GPUSampler* CreateBlitSampler(SDL_GPUDevice* device, SDL_GPUFilter filter) {
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    return SDL_CreateGPUSampler(device, &info);
}

bool SupportedBlit(const SDL_GPUBlitInfo& info, unsigned sourceWidth, unsigned sourceHeight) {
    const auto& source = info.source;
    const auto& destination = info.destination;
    return source.texture && destination.texture && source.w && source.h && destination.w && destination.h &&
        source.x <= sourceWidth && source.w <= sourceWidth - source.x &&
        source.y <= sourceHeight && source.h <= sourceHeight - source.y &&
        source.mip_level == 0 && source.layer_or_depth_plane == 0 && destination.mip_level == 0 &&
        destination.layer_or_depth_plane == 0 && info.flip_mode == SDL_FLIP_NONE && !info.cycle;
}

}

GpuBlit::~GpuBlit() {
    Shutdown();
}

bool GpuBlit::Initialize(SDL_GPUDevice* device, const GpuBackendTraits& traits, std::string& error,
    bool forceOwned) {
    Shutdown();
    if (!device) {
        error = "GPU blit needs a device";
        return false;
    }
    device_ = device;
    shaderFormat_ = traits.shaderFormat;
    owned_ = traits.ownsBlit || forceOwned;
    if (owned_) {
        vertex_ = CreateGpuShader(device_, shaderFormat_, GpuShaderId::BlitVertex);
        fragment_ = vertex_ ? CreateGpuShader(device_, shaderFormat_, GpuShaderId::BlitFragment) : nullptr;
        nearest_ = fragment_ ? CreateBlitSampler(device_, SDL_GPU_FILTER_NEAREST) : nullptr;
        linear_ = nearest_ ? CreateBlitSampler(device_, SDL_GPU_FILTER_LINEAR) : nullptr;
        if (!linear_) {
            error = std::string("Create GPU blit resources: ") + SDL_GetError();
            Shutdown();
            return false;
        }
    }
    error.clear();
    return true;
}

bool GpuBlit::Blit(SDL_GPUCommandBuffer* command, const SDL_GPUBlitInfo& info, unsigned sourceWidth,
    unsigned sourceHeight, SDL_GPUTextureFormat destinationFormat, std::string& error) {
    if (!device_ || !command || !SupportedBlit(info, sourceWidth, sourceHeight)) {
        error = "Invalid or unsupported GPU blit";
        return false;
    }
    if (!owned_) {
        SDL_BlitGPUTexture(command, &info);
        return true;
    }
    auto* pipeline = Pipeline(destinationFormat);
    if (!pipeline) {
        error = std::string("Create GPU blit pipeline: ") + SDL_GetError();
        return false;
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = info.destination.texture;
    target.load_op = info.load_op;
    target.clear_color = info.clear_color;
    target.store_op = SDL_GPU_STOREOP_STORE;
    auto* pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    if (!pass) {
        error = std::string("Begin GPU blit: ") + SDL_GetError();
        return false;
    }
    const auto& destination = info.destination;
    SDL_GPUViewport viewport{};
    viewport.x = static_cast<float>(destination.x);
    viewport.y = static_cast<float>(destination.y);
    viewport.w = static_cast<float>(destination.w);
    viewport.h = static_cast<float>(destination.h);
    viewport.max_depth = 1;
    SDL_SetGPUViewport(pass, &viewport);
    // The triangle extends past the viewport; a letterboxed copy must leave the cleared bars alone.
    const SDL_Rect scissor{static_cast<int>(destination.x), static_cast<int>(destination.y),
        static_cast<int>(destination.w), static_cast<int>(destination.h)};
    SDL_SetGPUScissor(pass, &scissor);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    const SDL_GPUTextureSamplerBinding source{info.source.texture,
        info.filter == SDL_GPU_FILTER_NEAREST ? nearest_ : linear_};
    SDL_BindGPUFragmentSamplers(pass, 0, &source, 1);
    const auto textureWidth = static_cast<float>(sourceWidth);
    const auto textureHeight = static_cast<float>(sourceHeight);
    const BlitUniforms uniforms{static_cast<float>(info.source.x) / textureWidth,
        static_cast<float>(info.source.y) / textureHeight, static_cast<float>(info.source.w) / textureWidth,
        static_cast<float>(info.source.h) / textureHeight};
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUPrimitives(pass, kFullscreenTriangleVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    return true;
}

void GpuBlit::Shutdown() {
    if (!device_) {
        return;
    }
    for (const auto& pipeline : pipelines_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline.second);
    }
    pipelines_.clear();
    if (nearest_) {
        SDL_ReleaseGPUSampler(device_, nearest_);
    }
    if (linear_) {
        SDL_ReleaseGPUSampler(device_, linear_);
    }
    if (vertex_) {
        SDL_ReleaseGPUShader(device_, vertex_);
    }
    if (fragment_) {
        SDL_ReleaseGPUShader(device_, fragment_);
    }
    nearest_ = nullptr;
    linear_ = nullptr;
    vertex_ = nullptr;
    fragment_ = nullptr;
    owned_ = false;
    shaderFormat_ = SDL_GPU_SHADERFORMAT_INVALID;
    device_ = nullptr;
}

SDL_GPUGraphicsPipeline* GpuBlit::Pipeline(SDL_GPUTextureFormat format) {
    const auto found = pipelines_.find(format);
    if (found != pipelines_.end()) {
        return found->second;
    }
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertex_;
    info.fragment_shader = fragment_;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.enable_depth_clip = true;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    auto* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
    if (pipeline) {
        pipelines_.emplace(format, pipeline);
    }
    return pipeline;
}

}
}
