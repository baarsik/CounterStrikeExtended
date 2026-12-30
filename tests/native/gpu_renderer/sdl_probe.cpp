#include "sdl_probe.h"
#include "test_support.h"
#include <algorithm>
#include <limits>
#include <vector>

using namespace cse::render::fixture;

// The textures that the latest pass of this thread attaches. One command buffer has one open pass at a time, and SDL
// does not notice when that pass also reads one of them.
static thread_local std::vector<SDL_GPUTexture*> attachedTextures;

static void CheckUnattached(const SDL_GPUTextureSamplerBinding* bindings, Uint32 count) {
    for (Uint32 index = 0; index < count; ++index) {
        if (std::find(attachedTextures.begin(), attachedTextures.end(), bindings[index].texture) !=
            attachedTextures.end()) {
            Fail("A pass reads a texture that it attaches");
        }
    }
}

static TrackedTexture Describe(const SDL_GPUTextureCreateInfo& info) {
    static unsigned lastNumber = 0;
    TrackedTexture texture;
    texture.number = ++lastNumber;
    texture.bytes = SDL_CalculateGPUTextureFormatSize(info.format, info.width, info.height, info.layer_count_or_depth);
    texture.clear.r = SDL_GetFloatProperty(info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, 0.0f);
    texture.clear.g = SDL_GetFloatProperty(info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT, 0.0f);
    texture.clear.b = SDL_GetFloatProperty(info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT, 0.0f);
    texture.clear.a = SDL_GetFloatProperty(info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT, 0.0f);
    return texture;
}

static void CheckClear(const SDL_GPUColorTargetInfo& target) {
    const auto texture = trackedTextures.find(target.texture);
    if (texture == trackedTextures.end() || target.load_op != SDL_GPU_LOADOP_CLEAR) {
        return;
    }
    const SDL_FColor& named = texture->second.clear;
    const SDL_FColor& used = target.clear_color;
    if (named.r != used.r || named.g != used.g || named.b != used.b || named.a != used.a) {
        Fail("A pass clears a texture to another color than the one named at its creation");
    }
}

extern "C" SDL_GPURenderPass* SDL_BeginGPURenderPass(SDL_GPUCommandBuffer* command,
    const SDL_GPUColorTargetInfo* colors, Uint32 count, const SDL_GPUDepthStencilTargetInfo* depth) {
    attachedTextures.clear();
    for (Uint32 index = 0; index < count; ++index) {
        attachedTextures.push_back(colors[index].texture);
        if (colors[index].resolve_texture) {
            attachedTextures.push_back(colors[index].resolve_texture);
        }
        if (trackTextures) {
            CheckClear(colors[index]);
        }
    }
    if (depth) {
        attachedTextures.push_back(depth->texture);
    }
    if (countDepthAttachments && depth) {
        ++depthAttachments;
    }
    // A backend that owns its copies draws them in a color-only pass. The pass that resolves a scene has a resolve
    // target, so it is not counted.
    if (presentationProbe.active && TestTraits().ownsBlit && count == 1 && !depth && !colors[0].resolve_texture) {
        ++presentationProbe.blits;
        presentationProbe.clears += colors[0].load_op == SDL_GPU_LOADOP_CLEAR;
        presentationProbe.fullOverwrites += colors[0].load_op == SDL_GPU_LOADOP_DONT_CARE;
    }
    std::vector<SDL_GPUColorTargetInfo> poisoned;
    if (poisonUndefinedColor) {
        constexpr float kNotANumber = std::numeric_limits<float>::quiet_NaN();
        poisoned.assign(colors, colors + count);
        for (auto& target : poisoned) {
            if (target.load_op == SDL_GPU_LOADOP_DONT_CARE) {
                target.load_op = SDL_GPU_LOADOP_CLEAR;
                target.clear_color = {kNotANumber, kNotANumber, kNotANumber, kNotANumber};
            }
        }
        colors = poisoned.data();
    }
    return Original<decltype(&SDL_BeginGPURenderPass)>("SDL_BeginGPURenderPass")(command, colors, count, depth);
}

extern "C" void SDL_BindGPUGraphicsPipeline(SDL_GPURenderPass* pass, SDL_GPUGraphicsPipeline* pipeline) {
    ++sceneBindings.pipelines;
    Original<decltype(&SDL_BindGPUGraphicsPipeline)>("SDL_BindGPUGraphicsPipeline")(pass, pipeline);
}

extern "C" void SDL_BindGPUFragmentSamplers(SDL_GPURenderPass* pass, Uint32 slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 count) {
    CheckUnattached(bindings, count);
    ++sceneBindings.samplers;
    sceneBindings.singleSamplerBinds += count == 1;
    Original<decltype(&SDL_BindGPUFragmentSamplers)>("SDL_BindGPUFragmentSamplers")(pass, slot, bindings, count);
}

extern "C" void SDL_BindGPUVertexSamplers(SDL_GPURenderPass* pass, Uint32 slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 count) {
    CheckUnattached(bindings, count);
    ++vertexSamplerBinds;
    Original<decltype(&SDL_BindGPUVertexSamplers)>("SDL_BindGPUVertexSamplers")(pass, slot, bindings, count);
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
    auto created = *info;
    if (created.usage & SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET) {
        createdDepthUsage = created.usage;
        if (stripDepthSampling) {
            created.usage &= ~SDL_GPU_TEXTUREUSAGE_SAMPLER;
        }
    }
    SDL_GPUTexture* texture = Original<decltype(&SDL_CreateGPUTexture)>("SDL_CreateGPUTexture")(device, &created);
    if (trackTextures && texture) {
        trackedTextures[texture] = Describe(created);
    }
    return texture;
}

extern "C" void SDL_ReleaseGPUTexture(SDL_GPUDevice* device, SDL_GPUTexture* texture) {
    if (trackTextures) {
        trackedTextures.erase(texture);
    }
    Original<decltype(&SDL_ReleaseGPUTexture)>("SDL_ReleaseGPUTexture")(device, texture);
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

extern "C" SDL_GPUShader* SDL_CreateGPUShader(SDL_GPUDevice* device, const SDL_GPUShaderCreateInfo* info) {
    if (shadersUntilFailure > 0 && --shadersUntilFailure == 0) {
        SDL_SetError("fixture shader failure");
        return nullptr;
    }
    ++createdShaders;
    return Original<decltype(&SDL_CreateGPUShader)>("SDL_CreateGPUShader")(device, info);
}

extern "C" SDL_GPUGraphicsPipeline* SDL_CreateGPUGraphicsPipeline(SDL_GPUDevice* device,
    const SDL_GPUGraphicsPipelineCreateInfo* info) {
    if (pipelinesUntilFailure > 0 && --pipelinesUntilFailure == 0) {
        SDL_SetError("fixture pipeline failure");
        return nullptr;
    }
    return Original<decltype(&SDL_CreateGPUGraphicsPipeline)>("SDL_CreateGPUGraphicsPipeline")(device, info);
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
    if (presentationProbe.active && presentationProbe.prefetchNotReady) {
        ++presentationProbe.nonblockingCalls;
        *texture = nullptr;
        return true;
    }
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

extern "C" SDL_GPUFence* SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer* command) {
    if (presentationProbe.active) {
        ++presentationProbe.submissions;
    }
    return Original<decltype(&SDL_SubmitGPUCommandBufferAndAcquireFence)>(
        "SDL_SubmitGPUCommandBufferAndAcquireFence")(command);
}
