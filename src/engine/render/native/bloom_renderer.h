#pragma once

// Draws bloom into the scene: a soft glow around the lamps of the world. The engine describes each view on its own
// thread and hands it to the rendering thread, where everything below runs.
//
// A view takes two steps. FindLamps remembers the lamps while the scene shows nothing but walls, floors and solid brush
// models, so neither the sky nor a player, a weapon or a flash is ever taken for one. Draw lays their glow over the
// finished view, as far as that still shows them: what hides a lamp hides its glow.

#include "gpu_effect_view.h"
#include <SDL3/SDL_gpu.h>
#include <memory>
#include <string>

namespace cse {
namespace render {
class GpuSession;
struct GpuEffectAccess;
}

namespace bloom {

// Everything one view needs, by value.
struct BloomFrame {
    render::EffectViewport viewport;
    // Only tests ask for another one. 0 changes nothing.
    float strength = 1.0f;
};

class BloomRenderer {
public:
    // Smaller views, in rows or in columns, have no glow.
    static constexpr int kSmallestView = 64;

    BloomRenderer();
    ~BloomRenderer();
    BloomRenderer(const BloomRenderer&) = delete;
    BloomRenderer& operator=(const BloomRenderer&) = delete;

    // Creates every pipeline for a scene of this format and sample count (GpuEffectAccess has them). Costs nothing if
    // they exist already. The small pictures come with the first view of each shape.
    bool Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples, std::string& error);
    // True after a successful Prepare until Release.
    bool Ready() const;
    // Both read the resolved color of a multisampled scene. If the last draws of the scene did not leave one
    // (SceneOutput::Resolved), that costs a pass of its own, and GpuEffectAccess can name another color texture
    // afterwards. Call them outside any pass of the caller. After a false the error says why and the scene looks as
    // before, so the caller can go on without the glow.
    //
    // Leaves the scene as it is. Pixels that the view has not drawn yet must be dark.
    bool FindLamps(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
        std::string& error);
    // Needs the lamps of the same view and forgets them. No pixel gets darker, and depth and alpha stay as they are.
    bool Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
        std::string& error);
    // Call it while the device still exists, so before GpuSession::Shutdown.
    void Release();

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

} // namespace bloom
} // namespace cse
