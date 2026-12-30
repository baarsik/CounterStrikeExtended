#pragma once

// Draws soft smoke into the scene. The engine fills a SoftSmokeFrame for each view on its own thread and hands it to
// the rendering thread, where everything below runs.

#include "../../soft_smoke_shape.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cse {
namespace render {
class GpuSession;
struct GpuEffectAccess;
}

namespace softsmoke {

// The pictures of a puff as SpriteDensity::Build reads them: the frames follow each other, one byte of alpha for each
// pixel, the top row first. All frames have the same size.
struct SmokeSprite {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t frames = 0;
    std::vector<std::uint8_t> pixels;
};

// The result of TileLists::Build.
struct SmokeTiles {
    std::vector<std::uint32_t> words;
    std::size_t wordsPerTile = 0;
    int columns = 0;
    int rows = 0;
    PixelRect bounds{};
};

// Pixels of the scene target, counted from its upper left corner. glViewport counts y from the bottom.
struct SmokeViewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

enum SmokeQuality : int { SmokeQualityLow = 0, SmokeQualityHigh = 1 };

// Flat fog has one color, the others read the grid of the view. The shaders repeat the numbers.
enum class SmokeFogKind : int { None = 0, Flat = 1, Matched = 2, Free = 3 };

// The fog in which the view shows the world. The smoke takes its hue and hides as much as without it.
struct SmokeFog {
    SmokeFogKind kind = SmokeFogKind::None;
    // Of the flat fog that takes the place of a grid that is missing, too. 0 to 255.
    float color[3] = {};
    float density = 0.0f;
};

// Everything one view needs, by value.
struct SoftSmokeFrame {
    std::vector<PuffConstants> puffs; // In fog from far to near, see SortFromFar.
    SmokeTiles tiles;
    // The renderer uploads the pictures again when this names another object, so keep one object for each sprite.
    std::shared_ptr<const SmokeSprite> sprite;
    float eye[3] = {};
    float forward[3] = {};
    float right[3] = {};
    float up[3] = {};
    float tanHalfWidth = 0.0f;
    float tanHalfHeight = 0.0f;
    float nearPlane = NearPlane;
    float farPlane = 0.0f;
    // As given to glDepthRange. The first can be the larger one.
    float depthRange[2] = {0.0f, 1.0f};
    SmokeViewport viewport;
    float time = 0.0f; // Game time in seconds.
    int quality = SmokeQualityHigh;
    SmokeFog fog;
};

class SoftSmokeRenderer {
public:
    SoftSmokeRenderer();
    ~SoftSmokeRenderer();
    SoftSmokeRenderer(const SoftSmokeRenderer&) = delete;
    SoftSmokeRenderer& operator=(const SoftSmokeRenderer&) = delete;

    // Creates every pipeline, texture and target for a scene of this format, sample count and size (GpuEffectAccess has
    // them). Costs nothing if they exist already; after GpuSession::Resize only the parts that no longer fit are made
    // again. The first call builds the noise tile, which takes about a tenth of a second.
    bool Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples, std::uint32_t width,
        std::uint32_t height, std::string& error);
    // True after a successful Prepare until Release.
    bool Ready() const;
    // Lays the smoke over the scene, outside any pass of the caller. Color and depth of the scene stay usable, and the
    // depth is unchanged. A view without puffs draws and creates nothing. Matched and free fog read the grid that the
    // session has at this moment, and count as flat fog if it has none. If its texture for the hue of the
    // fog cannot be created, the smoke stays grey. After a false the error says why; the caller treats it like any
    // other failed scene draw.
    bool Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const SoftSmokeFrame& frame,
        std::string& error);
    // Call it while the device still exists, so before GpuSession::Shutdown.
    void Release();

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

} // namespace softsmoke
} // namespace cse
