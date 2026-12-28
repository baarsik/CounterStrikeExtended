#include "map_fog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "feature_hooks.h"

#ifdef clamp
#undef clamp
#endif

namespace {

using cse::fog::FlatFog;

constexpr char kFogClass[] = "env_fog";
constexpr const char* kSpawnClasses[] = {"info_player_start", "info_player_deathmatch"};

// What the map's text says about an env_fog.
struct FogEntity {
    const edict_t* entity;
    float density;
};
std::vector<FogEntity> FogEntities;

int FogMessage = 0;
int InitHudMessage = 0;
std::optional<FlatFog> SentFog;
// The player whose InitHUD message is being written.
edict_t* StartingPlayer = nullptr;
// Messages that have begun since then. Plugins that handle InitHUD send theirs before the module sees its end.
int InnerMessages = 0;

// The next entity of this class after another one, or the first one after null. Null at the end.
edict_t* NextOfClass(edict_t* previous, const char* name) {
    edict_t* found = g_engfuncs.pfnFindEntityByString(previous, "classname", name);
    // The engine returns the world when there are no more.
    return found && ENTINDEX(found) != 0 ? found : nullptr;
}

void SendFog(edict_t* player) {
    std::array<unsigned char, sizeof(float)> density;
    std::memcpy(density.data(), &SentFog->density, density.size());

    g_engfuncs.pfnMessageBegin(MSG_ONE, FogMessage, nullptr, player);
    for (const int channel : SentFog->color) {
        g_engfuncs.pfnWriteByte(channel);
    }
    for (const unsigned char byte : density) {
        g_engfuncs.pfnWriteByte(byte);
    }
    g_engfuncs.pfnMessageEnd();
}

} // namespace

std::optional<FlatFog> MapFog() {
    // The game takes the first one too.
    const edict_t* first = NextOfClass(nullptr, kFogClass);
    const auto known = std::find_if(FogEntities.begin(), FogEntities.end(), [first](const FogEntity& fog) {
        return fog.entity == first;
    });
    if (!first || known == FogEntities.end()) {
        return std::nullopt;
    }

    FlatFog fog{};
    fog.density = known->density;
    for (std::size_t channel = 0; channel < fog.color.size(); ++channel) {
        const float value = first->v.rendercolor[static_cast<int>(channel)];
        const float limited = std::clamp(value, static_cast<float>(cse::fog::kColorRange.lowest),
                                         static_cast<float>(cse::fog::kColorRange.highest));
        fog.color[channel] = std::isfinite(limited) ? static_cast<int>(limited) : 0;
    }
    return fog;
}

std::vector<float> SpawnOrigins() {
    std::vector<float> heights;
    for (const char* name : kSpawnClasses) {
        for (edict_t* spawn = NextOfClass(nullptr, name); spawn; spawn = NextOfClass(spawn, name)) {
            heights.push_back(spawn->v.origin[2]);
        }
    }
    return heights;
}

void RemoveMapFog() {
    std::vector<edict_t*> entities;
    for (edict_t* entity = NextOfClass(nullptr, kFogClass); entity; entity = NextOfClass(entity, kFogClass)) {
        entities.push_back(entity);
    }
    for (edict_t* entity : entities) {
        g_engfuncs.pfnRemoveEntity(entity);
    }
}

bool SendFlatFog(const FlatFog& fog) {
    if (FogMessage == 0 || InitHudMessage == 0) {
        return false;
    }
    SentFog = fog;
    return true;
}

// Runs while the map loads, before FeaturesServerActivate. The class name comes first, without a class.
void FeaturesKeyValue(edict_t* entity, const KeyValueData* data) {
    if (!entity || !data || !data->szKeyName || !data->szValue) {
        return;
    }
    const std::string_view key = data->szKeyName;
    if (key == "classname") {
        // The engine can use the place of a removed entity again.
        FogEntities.erase(std::remove_if(FogEntities.begin(), FogEntities.end(),
                                         [entity](const FogEntity& fog) { return fog.entity == entity; }),
                          FogEntities.end());
        if (std::strcmp(data->szValue, kFogClass) == 0) {
            FogEntities.push_back({entity, 0.0f});
        }
        return;
    }
    if (key != "density") {
        return;
    }
    for (FogEntity& fog : FogEntities) {
        if (fog.entity == entity) {
            fog.density = static_cast<float>(std::atof(data->szValue));
        }
    }
}

void FeaturesServerActivated() {
    FogMessage = GET_USER_MSG_ID(PLID, "Fog", nullptr);
    InitHudMessage = GET_USER_MSG_ID(PLID, "InitHUD", nullptr);
}

void FeaturesForgetFog() {
    FogEntities.clear();
    SentFog.reset();
    StartingPlayer = nullptr;
    InnerMessages = 0;
}

// The client's HUD clears its fog with InitHUD, and the game sends the fog of an env_fog directly after it. An env_fog
// that is created after the map has started would not do: the game finds entities through a table that it fills
// when the map starts, and only its own functions add to it later.
void FeaturesMessageBegin(int destination, int type, edict_t* entity) {
    if (StartingPlayer) {
        ++InnerMessages;
    } else if (SentFog && destination == MSG_ONE && type == InitHudMessage) {
        StartingPlayer = entity;
    }
}

void FeaturesMessageEnd() {
    if (InnerMessages > 0) {
        --InnerMessages;
        return;
    }
    if (edict_t* player = StartingPlayer) {
        StartingPlayer = nullptr;
        SendFog(player);
    }
}
