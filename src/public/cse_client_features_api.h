#pragma once

#include "interface.h"
#include "cse_module_abi.h"
#include <cstddef>
#include <cstdint>

namespace cse {
namespace clientfeatures {

constexpr char ClientFeaturesInterface[] = "CSEClientFeatures001";
constexpr std::uint32_t ClientFeaturesVersion = 1;
// The player's setting for a feature is the engine cvar with this prefix before the feature's name. 0 turns it off.
constexpr char FeatureCvarPrefix[] = "cl_cse_";

// Why a feature is on or off now. The options page shows one text for each. When several fit, the engine gives the one
// that counts first there.
enum class Status : std::uint32_t {
    // Not in a game.
    NoServer = 0,
    On = 1,
    // On, and the server requires it.
    Required = 2,
    // Turned off by the player.
    TurnedOff = 3,
    // The same, but the server has set fog, which is drawn as flat fog.
    TurnedOffFlatFog = 4,
    // The player has changed the setting since the map started. It applies from the next map.
    Changed = 5,
    // Not allowed by the server, or only in a version that this client no longer supports.
    Prohibited = 6,
    // Allowed, but the server sent no fog for this map.
    NoFog = 7,
    // The renderer cannot draw it.
    Renderer = 8,
    // The same, but the server has set fog, which is drawn as flat fog.
    RendererFlatFog = 9,
    // The feature does not work through HLTV. Shown like Prohibited.
    Hltv = 10,
    // Allowed, but the player's low effect quality leaves it out.
    LowQuality = 11,
};

// The caller sets size.
struct FeatureState {
    std::uint32_t size;
    // The version in use, or 0.
    std::uint32_t version;
    // A value of Status.
    std::uint32_t status;
    // 1 when the player's setting has no effect, because the server requires or prohibits the feature.
    std::uint32_t fixedByServer;
    // 1 when cl_effect_quality changes how this renderer draws the feature, whatever the status is.
    std::uint32_t usesEffectQuality;
};

// The size before usesEffectQuality was added. The engine still accepts it and then leaves the later fields alone.
constexpr std::uint32_t FeatureStateMinimumSize = offsetof(FeatureState, usesEffectQuality);

// The fog line of the server. cse_fog.h describes the values. The caller sets size.
struct FogState {
    std::uint32_t size;
    // 1 when the player cannot turn the fog off.
    std::uint32_t locked;
    // 1 matched, 2 free.
    std::uint32_t kind;
    std::int32_t color[3];
    // As the game uses it, not in millionths.
    float density;
    std::int32_t light;
    std::int32_t skyColor;
    std::int32_t skyBrightness;
    std::int32_t tint;
    std::int32_t base;
    std::int32_t falloff;
    std::int32_t sun;
    std::uint32_t hasSunAngle;
    std::int32_t sunYaw;
    std::int32_t sunPitch;
    // 1 when the views have volumetric fog. 0 when they have flat fog, for any reason: volumetric fog is not in use, or
    // the light of the map is not ready yet.
    std::uint32_t drawnAsVolumetric;
};

// The size before drawnAsVolumetric was added. The engine still accepts it and then leaves the later fields alone.
constexpr std::uint32_t FogStateMinimumSize = offsetof(FogState, drawnAsVolumetric);

// Optional engine service. Without it the client library and the options page work as if there were no features.
struct ClientFeaturesApi {
    std::uint32_t size;
    std::uint32_t version;
    // The features that this client knows. Their names stay valid until the engine exits.
    std::uint32_t (CSE_ABI_CALL *Count)();
    // Null when the index is not below Count.
    const char* (CSE_ABI_CALL *Name)(std::uint32_t index);
    // False when the name is unknown or size is below FeatureStateMinimumSize.
    bool (CSE_ABI_CALL *State)(const char* name, FeatureState* state);
    // False without a fog line, or when size is below FogStateMinimumSize. The game's own fog then counts.
    bool (CSE_ABI_CALL *Fog)(FogState* fog);
};

inline const ClientFeaturesApi* QueryClientFeatures(CreateInterfaceFn factory) {
    const auto* api =
        factory ? static_cast<const ClientFeaturesApi*>(factory(ClientFeaturesInterface, nullptr)) : nullptr;
    return api && api->size >= sizeof(ClientFeaturesApi) && api->version == ClientFeaturesVersion && api->Count &&
        api->Name && api->State && api->Fog ? api : nullptr;
}

} // namespace clientfeatures
} // namespace cse
