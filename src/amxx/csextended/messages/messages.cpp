#include "cse_messages.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "features/features.h"
#include "feature_hooks.h"
#include "info_value.h"
#include "rehlds/rehlds.h"

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace {

using namespace cse::messages;
using cse::features::Choice;
using cse::features::ChoiceOf;
using cse::features::Feature;
using cse::features::Policy;

constexpr int kMaxPlayers = 32;
constexpr int kVariableMessageSize = -1;
constexpr int kCapsArguments = 2;
constexpr int kMaxSlot = 255;
// Parts for all players together. Each costs up to 192 calls of the engine.
constexpr int kMaxPartsPerFrame = 32;
// The reliable buffer holds 64 KB on ReHLDS. Filling it only to here keeps packets small and leaves room for the game.
constexpr int kMaxReliableBytes = 1000;
constexpr int kDecimal = 10;
constexpr cell kByteMask = 0xff;

enum class Stage { Out, Joining, InGame };

struct Player {
    Stage stage = Stage::Out;
    bool reported = false;
    // The versions that the client reported and this map allows.
    Policy used;
    SendQueue queue;
    Pace pace;
};

std::array<Player, kMaxPlayers + 1> Players;
KeptStore Kept(kMaxKeptSentBytes);
// Whether everything in Kept is allowed on this map. Plugins can keep messages before the map's choice is made.
bool KeptChecked = false;
enginefuncs_t* HookedEngine = nullptr;
int UserMessageId = 0;
// Registration has failed on this map.
bool Disabled = false;
// The server's limits for the rate of a player.
const cvar_t* HighestRate = nullptr;
const cvar_t* LowestRate = nullptr;
// Whose turn was last.
int LastServed = 0;

int LastPlayer() {
    return std::min(gpGlobals->maxClients, kMaxPlayers);
}

Player* PlayerOf(const edict_t* entity) {
    const int index = ENTINDEX(entity);
    return index >= 1 && index <= LastPlayer() ? &Players[index] : nullptr;
}

bool IsAllowed(const Policy& policy, int feature, int version) {
    return version <= ChoiceOf(policy, feature).version;
}

// Null until the map's choice has been made.
const Policy* MapPolicy() {
    const Policy* const policy = FeaturesPolicy();
    if (policy && !KeptChecked) {
        KeptChecked = true;
        Kept.RemoveIf([policy](const Message& message) {
            return !IsAllowed(*policy, message.feature, message.version);
        });
    }
    return policy;
}

const char* RegisterMessage() {
    UserMessageId = 0;
    if (!HookedEngine) {
        return "the Metamod hook table is unavailable";
    }
    int size = 0;
    int id = GET_USER_MSG_ID(PLID, kUserMessage, &size);
    if (id != 0 && size != kVariableMessageSize) {
        return "another plugin has registered the message CseExt with a fixed size";
    }
    if (id == 0) {
        id = HookedEngine->pfnRegUserMsg(kUserMessage, kVariableMessageSize);
    }
    if (id == 0) {
        return "the message CseExt cannot be registered, probably because all message numbers are in use";
    }
    UserMessageId = id;
    return nullptr;
}

void EnterGame(Player& player) {
    player.stage = Stage::InGame;
    player.queue.AddKept(Kept, player.used);
}

// Null for a player who is not in the game or does not use this version.
Player* Receiver(int index, const Message& message) {
    Player& player = Players[index];
    if (!IsUsed(message, player.used)) {
        return nullptr;
    }
    // AMXX calls client_putinserver before MessagesClientEnter. What plugins send there comes after the kept messages.
    if (player.stage == Stage::Joining && MF_IsPlayerIngame(index)) {
        EnterGame(player);
    }
    return player.stage == Stage::InGame ? &player : nullptr;
}

// A version above what the map allows counts as not used.
Policy Intersect(const Policy& reported, const Policy& allowed) {
    Policy used;
    used.level = reported.level;
    used.choices = reported.choices;
    for (std::size_t index = 0; index < used.choices.size(); ++index) {
        if (!IsAllowed(allowed, static_cast<int>(index) + 1, used.choices[index].version)) {
            used.choices[index] = {};
        }
    }
    return used;
}

void ReceiveCaps(Player& player, edict_t* entity) {
    const Policy* const allowed = MapPolicy();
    if (UserMessageId == 0 || !allowed || player.stage != Stage::Joining || player.reported ||
        g_engfuncs.pfnCmd_Argc() != kCapsArguments || !IsOurClient(entity)) {
        return;
    }
    Policy reported;
    if (!cse::features::ParsePolicy(g_engfuncs.pfnCmd_Argv(1), reported) ||
        std::any_of(reported.choices.begin(), reported.choices.end(),
                    [](const Choice& choice) { return choice.required; })) {
        return;
    }
    player.reported = true;
    player.used = Intersect(reported, *allowed);
}

// The bytes a second that the engine gives this player. ReHLDS does not show its own number to add-ons.
double RateOf(edict_t* entity) {
    const std::string text = InfoValue(g_engfuncs.pfnGetInfoKeyBuffer(entity), "rate");
    double rate = static_cast<double>(std::strtol(text.c_str(), nullptr, kDecimal));
    if (HighestRate && HighestRate->value > 0.0f) {
        rate = std::min(rate, static_cast<double>(HighestRate->value));
    }
    if (LowestRate && LowestRate->value > 0.0f) {
        rate = std::max(rate, static_cast<double>(LowestRate->value));
    }
    return rate;
}

// Returns false when nothing waits for the player or the player cannot get more now.
bool SendPart(int index) {
    Player& player = Players[index];
    if (player.stage != Stage::InGame || player.queue.Empty()) {
        return false;
    }
    const std::optional<int> unsent = RehldsReliableBytes(index);
    edict_t* const entity = MF_GetPlayerEdict(index);
    if (!unsent || *unsent >= kMaxReliableBytes || !entity || entity->free) {
        return false;
    }
    const std::size_t room = std::min(static_cast<std::size_t>(kMaxReliableBytes - *unsent),
                                      player.pace.Room(gpGlobals->time, RateOf(entity)));
    Part part;
    if (!player.queue.Next(room, part)) {
        return false;
    }
    player.pace.Spend(part.BytesOnWire());

    // Not through Metamod: every byte would pass all its plugins, and none of them may change it.
    g_engfuncs.pfnMessageBegin(MSG_ONE, UserMessageId, nullptr, entity);
    for (std::size_t byte = 0; byte < part.size; ++byte) {
        g_engfuncs.pfnWriteByte(part.bytes[byte]);
    }
    g_engfuncs.pfnMessageEnd();
    return true;
}

// Natives.

bool IsPlayerIndex(AMX* amx, cell index) {
    if (index < 1 || index > LastPlayer()) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid player index %d", static_cast<int>(index));
        return false;
    }
    return true;
}

// The arguments that cse_send and cse_keep share.
struct ContentArguments {
    cell name;
    cell version;
    cell data;
    cell size;
};

// Writes feature, version and data. Returns false for content that this map cannot send, and after reporting an error.
bool ReadContent(AMX* amx, const ContentArguments& arguments, Message& message) {
    if (arguments.version < 1 || arguments.version > cse::features::kMaxVersion) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid version %d (1 to %d)", static_cast<int>(arguments.version),
                    cse::features::kMaxVersion);
        return false;
    }
    if (arguments.size < 0) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid size %d", static_cast<int>(arguments.size));
        return false;
    }
    const Feature* const feature = FeatureArgument(amx, arguments.name);
    if (Disabled || !feature || arguments.version < feature->minVersion || arguments.version > feature->maxVersion ||
        static_cast<std::size_t>(arguments.size) > kMaxSentBytes) {
        return false;
    }
    const Policy* const policy = MapPolicy();
    if (policy && !IsAllowed(*policy, feature->number, arguments.version)) {
        return false;
    }

    message.feature = static_cast<std::uint8_t>(feature->number);
    message.version = static_cast<std::uint8_t>(arguments.version);
    const cell* const data = MF_GetAmxAddr(amx, arguments.data);
    message.data.resize(static_cast<std::size_t>(arguments.size));
    std::transform(data, data + arguments.size, message.data.begin(),
                   [](cell value) { return static_cast<std::uint8_t>(value & kByteMask); });
    return true;
}

cell AMX_NATIVE_CALL GetClientFeature(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 2) || !IsPlayerIndex(amx, params[1])) {
        return 0;
    }
    const Feature* const feature = FeatureArgument(amx, params[2]);
    return feature ? ChoiceOf(Players[params[1]].used, feature->number).version : 0;
}

cell AMX_NATIVE_CALL Send(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 5)) {
        return 0;
    }
    const cell index = params[1];
    Message content;
    if ((index != 0 && !IsPlayerIndex(amx, index)) ||
        !ReadContent(amx, {params[2], params[3], params[4], params[5]}, content)) {
        return 0;
    }
    const SharedMessage message = Share(std::move(content));
    if (index != 0) {
        Player* const player = Receiver(index, *message);
        return player && player->queue.Add(message);
    }
    bool used = false;
    bool complete = true;
    for (int other = 1; other <= LastPlayer(); ++other) {
        if (Player* const player = Receiver(other, *message)) {
            used = true;
            complete = player->queue.Add(message) && complete;
        }
    }
    return used && complete;
}

cell AMX_NATIVE_CALL Keep(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 5)) {
        return 0;
    }
    const cell slot = params[3];
    if (slot < 0 || slot > kMaxSlot) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid slot %d (0 to %d)", static_cast<int>(slot), kMaxSlot);
        return 0;
    }
    Message content;
    if (!ReadContent(amx, {params[1], params[2], params[4], params[5]}, content)) {
        return 0;
    }
    content.slot = static_cast<std::uint8_t>(slot);
    content.kept = true;
    const SharedMessage message = Share(std::move(content));
    if (!Kept.Put(message)) {
        return 0;
    }
    for (int index = 1; index <= LastPlayer(); ++index) {
        if (Player* const player = Receiver(index, *message)) {
            player->queue.Add(message);
        }
    }
    return 1;
}

AMX_NATIVE_INFO Natives[] = {
    {"cse_client_feature", GetClientFeature},
    {"cse_send", Send},
    {"cse_keep", Keep},
    {nullptr, nullptr},
};

} // namespace

void MessagesAttach() {
    MF_AddNatives(Natives);
    GET_HOOK_TABLES(PLID, &HookedEngine, nullptr, nullptr);
    HighestRate = g_engfuncs.pfnCVarGetPointer("sv_maxrate");
    LowestRate = g_engfuncs.pfnCVarGetPointer("sv_minrate");
}

// Kept messages stay: plugin_precache, plugin_init and plugin_cfg have already run.
void MessagesServerActivated() {
    Players.fill(Player());
    const char* const problem = RegisterMessage();
    Disabled = problem != nullptr;
    if (problem) {
        MF_Log("Plugins cannot send data of extended features on this map: %s.", problem);
    }
}

void MessagesServerDeactivate() {
    Players.fill(Player());
    Kept.Clear();
    KeptChecked = false;
    UserMessageId = 0;
    Disabled = false;
}

// The engine drops what a player is sent before the first frame after entering, so nothing is sent anywhere else.
void MessagesStartFrame() {
    if (UserMessageId == 0 || !MapPolicy()) {
        return;
    }
    const int last = LastPlayer();
    int parts = 0;
    int refused = 0; // In a row.
    while (parts < kMaxPartsPerFrame && refused < last) {
        LastServed = LastServed % last + 1;
        if (SendPart(LastServed)) {
            ++parts;
            refused = 0;
        } else {
            ++refused;
        }
    }
}

void MessagesClientConnect(edict_t* entity) {
    if (Player* const player = PlayerOf(entity)) {
        *player = Player();
        player->stage = Stage::Joining;
    }
}

void MessagesClientEnter(edict_t* entity) {
    Player* const player = PlayerOf(entity);
    if (player && player->stage == Stage::Joining) {
        EnterGame(*player);
    }
}

void MessagesClientLeave(edict_t* entity) {
    if (Player* const player = PlayerOf(entity)) {
        *player = Player();
    }
}

void MessagesPlayerDropped(int player) {
    if (player >= 1 && player <= LastPlayer()) {
        Players[player] = Player();
    }
}

bool MessagesClientCommand(edict_t* entity) {
    if (std::string_view(g_engfuncs.pfnCmd_Argv(0)) != kCapsCommand) {
        return false;
    }
    if (Player* const player = PlayerOf(entity)) {
        ReceiveCaps(*player, entity);
    }
    return true;
}
