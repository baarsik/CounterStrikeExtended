#pragma once

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

namespace cse {
namespace render {

// A pass that an effect draws into its own attachments. A shader must not read a texture that the same pass attaches.
// Neither SDL nor Metal's validation nor the Direct3D 12 debug layer reports that, so this class refuses it. Effects
// that read the scene's depth draw through it.
class GpuEffectPass {
public:
    GpuEffectPass() = default;
    ~GpuEffectPass() {
        End();
    }
    GpuEffectPass(const GpuEffectPass&) = delete;
    GpuEffectPass& operator=(const GpuEffectPass&) = delete;

    // Ends the previous pass. The caller ends every other pass of the command buffer first.
    bool Begin(SDL_GPUCommandBuffer* command, const SDL_GPUColorTargetInfo* colors, Uint32 colorCount,
        const SDL_GPUDepthStencilTargetInfo* depth, std::string& error) {
        End();
        if (colorCount > kMaximumColorTargets) {
            error = "GPU effect pass has too many color targets";
            return false;
        }
        for (Uint32 index = 0; index < colorCount; ++index) {
            Attach(colors[index].texture);
            Attach(colors[index].resolve_texture);
        }
        if (depth) {
            Attach(depth->texture);
        }
        pass_ = SDL_BeginGPURenderPass(command, colors, colorCount, depth);
        if (!pass_) {
            error = std::string("Begin GPU effect pass: ") + SDL_GetError();
            End();
            return false;
        }
        return true;
    }

    // Binds nothing if one of the textures is attached. Another level or layer of an attached texture counts too,
    // because a sampler binding covers the whole texture.
    bool BindFragmentTextures(Uint32 firstSlot, const SDL_GPUTextureSamplerBinding* bindings, Uint32 count,
        std::string& error) {
        if (!pass_) {
            error = "GPU effect textures need an open pass";
            return false;
        }
        const auto attachedEnd = attached_.begin() + static_cast<std::ptrdiff_t>(attachedCount_);
        for (Uint32 index = 0; index < count; ++index) {
            if (std::find(attached_.begin(), attachedEnd, bindings[index].texture) != attachedEnd) {
                error = "GPU effect would read a texture that its own pass attaches";
                return false;
            }
        }
        SDL_BindGPUFragmentSamplers(pass_, firstSlot, bindings, count);
        return true;
    }

    // For the pipeline, viewport, scissor and draws; textures go through BindFragmentTextures.
    SDL_GPURenderPass* Handle() const {
        return pass_;
    }

    void End() {
        if (pass_) {
            SDL_EndGPURenderPass(pass_);
            pass_ = nullptr;
        }
        attachedCount_ = 0;
    }

private:
    // SDL's limit, which its public headers do not name.
    static constexpr std::size_t kMaximumColorTargets = 8;
    // Each color target can have a resolve target, and there is one depth target.
    static constexpr std::size_t kMaximumAttachments = 2 * kMaximumColorTargets + 1;

    void Attach(SDL_GPUTexture* texture) {
        if (texture) {
            attached_[attachedCount_++] = texture;
        }
    }

    SDL_GPURenderPass* pass_ = nullptr;
    std::array<SDL_GPUTexture*, kMaximumAttachments> attached_{};
    std::size_t attachedCount_ = 0;
};

}
}
