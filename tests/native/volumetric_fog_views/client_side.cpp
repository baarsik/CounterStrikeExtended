// The client library's part of the fog, which sets it at the end of a view for the next one.
#include "cse_client_features_api.h"
#include "cse_fog.h"
#include "engine_side.h"

#include <cmath>

void R_FogParams(float density, int skybox);
void R_RenderFog(float* color, float start, float end, int on);
int g_iWaterLevel = 0;

namespace fog_views {
// The parts of the client library's headers that the extracted functions use.
struct FogParameters {
    float color[3];
    float density;
    bool affectsSkyBox;
};
FogParameters g_FogParameters;

struct Variable {
    float value;
};
Variable* cl_fog_density = nullptr;
Variable* cl_fog_r = nullptr;
Variable* cl_fog_g = nullptr;
Variable* cl_fog_b = nullptr;

struct TriangleApi {
    void (*FogParams)(float density, int skybox);
    void (*Fog)(float* color, float start, float end, int on);
};
TriangleApi triangleApi{R_FogParams, R_RenderFog};

struct EngineFunctions {
    TriangleApi* pTriAPI;
};
EngineFunctions gEngfuncs{&triangleApi};

#include "client_fog.inc"

void ConnectClientLibrary() {
    Fog_SetEngineFactory(CreateInterface);
}

void SetClientFog() {
    RenderFog();
}

void SetGameFog(const std::array<float, 3>& color, float density) {
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        g_FogParameters.color[channel] = color[channel];
    }
    g_FogParameters.density = density;
}

} // namespace fog_views
