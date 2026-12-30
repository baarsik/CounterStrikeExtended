#pragma once

// Fills the grid of volumetric fog for a view. The engine hands over the sun and sky of a map once and a FogViewFrame
// for each view; everything below runs on the rendering thread.

#include "../../volumetric_fog_bake.h"
#include "gpu_session.h"
#include "cse_fog.h"
#include <memory>
#include <string>

namespace cse {
namespace volfog {

enum FogQuality : int { FogQualityLow = 0, FogQualityHigh = 1 };

// Pixels of the scene target as given to glViewport: x from the left, y from the bottom. It may reach beyond the
// target.
struct FogViewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Everything one view needs, by value.
struct FogViewFrame {
    cse::fog::Fog fog;
    float eye[3] = {};
    // Unit vectors, as AngleVectors gives them.
    float forward[3] = {};
    float right[3] = {};
    float up[3] = {};
    float tanHalfWidth = 0.0f;
    float tanHalfHeight = 0.0f;
    FogViewport viewport;
    int quality = FogQualityHigh;
};

class VolumetricFogRenderer {
public:
    VolumetricFogRenderer();
    ~VolumetricFogRenderer();
    VolumetricFogRenderer(const VolumetricFogRenderer&) = delete;
    VolumetricFogRenderer& operator=(const VolumetricFogRenderer&) = delete;

    // Creates what every map and view needs and what takes little memory: shaders, also those of the marked draws,
    // pipelines and samplers. Refuses a device that lacks a texture format. Costs nothing if it exists already.
    bool Prepare(render::GpuSession& session, std::string& error);
    // True after a successful Prepare until Release.
    bool Ready() const;
    // Uploads the grids of a map. The same object again costs nothing. Null drops the fog of the scene, the grids and
    // the textures of the views, so that a map without fog takes no memory for it.
    bool SetMap(render::GpuSession& session, std::shared_ptr<const FogMap> map, std::string& error);
    // Fills the grid for a view, outside any pass of the caller, and gives it to the session for the marked draws that
    // follow. Needs Prepare and SetMap. The first view of a map or of another quality creates the textures for it, 8.7
    // MB at High and 3.9 MB at Low. After a false the error says why, and marked draws have flat fog.
    bool Fill(render::GpuSession& session, const FogViewFrame& frame, std::string& error);
    // The fog of the last filled view, for soft smoke. Without a grid if there is none.
    render::SceneFog Current() const;
    // Call it while the device still exists, so before GpuSession::Shutdown. Takes the fog from the session too.
    void Release(render::GpuSession& session);

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

} // namespace volfog
} // namespace cse
