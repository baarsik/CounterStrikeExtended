#include "gpu_device.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_properties.h>
#include <array>
#include <cmath>
#include <cstring>

namespace cse {
namespace render {
namespace {

constexpr std::uint32_t kRgbaBytes = 4;
constexpr std::uint32_t kTightRows = 1;
// D3D12_TEXTURE_DATA_PITCH_ALIGNMENT.
constexpr std::uint32_t kDirect3D12RowAlignment = 256;
constexpr std::size_t kDefaultStreamBytes = 4096;
// D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT, the size of the smallest committed buffer.
constexpr std::size_t kDirect3D12StreamBytes = 65536;
// The CPU rasterizer that Windows offers when no graphics driver is installed. SDL exposes only the adapter's name.
constexpr const char* kWindowsSoftwareAdapter = "Microsoft Basic Render Driver";

// Indexed by Backend.
constexpr std::array<GpuBackendTraits, kBackendCount> kTraits{{
    {Backend::OpenGL, "", SDL_GPU_SHADERFORMAT_INVALID, kTightRows, kDefaultStreamBytes, false, false, false,
        false},
    {Backend::Metal, "metal", SDL_GPU_SHADERFORMAT_METALLIB, kTightRows, kDefaultStreamBytes, false, false, false,
        false},
    {Backend::Direct3D12, "direct3d12", SDL_GPU_SHADERFORMAT_DXBC, kDirect3D12RowAlignment, kDirect3D12StreamBytes,
        true, true, true, false},
    // Vulkan leaves anisotropic filtering with nearest filters to the driver, and some then blend neighboring texels.
    {Backend::Vulkan, "vulkan", SDL_GPU_SHADERFORMAT_SPIRV, kTightRows, kDefaultStreamBytes, false, true, false,
        true},
}};

const char* ShaderFormatProperty(SDL_GPUShaderFormat format) {
    switch (format) {
    case SDL_GPU_SHADERFORMAT_METALLIB:
        return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_METALLIB_BOOLEAN;
    case SDL_GPU_SHADERFORMAT_DXBC:
        return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN;
    default:
        return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN;
    }
}

// SDL's text for an unusable driver names its hint, which the player never set.
std::string CreationFailure(const char* reason) {
    constexpr const char* kUnsupportedDriver = "SDL_HINT_GPU_DRIVER";
    if (!*reason || std::strncmp(reason, kUnsupportedDriver, std::strlen(kUnsupportedDriver)) == 0) {
        return "no installed graphics driver supports it";
    }
    return reason;
}

}

const GpuBackendTraits& GpuTraits(Backend backend) {
    return kTraits.at(static_cast<std::size_t>(backend));
}

SDL_GPUDevice* CreateGpuDevice(Backend backend, const GpuDeviceOptions& options, std::string& error) {
    const auto& traits = GpuTraits(backend);
    const std::string label = BackendLabel(backend);
    if (traits.shaderFormat == SDL_GPU_SHADERFORMAT_INVALID) {
        error = label + " does not use a GPU device";
        return nullptr;
    }
    const SDL_PropertiesID properties = SDL_CreateProperties();
    if (!properties) {
        error = label + " device properties: " + SDL_GetError();
        return nullptr;
    }
    // SDL prefers its hint, which SDL_GPU_DRIVER in the environment also sets, to the requested name. An earlier
    // attempt in this process may have left another driver there.
    SDL_SetHintWithPriority(SDL_HINT_GPU_DRIVER, traits.driver, SDL_HINT_OVERRIDE);
    SDL_SetStringProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, traits.driver);
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, options.debug);
    SDL_SetBooleanProperty(properties, ShaderFormatProperty(traits.shaderFormat), true);
    // SDL asks for this only if a shader uses more than eight storage resources, and none here uses any, so older
    // Direct3D 12 hardware qualifies. Samplers do not count for it: SDL allows 16 for each stage, and soft smoke in
    // fog uses the most here, eleven. SDL allows four uniform buffers for each stage; the shaders for fog use the most
    // here, three. Each backend ignores the other backends' properties.
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN, true);
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN,
        !options.allowSoftware);
    SDL_ClearError();
    SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(properties);
    if (!device) {
        error = "Create " + label + " device: " + CreationFailure(SDL_GetError());
        SDL_DestroyProperties(properties);
        return nullptr;
    }
    SDL_DestroyProperties(properties);
    const auto reject = [device, &error](const std::string& reason) -> SDL_GPUDevice* {
        error = reason;
        SDL_DestroyGPUDevice(device);
        return nullptr;
    };
    const char* driver = SDL_GetGPUDeviceDriver(device);
    if (!driver || std::strcmp(driver, traits.driver) != 0) {
        return reject("SDL selected the " + std::string(driver ? driver : "unknown") + " driver instead of " + label);
    }
    const char* name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    if (!options.allowSoftware && std::strcmp(name, kWindowsSoftwareAdapter) == 0) {
        return reject(label + " has only the software adapter " + kWindowsSoftwareAdapter);
    }
    // SDL guarantees D32_FLOAT or D24_UNORM, not both. Every depth target and pipeline here uses the former.
    if (!SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        return reject(label + " device " + name + " has no 32-bit floating-point depth buffer");
    }
    error.clear();
    return device;
}

bool SupportsDepthReads(SDL_GPUDevice* device, const GpuBackendTraits& traits, SDL_GPUSampleCount samples) {
    if (traits.limitsDepthReads && samples != SDL_GPU_SAMPLECOUNT_1 && samples != SDL_GPU_SAMPLECOUNT_4) {
        return false;
    }
    return SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

SDL_GPUTextureFormat SampledFormat(InternalFormat internal) {
    return internal == InternalFormat::RGB10A2 ? SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM :
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

void NormalizeSampler(const GpuBackendTraits& traits, unsigned levels, SDL_GPUSamplerCreateInfo& info) {
    if (!traits.restrictsAnisotropy || !info.enable_anisotropy) {
        return;
    }
    if (info.min_filter == SDL_GPU_FILTER_LINEAR && info.mag_filter == SDL_GPU_FILTER_LINEAR) {
        if (levels <= 1) {
            // Both mip filters read only level zero.
            info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        }
        if (info.mipmap_mode == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR) {
            return;
        }
    }
    info.enable_anisotropy = false;
    info.max_anisotropy = 1;
}

float AdjustDepthBias(const GpuBackendTraits& traits, float constant) {
    if (!traits.integerDepthBias) {
        return constant;
    }
    // Rounding to nearest would turn a small bias into none and make decals flicker.
    return constant < 0 ? std::floor(constant) : std::ceil(constant);
}

UploadLayout PlanUpload(const GpuBackendTraits& traits, std::uint32_t width, std::uint32_t height) {
    const std::uint32_t alignment = traits.uploadRowAlignment;
    UploadLayout layout;
    layout.rowBytes = (width * kRgbaBytes + alignment - 1) / alignment * alignment;
    layout.pixelsPerRow = layout.rowBytes / kRgbaBytes;
    layout.bytes = static_cast<std::size_t>(layout.rowBytes) * height;
    return layout;
}

void CopyUploadRows(const UploadLayout& layout, const std::uint8_t* source, std::size_t sourceRowBytes,
    std::uint32_t width, std::uint32_t height, std::uint8_t* destination) {
    const std::size_t copiedBytes = static_cast<std::size_t>(width) * kRgbaBytes;
    if (copiedBytes == sourceRowBytes && copiedBytes == layout.rowBytes) {
        std::memcpy(destination, source, copiedBytes * height);
        return;
    }
    for (std::uint32_t row = 0; row < height; ++row) {
        std::memcpy(destination + static_cast<std::size_t>(row) * layout.rowBytes,
            source + row * sourceRowBytes, copiedBytes);
    }
}

}
}
