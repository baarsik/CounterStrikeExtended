// Backend policy that needs no GPU device: traits, sampler and depth-bias rules, and upload row layouts, and the rule
// that decides how strictly the OpenGL parity fixtures compare.
#include "gl_parity.h"
#include "gpu_device.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace cse::render;

namespace {
constexpr std::size_t kPixelBytes = 4;
constexpr std::array<Backend, 3> kGpuBackends{{Backend::Metal, Backend::Direct3D12, Backend::Vulkan}};

void Check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL policy: " << message << '\n';
        std::exit(1);
    }
}

void Traits() {
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto backend = static_cast<Backend>(index);
        Check(GpuTraits(backend).backend == backend, std::string("traits are indexed by backend: ") +
            BackendName(backend));
    }
    Check(std::strcmp(GpuTraits(Backend::Metal).driver, "metal") == 0, "Metal driver name");
    Check(std::strcmp(GpuTraits(Backend::Direct3D12).driver, "direct3d12") == 0, "Direct3D 12 driver name");
    Check(std::strcmp(GpuTraits(Backend::Vulkan).driver, "vulkan") == 0, "Vulkan driver name");
    Check(GpuTraits(Backend::Metal).shaderFormat == SDL_GPU_SHADERFORMAT_METALLIB, "Metal shader format");
    Check(GpuTraits(Backend::Direct3D12).shaderFormat == SDL_GPU_SHADERFORMAT_DXBC, "Direct3D 12 shader format");
    Check(GpuTraits(Backend::Vulkan).shaderFormat == SDL_GPU_SHADERFORMAT_SPIRV, "Vulkan shader format");
    Check(!GpuTraits(Backend::Metal).ownsBlit && GpuTraits(Backend::Direct3D12).ownsBlit, "blit ownership");
    std::string error;
    Check(!CreateGpuDevice(Backend::OpenGL, {}, error) && !error.empty(), "OpenGL has no GPU device");
}

void Uploads() {
    for (const auto backend : {Backend::Metal, Backend::Vulkan}) {
        for (const std::uint32_t width : {1u, 3u, 63u, 64u, 65u, 1000u}) {
            const auto layout = PlanUpload(GpuTraits(backend), width, 7);
            Check(layout.rowBytes == width * kPixelBytes && layout.pixelsPerRow == width &&
                layout.bytes == width * kPixelBytes * 7, "tight upload rows");
        }
    }
    struct Case {
        std::uint32_t width;
        std::uint32_t rowBytes;
    };
    for (const auto& expected : {Case{1, 256}, Case{63, 256}, Case{64, 256}, Case{65, 512}, Case{128, 512},
        Case{16384, 65536}}) {
        const auto layout = PlanUpload(GpuTraits(Backend::Direct3D12), expected.width, 3);
        Check(layout.rowBytes == expected.rowBytes && layout.pixelsPerRow == expected.rowBytes / kPixelBytes &&
            layout.bytes == std::size_t{expected.rowBytes} * 3, "Direct3D 12 upload rows");
    }
}

void Rows() {
    constexpr std::uint32_t kSourceWidth = 80;
    constexpr std::uint32_t kSourceHeight = 9;
    constexpr std::uint8_t kGuard = 0xA5;
    std::vector<std::uint8_t> source(kSourceWidth * kSourceHeight * kPixelBytes);
    for (std::size_t index = 0; index < source.size(); ++index) {
        source[index] = static_cast<std::uint8_t>(index * 31 + index / 256);
    }
    struct Region {
        std::uint32_t x;
        std::uint32_t y;
        std::uint32_t width;
        std::uint32_t height;
    };
    for (const auto backend : kGpuBackends) {
        for (const auto& region : {Region{0, 0, kSourceWidth, kSourceHeight}, Region{5, 2, 3, 4},
            Region{7, 1, 70, 8}, Region{79, 8, 1, 1}, Region{0, 3, kSourceWidth, 2}}) {
            const auto layout = PlanUpload(GpuTraits(backend), region.width, region.height);
            std::vector<std::uint8_t> output(layout.bytes + kPixelBytes, kGuard);
            const auto* first = source.data() + (region.y * kSourceWidth + region.x) * kPixelBytes;
            CopyUploadRows(layout, first, kSourceWidth * kPixelBytes, region.width, region.height, output.data());
            for (std::uint32_t row = 0; row < region.height; ++row) {
                const auto* copied = output.data() + std::size_t{row} * layout.rowBytes;
                Check(std::memcmp(copied, first + std::size_t{row} * kSourceWidth * kPixelBytes,
                    region.width * kPixelBytes) == 0, std::string("copied row, ") + BackendName(backend));
                Check(std::all_of(copied + region.width * kPixelBytes, copied + layout.rowBytes,
                    [](std::uint8_t value) {
                        return value == kGuard;
                    }), "row padding is not written");
            }
            Check(std::all_of(output.begin() + static_cast<std::ptrdiff_t>(layout.bytes), output.end(),
                [](std::uint8_t value) {
                    return value == kGuard;
                }), "copy stays inside the planned bytes");
        }
    }
}

void CheckRestrictedSampler(const GpuBackendTraits& traits, unsigned levels,
    const SDL_GPUSamplerCreateInfo& original) {
    auto sampler = original;
    NormalizeSampler(traits, levels, sampler);
    Check(sampler.min_filter == original.min_filter && sampler.mag_filter == original.mag_filter,
        "texel filters are kept");
    Check(sampler.mipmap_mode == original.mipmap_mode || levels == 1, "mipmap filter is kept");
    const bool linear = original.min_filter == SDL_GPU_FILTER_LINEAR &&
        original.mag_filter == SDL_GPU_FILTER_LINEAR &&
        (original.mipmap_mode == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR || levels == 1);
    Check(sampler.enable_anisotropy == linear, "anisotropy is used only with linear filters");
    Check(!linear || (sampler.mipmap_mode == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR &&
        sampler.max_anisotropy == original.max_anisotropy), "anisotropic filter is fully linear");
    auto plain = original;
    plain.enable_anisotropy = false;
    sampler = plain;
    NormalizeSampler(traits, levels, sampler);
    Check(std::memcmp(&sampler, &plain, sizeof(sampler)) == 0, "isotropic sampler is unchanged");
}

void Samplers() {
    constexpr float kAnisotropy = 16;
    constexpr std::array<SDL_GPUFilter, 2> kFilters{{SDL_GPU_FILTER_NEAREST, SDL_GPU_FILTER_LINEAR}};
    constexpr std::array<SDL_GPUSamplerMipmapMode, 2> kMipmaps{{SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
        SDL_GPU_SAMPLERMIPMAPMODE_LINEAR}};
    for (const auto minification : kFilters) {
        for (const auto magnification : kFilters) {
            for (const auto mipmap : kMipmaps) {
                for (const unsigned levels : {1u, 5u}) {
                    SDL_GPUSamplerCreateInfo original{};
                    original.min_filter = minification;
                    original.mag_filter = magnification;
                    original.mipmap_mode = mipmap;
                    original.enable_anisotropy = true;
                    original.max_anisotropy = kAnisotropy;
                    auto sampler = original;
                    NormalizeSampler(GpuTraits(Backend::Metal), levels, sampler);
                    Check(std::memcmp(&sampler, &original, sizeof(sampler)) == 0, "Metal sampler is unchanged");
                    for (const auto backend : {Backend::Direct3D12, Backend::Vulkan}) {
                        CheckRestrictedSampler(GpuTraits(backend), levels, original);
                    }
                }
            }
        }
    }
}

void DepthBias() {
    for (const float constant : {-4.0f, -0.25f, 0.0f, 0.25f, 4.0f}) {
        Check(AdjustDepthBias(GpuTraits(Backend::Metal), constant) == constant &&
            AdjustDepthBias(GpuTraits(Backend::Vulkan), constant) == constant, "floating-point bias is unchanged");
    }
    struct Case {
        float requested;
        float used;
    };
    for (const auto& expected : {Case{0, 0}, Case{4, 4}, Case{-4, -4}, Case{0.001f, 1}, Case{-0.001f, -1},
        Case{1.25f, 2}, Case{-1.25f, -2}}) {
        Check(AdjustDepthBias(GpuTraits(Backend::Direct3D12), expected.requested) == expected.used,
            "integer bias rounds away from zero");
    }
}

void ParityOracles() {
    using fixture::SameGpu;
    Check(SameGpu("Apple M5 Max", "Apple M5 Max"), "same name");
    Check(SameGpu("NVIDIA GeForce RTX 3080/PCIe/SSE2", "NVIDIA GeForce RTX 3080"), "bus suffix");
    Check(SameGpu("D3D12 (Microsoft Basic Render Driver)", "Microsoft Basic Render Driver"), "OpenGL on Direct3D 12");
    Check(!SameGpu("NVIDIA GeForce RTX 3080 Ti/PCIe/SSE2", "NVIDIA GeForce RTX 3080"), "longer model name");
    Check(!SameGpu("Intel(R) UHD Graphics 770", "NVIDIA GeForce RTX 3080"), "two GPUs in one computer");
    Check(!SameGpu("Apple M5 Max", "SwiftShader Device (LLVM 10.0.0)"), "software driver");
    Check(!SameGpu("Apple M5 Max", ""), "unnamed device");
}
}

int main() {
    Traits();
    Uploads();
    Rows();
    Samplers();
    DepthBias();
    ParityOracles();
    std::cout << "GPU backend policy passed\n";
}
