#pragma once

// Draws ambient occlusion into the scene: soft shade where walls, floors and crates meet. The engine describes each
// view on its own thread and hands it to the rendering thread, where everything below runs.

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

// Pixels of the scene target, counted from its upper left corner. glViewport counts y from the bottom.
struct OcclusionViewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

enum class OcclusionQuality { Low, High };

// Everything one view needs, by value.
struct OcclusionFrame {
    float tanHalfWidth = 0.0f;
    float tanHalfHeight = 0.0f;
    float nearPlane = 0.0f;
    float farPlane = 0.0f;
    // As given to glDepthRange. The first can be the larger one.
    float depthRange[2] = {0.0f, 1.0f};
    OcclusionViewport viewport;
    OcclusionQuality quality = OcclusionQuality::High;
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
    // Shades what the scene shows now, outside any pass of the caller, and brightens no pixel. Color and depth of the
    // scene stay usable; its depth and the alpha of its color are unchanged. Reads the resolved color of a multisampled
    // scene. If the last draws of the scene did not leave one (SceneOutput::Resolved), it costs a pass of its own, and
    // GpuEffectAccess can name another color texture afterwards. After a false the error says why and the scene looks
    // as before; the caller treats it like any other failed scene draw.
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
