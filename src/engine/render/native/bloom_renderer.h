#pragma once

// Draws bloom into the scene: a tight glow around the lamps of the world. The engine knows the lamps from the map,
// describes each view on its own thread and hands both to the rendering thread, where everything below runs.
//
// A view takes two steps. FindLamps reads the color of the lamps while the scene shows nothing but walls, floors and
// solid brush models. Draw lays their glow over the finished view, as far as that still shows them: it compares the
// depth of the scene with that of the lamp, so a player, a wall, a door or the weapon in front of a lamp takes its
// share of the glow away, and the color with the one from before for what has no depth, such as glass. Smoke tells in
// the alpha of the scene what it lets through (SceneAlpha), and little of it ends the glow. Nothing but a lamp ever
// feeds the glow.
//
// There is no cheaper variant for the low quality. Resolving the scene twice alone costs a quarter to half of the time,
// and with fewer rows the glow of small lamps pulses while the view moves.

#include "bloom_lamps.h"
#include "gpu_effect_view.h"

#include <SDL3/SDL_gpu.h>
#include <memory>
#include <string>

namespace cse {
namespace render {
class GpuSession;
struct GpuEffectAccess;
struct SceneFog;
}

namespace bloom {

// The same for both steps of a view.
struct BloomFrame {
    render::EffectView view;
    // Whether this shows the same as the view of the last FindLamps, one picture later. Then a lamp that has to fade
    // goes on from the light that it had there. Otherwise each lamp gets the light at once that the view has for it.
    bool isNextPicture = false;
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
    // they exist already. The small pictures come with the first lamp in a view of each shape.
    bool Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples, std::string& error);
    // True after a successful Prepare until Release.
    bool Ready() const;
    // Both steps draw nothing at all if the view has no lamp. Otherwise they read the depth of the scene and its
    // resolved color. If the last draws of a multisampled scene did not leave that (SceneOutput::Resolved), it costs a
    // pass of its own, and GpuEffectAccess can name another color texture afterwards. Call them outside any pass of the
    // caller. After a false the error says why and the scene looks as before, so the caller can go on without the glow.
    //
    // Leaves the scene as it is.
    bool FindLamps(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
        const BloomLamps& lamps, std::string& error);
    // Needs the lamps of the same view and forgets them. fog is that of the view (VolumetricFogRenderer::Current),
    // whose grid the session no longer has when the view is finished. Its draws must have been marked with
    // SceneAlpha::Kept and Smoke. No pixel gets darker, and depth and alpha stay as they are.
    bool Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
        const render::SceneFog& fog, std::string& error);
    // Call it while the device still exists, so before GpuSession::Shutdown.
    void Release();

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

} // namespace bloom
} // namespace cse
