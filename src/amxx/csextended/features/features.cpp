#include "cse_feature_file.h"
#include "cse_server_forms.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "features.h"
#include "feature_hooks.h"
#include "info_value.h"
#include "map_fog.h"
#include "owner_file.h"
#include "rehlds/rehlds.h"

namespace {

using namespace cse::features;
using cse::fog::Kind;

constexpr char kListCommand[] = "cse_feature_list";
constexpr char kLoopbackAddress[] = "loopback";
constexpr char kBotId[] = "BOT";
constexpr int kMaxPlayers = 32;

// The last version of the owner's file without a mistake. It stays until the server process ends.
std::shared_ptr<const FeatureFile> LastFile;
// Notes that are shown once per server start.
std::vector<std::string> ShownNotes;

// What plugins have chosen for this map.
PluginChoices Plugins;
bool Decided = false;
Decision Current;
// The fog as the clients are told, or empty.
std::string FogLine;

// HLTV proxies in the game.
struct Proxy {
    bool present = false;
    bool waiting = false; // Needs serverinfo with the policy.
};
Proxy Proxies[kMaxPlayers + 1];
// The serverinfo that the proxies got.
std::string SentServerinfo;
HltvLoss ReportedLoss = HltvLoss::Nothing; // On this map.

std::string FilePath() {
    return MF_BuildPathname("%s/%s", MF_GetLocalInfo("amxx_configsdir", "addons/amxmodx/configs"), kFeatureFileName);
}

void LogMessages(const std::string& path, const std::vector<Message>& messages) {
    for (const Message& message : messages) {
        if (message.line > 0) {
            MF_Log("%s, line %d, column %d: %s", path.c_str(), message.line, message.column, message.text.c_str());
            continue;
        }
        if (std::find(ShownNotes.begin(), ShownNotes.end(), message.text) == ShownNotes.end()) {
            ShownNotes.push_back(message.text);
            MF_Log("%s: %s", path.c_str(), message.text.c_str());
        }
    }
}

// Replaces LastFile, unless the file has a mistake.
void ReadFile() {
    const std::string path = FilePath();
    std::string text;
    std::string error;
    std::shared_ptr<const FeatureFile> file;
    const FileRead result = ReadOwnerFile(path, kMaxFeatureFileBytes, text, error);
    if (result == FileRead::Failed) {
        MF_Log("%s cannot be read: %s.", path.c_str(), error.c_str());
    } else {
        if (result == FileRead::Missing) {
            text = DefaultFeatureFile(Features());
            if (CreateOwnerFile(path, text, error)) {
                MF_Log("Created %s. It allows no extended features until you choose some.", path.c_str());
            } else {
                MF_Log("%s is missing and cannot be created: %s. The defaults apply.", path.c_str(), error.c_str());
            }
        }
        std::vector<Message> messages;
        file = ReadFeatureFile(text, Features(), messages);
        LogMessages(path, messages);
    }

    if (file) {
        LastFile = std::move(file);
    } else {
        MF_Log(LastFile ? "The last version of the file that worked stays in use."
                        : "This map allows no extended features and keeps its own fog.");
    }
}

// Once per map. Nothing changes the choice afterwards.
void DecideMap() {
    if (Decided || gpGlobals->maxClients <= 1) {
        return;
    }
    Decided = true;
    ReadFile();

    MapFacts map;
    map.name = STRING(gpGlobals->mapname);
    map.fog = MapFog();
    map.spawnHeight = SpawnHeight(SpawnOrigins());
    Current = Decide(LastFile.get(), Features(), false, Plugins, map);
    FogLine = Current.fog ? cse::fog::WriteFogLine(*Current.fog) : std::string();

    if (Current.show != FogShow::Map) {
        RemoveMapFog();
    }
    if (Current.show == FogShow::On && !SendFlatFog(cse::fog::ToFlatFog(*Current.fog))) {
        MF_Log("The game has no fog message. Players without the fog feature see no fog.");
    }
    if (Current.unevenFog) {
        MF_Log("The free fog on this map hides less from players who do not use the feature. "
               "Require the feature to give everybody the same view.");
    }
}

void ForgetMap() {
    Decided = false;
    Current = {};
    FogLine.clear();
    ReportedLoss = HltvLoss::Nothing;
    for (Proxy& proxy : Proxies) {
        proxy = {};
    }
}

// Whether our clients are told anything on this map.
bool HasPolicy() {
    return AllowsAnything(Current.policy) || !FogLine.empty();
}

int ReportedLevel(edict_t* player) {
    return ClientLevel(InfoValue(g_engfuncs.pfnGetInfoKeyBuffer(player), kClientKey));
}

// INDEXENT returns null for the last player until the game has created that player, which is after client_connect.
edict_t* PlayerEntity(int player) {
    edict_t* world = INDEXENT(0);
    return world ? world + player : nullptr;
}

std::string JoinPolicyCommand(int player) {
    // The entity's flags can still be those of the last player in the slot. Bots and proxies do not report a level.
    edict_t* entity = PlayerEntity(player);
    if (!entity || !IsOurClient(entity)) {
        return {};
    }
    DecideMap();
    return PolicyCommand(Current.policy, FogLine);
}

void OnServerinfoSent() {
    for (Proxy& proxy : Proxies) {
        proxy.waiting = true;
    }
}

// The proxies pass on the serverinfo they have to their viewers. The engine sends its own to them when they join,
// whenever it changes and after the command "serverinfo", so each time they need one with the policy after it.
void UpdateProxies() {
    if (!HasPolicy()) {
        return;
    }
    // Entity 0 stands for serverinfo.
    const std::string serverinfo = g_engfuncs.pfnGetInfoKeyBuffer(INDEXENT(0));
    const bool changed = serverinfo != SentServerinfo;
    for (int player = 1; player <= gpGlobals->maxClients; ++player) {
        Proxy& proxy = Proxies[player];
        if (!proxy.present || !(proxy.waiting || changed)) {
            continue;
        }
        proxy.waiting = false;
        const HltvCommand command = HltvServerinfoCommand(serverinfo, Current.policy, FogLine);
        if (!command.text.empty()) {
            g_engfuncs.pfnClientCommand(INDEXENT(player), const_cast<char*>("%s"), command.text.c_str());
        }
        if (command.Loss() > ReportedLoss) {
            ReportedLoss = command.Loss();
            MF_Log(command.Loss() == HltvLoss::Everything
                ? "serverinfo is too long to add the features for HLTV. Its viewers can use none on this map."
                : "serverinfo is too long to add the fog for HLTV. Its viewers see the game's own fog on this map.");
        }
    }
    SentServerinfo = serverinfo;
}

// Natives.

cell AMX_NATIVE_CALL SetFeature(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 3)) {
        return 0;
    }
    const cell mode = params[2];
    const cell version = params[3];
    if (mode < static_cast<cell>(Mode::Default) || mode > static_cast<cell>(Mode::Require)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid mode %d", static_cast<int>(mode));
        return 0;
    }
    const Feature* const feature = FeatureArgument(amx, params[1]);
    // An unknown feature has no versions to compare with.
    const int lowest = feature ? feature->minVersion : 1;
    const int highest = feature ? feature->maxVersion : kMaxVersion;
    if (version != 0 && (version < lowest || version > highest)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid version %d (%d to %d, or 0 for the newest)",
                    static_cast<int>(version), lowest, highest);
        return 0;
    }
    if (!feature || Decided) {
        return 0;
    }
    if (Plugins.features.size() < static_cast<std::size_t>(feature->number)) {
        Plugins.features.resize(feature->number);
    }
    Plugins.features[feature->number - 1] = {static_cast<Mode>(mode), static_cast<int>(version)};
    return 1;
}

// Reads the arguments that count when a plugin turns fog on. Returns false after reporting an error.
bool ReadFog(AMX* amx, const cell* params, FogChoice& choice) {
    const cell kind = params[2];
    if (kind != static_cast<cell>(Kind::Matched) && kind != static_cast<cell>(Kind::Free)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid fog kind %d", static_cast<int>(kind));
        return false;
    }
    choice.kind = static_cast<Kind>(kind);

    const cell* const color = MF_GetAmxAddr(amx, params[3]);
    for (std::size_t channel = 0; channel < choice.color.size(); ++channel) {
        choice.color[channel] = static_cast<int>(color[channel]);
        if (!cse::fog::Contains(cse::fog::kColorRange, choice.color[channel])) {
            MF_LogError(amx, AMX_ERR_NATIVE, "Invalid fog color %d (0 to 255)", choice.color[channel]);
            return false;
        }
    }

    const double density = amx_ctof(params[4]);
    const int highest = cse::fog::DensityRange(choice.kind).highest;
    // Also refuses what is not a number, and what is too large to round.
    const bool possible = density >= 0.0 && density <= 1.0;
    choice.density = possible ? static_cast<int>(std::lround(density * cse::fog::kDensityScale)) : 0;
    if (!possible || choice.density > highest || (density > 0.0 && choice.density == 0)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid fog density %f (0.000001 to %g, or 0.0 for the default)", density,
                    static_cast<double>(highest) / cse::fog::kDensityScale);
        return false;
    }
    return true;
}

cell AMX_NATIVE_CALL SetFog(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 4)) {
        return 0;
    }
    const cell show = params[1];
    if (show < static_cast<cell>(FogShow::Map) || show > static_cast<cell>(FogShow::On)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid fog choice %d", static_cast<int>(show));
        return 0;
    }
    FogChoice choice;
    choice.show = static_cast<FogShow>(show);
    if (choice.show == FogShow::On && !ReadFog(amx, params, choice)) {
        return 0;
    }
    if (Decided) {
        return 0;
    }
    Plugins.fog = choice;
    return 1;
}

Choice ChoiceArgument(AMX* amx, const cell* params) {
    const Feature* const feature = HasArguments(amx, params, 1) ? FeatureArgument(amx, params[1]) : nullptr;
    return feature ? ChoiceOf(Current.policy, feature->number) : Choice{};
}

cell AMX_NATIVE_CALL FeatureAllowed(AMX* amx, cell* params) {
    return ChoiceArgument(amx, params).version != 0;
}

cell AMX_NATIVE_CALL FeatureRequired(AMX* amx, cell* params) {
    return ChoiceArgument(amx, params).required;
}

cell AMX_NATIVE_CALL GetClientLevel(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 1)) {
        return 0;
    }
    const cell index = params[1];
    if (index < 1 || index > gpGlobals->maxClients) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid player index %d", static_cast<int>(index));
        return 0;
    }
    edict_t* player = PlayerEntity(index);
    if (!player || (player->v.flags & (FL_FAKECLIENT | FL_PROXY)) != 0) {
        return 0;
    }
    return ReportedLevel(player);
}

AMX_NATIVE_INFO Natives[] = {
    {"cse_set_feature", SetFeature},
    {"cse_set_fog", SetFog},
    {"cse_feature_allowed", FeatureAllowed},
    {"cse_feature_required", FeatureRequired},
    {"cse_client_level", GetClientLevel},
    {nullptr, nullptr},
};

void PrintFeatures() {
    if (!Decided) {
        MF_PrintSrvConsole("The features of a map are chosen in its first frame, "
                           "and only with more than one player slot.\n");
        return;
    }
    if (!LastFile) {
        MF_PrintSrvConsole("%s has a mistake or cannot be read, so this map allows nothing. The AMXX log says why.\n",
                           kFeatureFileName);
    }
    for (const std::string& line : DescribeDecision(Features(), Current)) {
        MF_PrintSrvConsole("%s\n", line.c_str());
    }
}

} // namespace

const Policy* FeaturesPolicy() {
    return Decided ? &Current.policy : nullptr;
}

bool IsOurClient(edict_t* player) {
    return ReportedLevel(player) != 0 && !IsHltvProxy(g_engfuncs.pfnGetInfoKeyBuffer(player));
}

bool HasArguments(AMX* amx, const cell* params, int count) {
    if (params[0] < static_cast<cell>(count * sizeof(cell))) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Expected %d arguments", count);
        return false;
    }
    return true;
}

const Feature* FeatureArgument(AMX* amx, cell address) {
    int length = 0;
    const char* text = MF_GetAmxString(amx, address, 0, &length);
    const std::string_view name = text ? text : "";
    const FeatureTable table = Features();
    const Feature* const end = table.data + table.size;
    const Feature* const found =
        std::find_if(table.data, end, [name](const Feature& feature) { return feature.name == name; });
    return found == end ? nullptr : found;
}

void FeaturesAttach() {
    MF_AddNatives(Natives);
    g_engfuncs.pfnAddServerCommand(const_cast<char*>(kListCommand), PrintFeatures);
    RehldsHook(JoinPolicyCommand, OnServerinfoSent, MessagesPlayerDropped);
}

void FeaturesDetach() {
    RehldsUnhook();
}

// The plugins' choices and the map's fog stay: plugin_precache has already run, and the map's text has been read.
void FeaturesServerActivate() {
    ForgetMap();
}

void FeaturesServerDeactivate() {
    ForgetMap();
    Plugins = {};
    FeaturesForgetFog();
}

void FeaturesStartFrame() {
    DecideMap();
    UpdateProxies();
}

// Decides before the first player gets any data. The entity's flags can still be those of the last player in the slot,
// so a bot is recognized by its ID, and a proxy by its settings.
const char* FeaturesClientRefusal(edict_t* entity, const char* address) {
    char* const info = g_engfuncs.pfnGetInfoKeyBuffer(entity);
    const char* const id = g_engfuncs.pfnGetPlayerAuthId(entity);
    if (IsHltvProxy(info) || (id && std::string_view(id) == kBotId)) {
        return nullptr;
    }
    DecideMap();
    if (!Current.required || (address && std::string_view(address) == kLoopbackAddress)) {
        return nullptr;
    }
    return JoinRefusal(InfoValue(info, kClientKey), InfoValue(info, cse::forms::kLegacyCapabilityKey));
}

// The engine drops what it has queued for a player right after this, so the proxy waits for the next server frame. That
// frame's data reaches it together with the end of the join data, before its viewers follow.
void FeaturesClientEnter(edict_t* entity) {
    Proxy& proxy = Proxies[ENTINDEX(entity)];
    proxy.present = (entity->v.flags & FL_PROXY) != 0;
    proxy.waiting = proxy.present;
}

void FeaturesClientLeave(edict_t* entity) {
    Proxies[ENTINDEX(entity)] = {};
}
