#pragma once

// Draws ambient occlusion into the scene: soft shade where walls, floors and crates meet. The engine describes each
// view on its own thread and hands it to the rendering thread, where everything below runs.

#include "gpu_effect_view.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <memory>
#include <string>

namespace cse {
namespace render {
class GpuSession;
struct GpuEffectAccess;
}

namespace occlusion {

enum class OcclusionQuality { Low, High };

// The share of the hidden light that a pixel loses. With 0.45 the fairness tests fail: at the brightest gamma setting
// too many figures would stand out less.
constexpr float kOcclusionStrength = 0.4f;

// Everything one view needs, by value.
struct OcclusionFrame : render::EffectView {
    OcclusionQuality quality = OcclusionQuality::High;
    // Only tests ask for another one. No strength takes more than 35 percent of its light from a pixel, and 0 changes
    // nothing.
    float strength = kOcclusionStrength;
};

class AmbientOcclusionRenderer {
public:
    AmbientOcclusionRenderer();
    ~AmbientOcclusionRenderer();
    AmbientOcclusionRenderer(const AmbientOcclusionRenderer&) = delete;
    AmbientOcclusionRenderer& operator=(const AmbientOcclusionRenderer&) = delete;

    // Creates every pipeline and texture for a scene of this format, sample count and size (GpuEffectAccess has them)
    // and for views that fill it at this quality. Costs nothing if they exist already; after GpuSession::Resize or with
    // another quality only the parts that no longer fit are made again.
    bool Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples, std::uint32_t width,
        std::uint32_t height, OcclusionQuality quality, std::string& error);
    // True after a successful Prepare until Release.
    bool Ready() const;
    // Shades what the scene shows now, outside any pass of the caller. No pixel gets brighter, except by one level in
    // fog, whose light keeps its strength. Matched and free fog read the grid that the session has at this moment, and
    // count as flat fog if it has none. Color and depth of the scene stay usable; its depth and the alpha of its color
    // are unchanged. Reads the resolved color of a multisampled scene. If the last draws of the scene did not leave one
    // (SceneOutput::Resolved), it costs a pass of its own, and GpuEffectAccess can name another color texture
    // afterwards. After a false the error says why and the scene looks as before; the caller treats it like any other
    // failed scene draw.
    bool Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const OcclusionFrame& frame,
        std::string& error);
    // Call it while the device still exists, so before GpuSession::Shutdown.
    void Release();

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

} // namespace occlusion
} // namespace cse
