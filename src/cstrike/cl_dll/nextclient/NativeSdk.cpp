#include "main.h"
#include "../../../public/cse_client_features_api.h"
#include "../../../public/cse_fog.h"
#include "../../../public/radar_engine_api.h"
#include "../../../public/radar_renderer_api.h"

#include <cmath>

float g_MainViewOrigin[3]{};
float g_MainViewAngles[3]{};

namespace {
const cse::radar::EngineApi* engineApi = nullptr;
const CseRadarRendererApi* rendererApi = nullptr;
const cse::clientfeatures::ClientFeaturesApi* clientFeatures = nullptr;

constexpr char kFogFeature[] = "volumetric_fog";

// The feature is in use. False too when the client does not know it.
bool IsFogFeatureInUse() {
    cse::clientfeatures::FeatureState state{};
    state.size = sizeof(state);
    return clientFeatures->State(kFogFeature, &state) && state.version != 0;
}
}

void NativeRadar_SetEngineFactory(CreateInterfaceFn factory) {
    const auto* renderer = factory ? static_cast<const CseRadarRendererApi*>(
        factory(CSE_RADAR_RENDERER_INTERFACE, nullptr)) : nullptr;
    rendererApi = renderer && renderer->size >= sizeof(*renderer) &&
        renderer->version == CSE_RADAR_RENDERER_VERSION && renderer->pointerBits == sizeof(void*) * 8 &&
        renderer->reserved == 0 && renderer->GetState && renderer->ResolveWorldMaterial &&
        renderer->ResolveSpriteTexture && renderer->ResolveGlyph && renderer->BuildMapImage &&
        renderer->ReleaseImage && renderer->DrawPrimitiveQuads && renderer->DrawMapTexture &&
        renderer->DrawMaskRing && renderer->DrawRadarBackdrop ? renderer : nullptr;

    const auto* candidate =
        factory ? static_cast<const cse::radar::EngineApi*>(factory(cse::radar::EngineInterface, nullptr)) : nullptr;
    engineApi = candidate && candidate->size >= sizeof(*candidate) &&
                        candidate->version == cse::radar::EngineApiVersion && candidate->Lightmaps &&
                        candidate->MessageNumber && candidate->GraphicsGeneration
                    ? candidate
                    : nullptr;
    clientFeatures = cse::clientfeatures::QueryClientFeatures(factory);
}

int NativeRadar_MessageNumber() {
    const cl_entity_t* local = gEngfuncs.GetLocalPlayer();
    return engineApi ? engineApi->MessageNumber() : (local ? local->curstate.messagenum : 0);
}

const int (*NativeRadar_Lightmaps())[64] {
    return engineApi ? reinterpret_cast<const int (*)[64]>(engineApi->Lightmaps()) : nullptr;
}

std::uint64_t NativeRadar_GraphicsGeneration() {
    return engineApi ? engineApi->GraphicsGeneration() : 0;
}

bool NativeRadar_GetGlyph(std::uint32_t font, std::uint32_t character, cse::radar::Glyph& out) {
    return engineApi && engineApi->GetGlyph && engineApi->GetGlyph(font, character, &out);
}

CseRadarState NativeRadar_RendererState() {
    CseRadarState state{};
    if (rendererApi) {
        rendererApi->GetState(&state, sizeof(state));
    }
    return state;
}

const CseRadarRendererApi* NativeRadar_Renderer() {
    return NativeRadar_RendererState().backend == CSE_RADAR_BACKEND_GPU ? rendererApi : nullptr;
}

void NativeRadar_ReportRenderResult(const char* operation, CseRadarResult result) {
    if (result != CSE_RADAR_OK) {
        char format[] = "radar renderer %s failed: %d\n";
        gEngfuncs.Con_DPrintf(format, operation, result);
    }
}

CseRadarHudSpace NativeRadar_HudSpace() {
    return {float(gHUD.m_scrinfo.iWidth), float(gHUD.m_scrinfo.iHeight)};
}

std::optional<NativeRadarFog> NativeRadar_LockedFog() {
    cse::clientfeatures::FogState state{};
    state.size = sizeof(state);
    if (clientFeatures == nullptr || !clientFeatures->Fog(&state) || state.locked == 0) {
        return std::nullopt;
    }
    // Only what decides how much the fog hides.
    NativeRadarFog fog{};
    fog.line.locked = true;
    fog.line.kind = static_cast<cse::fog::Kind>(state.kind);
    fog.line.density = static_cast<int>(std::lround(static_cast<double>(state.density) * cse::fog::kDensityScale));
    fog.line.base = state.base;
    fog.line.falloff = state.falloff;
    fog.drawn_as_free = fog.line.kind == cse::fog::Kind::Free && IsFogFeatureInUse();
    return fog;
}
