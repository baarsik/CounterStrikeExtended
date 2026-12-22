#pragma once

#include "gpu_device.h"
#include <SDL3/SDL_gpu.h>
#include <map>
#include <string>

namespace cse {
namespace render {

// Scaled color copies. All renderer code uses this instead of SDL_BlitGPUTexture, whose Direct3D 12 shaders
// need Shader Model 6 and draw nothing, without an error, on devices that lack it.
class GpuBlit {
public:
    GpuBlit() = default;
    ~GpuBlit();
    GpuBlit(const GpuBlit&) = delete;
    GpuBlit& operator=(const GpuBlit&) = delete;

    // forceOwned selects this class's pipeline on drivers that could use SDL's, so tests can compare them.
    bool Initialize(SDL_GPUDevice* device, const GpuBackendTraits& traits, std::string& error,
        bool forceOwned = false);
    // Supports two-dimensional, single-sample sources with one layer, without flips or cycling.
    // The source dimensions are the whole texture's, which SDL_GPUBlitInfo does not carry.
    // destinationFormat is the format of info.destination.texture.
    bool Blit(SDL_GPUCommandBuffer* command, const SDL_GPUBlitInfo& info, unsigned sourceWidth,
        unsigned sourceHeight, SDL_GPUTextureFormat destinationFormat, std::string& error);
    void Shutdown();

private:
    SDL_GPUGraphicsPipeline* Pipeline(SDL_GPUTextureFormat format);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUShaderFormat shaderFormat_ = SDL_GPU_SHADERFORMAT_INVALID;
    bool owned_ = false;
    SDL_GPUShader* vertex_ = nullptr;
    SDL_GPUShader* fragment_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    std::map<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*> pipelines_;
};

}
}
