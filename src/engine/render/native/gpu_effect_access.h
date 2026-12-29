#pragma once
#include <SDL3/SDL_gpu.h>

namespace cse {
namespace render {
// Borrowed for a single rendering-thread operation; never retain across Resize or Shutdown. Resolving the scene, as
// Render and ResolveScene do, may exchange the color texture, so fetch it again afterwards. The depth stays.
struct GpuEffectAccess {
    SDL_GPUDevice* device = nullptr;
    SDL_GPUTexture* color = nullptr;
    SDL_GPUTexture* multisample = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    // The scene's depth: D32_FLOAT with as many samples as the scene's color. A fragment shader reads it per sample
    // with Load, in a GpuEffectPass that does not attach it. Null for a private target, and where SupportsDepthReads
    // says no.
    SDL_GPUTexture* depth = nullptr;
};
}
}
