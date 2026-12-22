#pragma once

#include "../gpu_shader_catalog.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>

namespace cse {
namespace render {

// Embedded code for one entry point. A Metal library holds several entries; DXBC and SPIR-V hold one each.
struct GpuShaderCode {
    const unsigned char* data = nullptr;
    std::size_t size = 0;
};

// Empty when this build has no code for the format or entry. Exposed so tests can compare the formats.
GpuShaderCode ShaderCode(SDL_GPUShaderFormat format, GpuShaderId id);

}
}
