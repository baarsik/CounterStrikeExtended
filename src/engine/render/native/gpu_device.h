#pragma once

#include "../backend_selection.h"
#include "legacy_texture.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace cse {
namespace render {

// Where SDL_GPU drivers differ in ways callers must handle. Metal keeps the values it was qualified with.
struct GpuBackendTraits {
    Backend backend;
    // SDL's driver name, for example "direct3d12".
    const char* driver;
    SDL_GPUShaderFormat shaderFormat;
    // Direct3D 12 copies rows at a fixed alignment; other pitches make SDL allocate a temporary buffer per upload.
    std::uint32_t uploadRowAlignment;
    // Direct3D 12 commits at least this much memory for every buffer.
    std::size_t minimumStreamBytes;
    // Direct3D 12 takes an integer constant depth bias.
    bool integerDepthBias;
    // Direct3D 12 has no anisotropic filter with point sampling in any dimension. Vulkan leaves that combination to
    // the driver, and some drivers then blend texels that a nearest filter must keep apart.
    bool restrictsAnisotropy;
    // SDL's own Direct3D 12 blit needs Shader Model 6, which this renderer does not require.
    bool ownsBlit;
    // Vulkan promises a readable depth texture only with one and four samples, and SDL does not ask the driver about
    // the other counts.
    bool limitsDepthReads;
};

const GpuBackendTraits& GpuTraits(Backend backend);

struct GpuDeviceOptions {
    bool debug = false;
    // Accept a CPU implementation. Tests and explicit launch flags set this.
    bool allowSoftware = false;
};

// Returns null and a reason when the backend cannot create a device this renderer can use.
SDL_GPUDevice* CreateGpuDevice(Backend backend, const GpuDeviceOptions& options, std::string& error);

// Whether a shader can read a depth target of this renderer with that many samples.
bool SupportsDepthReads(SDL_GPUDevice* device, const GpuBackendTraits& traits, SDL_GPUSampleCount samples);

// The format of a GPU texture that holds an image from PrepareSceneTexture.
SDL_GPUTextureFormat SampledFormat(InternalFormat internal);

// Rewrites a sampler only where the backend cannot represent it, without changing the texels it selects.
void NormalizeSampler(const GpuBackendTraits& traits, unsigned levels, SDL_GPUSamplerCreateInfo& info);

// The constant depth bias to use for both the pipeline and its cache key.
float AdjustDepthBias(const GpuBackendTraits& traits, float constant);

struct UploadLayout {
    std::uint32_t rowBytes = 0;
    std::uint32_t pixelsPerRow = 0;
    std::size_t bytes = 0;
};

// Row layout for an upload of the given size with four bytes per texel, as every SampledFormat has.
UploadLayout PlanUpload(const GpuBackendTraits& traits, std::uint32_t width, std::uint32_t height);
// Copies tightly packed rows from a larger image into the planned layout.
void CopyUploadRows(const UploadLayout& layout, const std::uint8_t* source, std::size_t sourceRowBytes,
    std::uint32_t width, std::uint32_t height, std::uint8_t* destination);

}
}
