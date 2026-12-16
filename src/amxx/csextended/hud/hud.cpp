#include "hud_state.h"

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include "feature_hooks.h"

#ifdef snprintf
#undef snprintf
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace {

using namespace cse::hud;
using namespace cse::hud::server;

constexpr int kMaxClients = static_cast<int>(kMaxPlayers);
constexpr int kVariableMessageSize = -1;
constexpr int kInvalidForward = -1;
constexpr std::size_t kErrorBytes = 256;
// Cvar query request ids are 0x20000000-0x3fffffff. Extended stats always sets bit 30 and AMXX's own queries
// count up from small numbers, so replies cannot be mistaken for one another.
constexpr std::uint32_t kRequestTag = 0x20000000u;
constexpr std::uint32_t kRequestMask = 0x1fffffffu;
constexpr char kEnabledValue[] = "1";
constexpr char kDisabledValue[] = "0";
constexpr int kEnableCommandArguments = 2;
// A client can send csehud_enable as often as it likes, and each enable notifies every plugin and replays the HUD,
// so a player's next toggle is honored only this long after the last one.
constexpr float kEnableCommandCooldown = 1.0f;
constexpr char kBombCvar[] = "cse_hud_bomb";
constexpr char kC4TimerCvar[] = "mp_c4timer";
constexpr char kGrenadeClass[] = "grenade";
constexpr char kC4Model[] = "w_c4.mdl";
constexpr char kBombDefused[] = "#Bomb_Defused";
constexpr char kTargetBombed[] = "#Target_Bombed";
// The game sends a defuser one of these with the progress bar; a bar without one is a plugin's.
constexpr const char* kDefuseNotices[] = {"#Defusing_Bomb_With_Defuse_Kit", "#Defusing_Bomb_Without_Defuse_Kit"};
constexpr double kDefuseNoticeSeconds = 0.5;
// AMXX core's team names for Counter-Strike, kept current from TeamInfo messages.
constexpr char kTerroristTeam[] = "TERRORIST";
constexpr char kCounterTerroristTeam[] = "CT";
// HLTV: a player byte and a flags byte; (0, 0) to spectator proxies marks a round restart.
constexpr int kHltvFields = 2;
// BombDrop: three coordinates and then a flag byte that is 1 for a planted bomb.
constexpr int kBombDropFlagField = 3;
constexpr int kBombPlantedFlag = 1;
// A blow time read from gamedata is trusted only this far ahead of the current time.
constexpr double kMaxBlowSeconds = 600.0;
constexpr int kMaxColorComponent = 255;
constexpr cell kMaxFlags = 0xffff;
// Pawn's CseHudTeam_Players: the roster shows the players in a bit mask instead of a team.
constexpr cell kPawnTeamPlayers = 3;
// Roster names, in a light gray readable over dark and bright scenes; cse_hud_roster takes no name color.
constexpr Color kRosterNameColor{235, 232, 226, 255};

// The Pawn constants in csextended.inc mirror these protocol values: keep CseHudAnchor_*, CSE_HUD_* flags,
// CseHudTeam_*, CseHudSide_*, CseHudBar_* and CseHudTimer_* in sync with cse_server_hud.h.
static_assert(static_cast<int>(Anchor::TopLeft) == 0 && static_cast<int>(Anchor::BottomRight) == 8);
static_assert(flag::AlignLeft == 0x0001 && flag::AlignCenter == 0x0002 && flag::AlignRight == 0x0003);
static_assert(flag::FontSmall == 0x0004 && flag::FontLarge == 0x0008 && flag::FontNumbers == 0x000c);
static_assert(flag::Glass == 0x0010 && flag::Outline == 0x0020 && flag::Additive == 0x0040);
static_assert(flag::Vertical == 0x0080 && flag::Reverse == 0x0100 && flag::DimDead == 0x0200);
static_assert(flag::Names == 0x0400 && flag::HideWhenDead == 0x0800 && flag::Shadow == 0x1000);
static_assert(flag::Tenths == 0x2000 && flag::TimerBar == 0x4000 && flag::PlayerMask == 0x8000);
static_assert(static_cast<int>(Team::Auto) == 0 && static_cast<int>(Team::Terrorist) == 1 &&
              static_cast<int>(Team::CounterTerrorist) == 2 && kPawnTeamPlayers == 3);
static_assert(static_cast<int>(Side::Left) == 0 && static_cast<int>(Side::Right) == 1);
static_assert(static_cast<int>(BarMode::Hide) == 2 && static_cast<int>(TimerMode::Text) == 3);

enum class Watched { None, Hltv, BombDrop, BarTime, TextMsg };

// The game message being written, as far as the bomb tracker cares.
struct Watch {
    Watched kind = Watched::None;
    int destination = 0;
    int recipient = 0;
    int field = 0;
    std::array<int, kHltvFields> hltv{};
    bool planted = false;
    bool hasDuration = false;
    int duration = 0;
    bool bombEnded = false;
    bool defuseNotice = false;
};

// A defuse starts once both the progress bar and the "Defusing" notice have reached the player.
struct DefuseSignals {
    double notice = -1.0;
    double bar = -1.0;
    int duration = 0;
};

State Hud;
enginefuncs_t* HookedEngine = nullptr;
int UserMessageId = 0;
int HltvId = 0;
int BombDropId = 0;
int BarTimeId = 0;
int TextMsgId = 0;
int ReadyForward = kInvalidForward;
bool Sending = false;
Watch Current;
std::array<int, kMaxClients + 1> PendingRequest{};
std::array<DefuseSignals, kMaxClients + 1> Defuses{};
// gpGlobals->time from which each player's next csehud_enable is honored; the clock restarts with each map.
std::array<float, kMaxClients + 1> NextEnableCommand{};
// Never reset, so a reply to a query from an earlier map or connection cannot match a new one.
std::uint32_t NextRequest = 0;
// Byte offset of CGrenade::m_flC4Blow from AMXX gamedata; zero when unavailable.
int BlowOffset = 0;
bool BlowTimePending = false;
// mp_c4timer as the game read it at round start; negative when unknown.
double C4Length = -1.0;
cvar_t BombCvar = {const_cast<char*>(kBombCvar), const_cast<char*>("1"), 0, 1.0f, nullptr};

int LastClient() {
    return gpGlobals && gpGlobals->maxClients < kMaxClients ? gpGlobals->maxClients : kMaxClients;
}

bool Playing(int index) {
    return index >= 1 && index <= LastClient() && MF_IsPlayerIngame(index) && !MF_IsPlayerBot(index) &&
        !MF_IsPlayerHLTV(index);
}

Viewer ViewerOf(int index) {
    const char* team = MF_GetPlayerTeam(index);
    if (team && std::strcmp(team, kTerroristTeam) == 0) {
        return Viewer::Terrorist;
    }
    if (team && std::strcmp(team, kCounterTerroristTeam) == 0) {
        return Viewer::CounterTerrorist;
    }
    return Viewer::Spectator;
}

void NotifyReady(int index) {
    if (ReadyForward != kInvalidForward) {
        MF_ExecuteForward(ReadyForward, static_cast<cell>(index));
    }
}

void Enable(int index) {
    PendingRequest[index] = 0;
    if (UserMessageId != 0 && Hud.SetCapable(index, true)) {
        NotifyReady(index);
    }
}

void Disable(int index) {
    PendingRequest[index] = 0;
    Hud.SetCapable(index, false);
}

void RegisterMessage() {
    UserMessageId = 0;
    if (!HookedEngine) {
        MF_Log("Server HUD disabled: Metamod hook table is unavailable");
        return;
    }
    int size = 0;
    UserMessageId = GET_USER_MSG_ID(PLID, kUserMessage, &size);
    if (UserMessageId != 0 && size != kVariableMessageSize) {
        UserMessageId = 0;
        MF_Log("Server HUD disabled: existing %s has incompatible size %d", kUserMessage, size);
        return;
    }
    if (UserMessageId == 0) {
        UserMessageId = HookedEngine->pfnRegUserMsg(kUserMessage, kVariableMessageSize);
    }
    if (UserMessageId == 0) {
        MF_Log("Server HUD disabled: user-message registration failed");
    }
}

void ResolveBlowOffset() {
    BlowOffset = 0;
    IGameConfigManager* manager = MF_GetConfigManager();
    IGameConfig* config = nullptr;
    char error[kErrorBytes] = {};
    if (!manager || !manager->LoadGameConfigFile("common.games", &config, error, sizeof(error)) || !config) {
        MF_Log("Server HUD: gamedata unavailable (%s); bomb timers use mp_c4timer", error);
        return;
    }
    TypeDescription field;
    if (config->GetOffsetByClass("CGrenade", "m_flC4Blow", &field) && field.fieldType == FieldType::FIELD_FLOAT &&
        field.fieldOffset > 0) {
        BlowOffset = field.fieldOffset;
    } else {
        MF_Log("Server HUD: CGrenade::m_flC4Blow offset unavailable; bomb timers use mp_c4timer");
    }
    manager->CloseGameConfigFile(config);
}

// Reads the planted C4's exact blow time. CGrenade::ShootSatchelCharge sets the model and m_flC4Blow before the
// plant's BombDrop message, and this runs on the next frame so the entity is complete either way.
void ResolveBlowTime() {
    if (BlowOffset <= 0 || !Hud.Bomb().planted) {
        return;
    }
    const double now = gpGlobals->time;
    edict_t* entity = nullptr;
    for (;;) {
        entity = g_engfuncs.pfnFindEntityByString(entity, "classname", kGrenadeClass);
        if (!entity || ENTINDEX(entity) == 0) {
            return;
        }
        if (entity->free || !entity->pvPrivateData || !entity->v.model) {
            continue;
        }
        const char* model = STRING(entity->v.model);
        if (!model || !std::strstr(model, kC4Model)) {
            continue;
        }
        const auto* data = static_cast<const char*>(entity->pvPrivateData);
        float blowTime = 0.0f;
        std::memcpy(&blowTime, data + BlowOffset, sizeof(blowTime));
        if (std::isfinite(blowTime) && blowTime > now && blowTime - now <= kMaxBlowSeconds) {
            Hud.SetBlowTime(blowTime);
        }
        return;
    }
}

void RoundStarted() {
    Hud.RoundStart();
    BlowTimePending = false;
    const double length = g_engfuncs.pfnCVarGetFloat(kC4TimerCvar);
    C4Length = length > 0.0 ? length : -1.0;
}

void BombPlanted() {
    // A module loaded mid-map has not seen a round start; the cvar is the best remaining guess.
    const double length = C4Length > 0.0 ? C4Length : g_engfuncs.pfnCVarGetFloat(kC4TimerCvar);
    Hud.Plant(gpGlobals->time, length);
    BlowTimePending = BlowOffset > 0;
}

void ConfirmDefuse(int index) {
    DefuseSignals& signals = Defuses[index];
    if (signals.bar < 0.0 || signals.notice < 0.0 || std::fabs(signals.bar - signals.notice) > kDefuseNoticeSeconds) {
        return;
    }
    if (Hud.Bomb().planted && ViewerOf(index) == Viewer::CounterTerrorist && MF_IsPlayerAlive(index)) {
        Hud.StartDefuse(index, signals.bar, signals.duration);
    }
    signals = {};
}

void BarTimeSent(int index, int duration) {
    if (index < 1 || index > LastClient()) {
        return;
    }
    if (duration <= 0) {
        Defuses[index].bar = -1.0;
        Hud.StopDefuse(index);
        return;
    }
    Defuses[index].bar = gpGlobals->time;
    Defuses[index].duration = duration;
    ConfirmDefuse(index);
}

void DefuseNoticeSent(int index) {
    if (index < 1 || index > LastClient()) {
        return;
    }
    Defuses[index].notice = gpGlobals->time;
    ConfirmDefuse(index);
}

void FinishWatch() {
    const Watch watch = Current;
    Current = {};
    switch (watch.kind) {
        case Watched::Hltv:
            if (watch.destination == MSG_SPEC && watch.field == kHltvFields && watch.hltv[0] == 0 &&
                watch.hltv[1] == 0) {
                RoundStarted();
            }
            break;
        case Watched::BombDrop:
            if (watch.destination == MSG_ALL && watch.planted) {
                BombPlanted();
            }
            break;
        case Watched::BarTime:
            if ((watch.destination == MSG_ONE || watch.destination == MSG_ONE_UNRELIABLE) && watch.hasDuration) {
                BarTimeSent(watch.recipient, watch.duration);
            }
            break;
        case Watched::TextMsg:
            if (watch.bombEnded) {
                Hud.BombEnded();
                BlowTimePending = false;
            }
            if (watch.defuseNotice && (watch.destination == MSG_ONE || watch.destination == MSG_ONE_UNRELIABLE)) {
                DefuseNoticeSent(watch.recipient);
            }
            break;
        case Watched::None:
            break;
    }
}

void Send(edict_t* entity, const Bytes& bytes) {
    Sending = true;
    HookedEngine->pfnMessageBegin(MSG_ONE, UserMessageId, nullptr, entity);
    for (const auto byte : bytes) {
        HookedEngine->pfnWriteByte(byte);
    }
    HookedEngine->pfnMessageEnd();
    Sending = false;
}

// Natives.

bool HasArguments(AMX* amx, const cell* params, int count) {
    if (params[0] < static_cast<cell>(count * sizeof(cell))) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Expected %d arguments", count);
        return false;
    }
    return true;
}

// Accepts player zero and connected network players; an out-of-range index is an error, while a player who is not
// in game, a bot or an HLTV proxy quietly fails.
bool ReadPlayer(AMX* amx, cell value, int& player) {
    if (value < kAllPlayers || value > LastClient()) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid player index %d", static_cast<int>(value));
        return false;
    }
    player = static_cast<int>(value);
    return player == kAllPlayers || Playing(player);
}

bool ReadElementId(AMX* amx, cell value, std::uint8_t& id) {
    if (value < 0 || value >= static_cast<cell>(kElementsPerLayer)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid element %d (0 to %u)", static_cast<int>(value),
                    kElementsPerLayer - 1);
        return false;
    }
    id = static_cast<std::uint8_t>(value);
    return true;
}

bool ReadCoordinate(AMX* amx, cell value, std::int16_t& out) {
    if (value < -kMaxCoordinate || value > kMaxCoordinate) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Coordinate %d is outside -%d to %d", static_cast<int>(value),
                    kMaxCoordinate, kMaxCoordinate);
        return false;
    }
    out = static_cast<std::int16_t>(value);
    return true;
}

bool ReadSize(AMX* amx, cell value, std::uint16_t& out) {
    if (value < 0 || value > kMaxCoordinate) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Size %d is outside 0 to %d", static_cast<int>(value), kMaxCoordinate);
        return false;
    }
    out = static_cast<std::uint16_t>(value);
    return true;
}

bool ReadFlags(AMX* amx, cell value, std::uint16_t& out) {
    if (value < 0 || value > kMaxFlags) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid flags %d", static_cast<int>(value));
        return false;
    }
    out = static_cast<std::uint16_t>(value);
    return true;
}

std::uint8_t ColorComponent(cell value) {
    if (value < 0) {
        return 0;
    }
    return static_cast<std::uint8_t>(value > kMaxColorComponent ? kMaxColorComponent : value);
}

Color ReadColor(AMX* amx, cell address) {
    const cell* values = MF_GetAmxAddr(amx, address);
    return {ColorComponent(values[0]), ColorComponent(values[1]), ColorComponent(values[2]), ColorComponent(values[3])};
}

std::string ReadString(AMX* amx, cell address, int buffer) {
    int length = 0;
    const char* text = MF_GetAmxString(amx, address, buffer, &length);
    return text && length > 0 ? std::string(text, static_cast<std::size_t>(length)) : std::string();
}

bool ReadSeconds(AMX* amx, cell value, double& seconds) {
    seconds = amx_ctof(value);
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > kMaxTimerSeconds) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Seconds must be 0 to %.0f", kMaxTimerSeconds);
        return false;
    }
    return true;
}

// Reads the arguments every element native starts with: player, element, anchor, x, y.
bool ReadHeader(AMX* amx, const cell* params, int count, ElementType type, int& player, Element& element) {
    if (!HasArguments(amx, params, count) || !ReadPlayer(amx, params[1], player) ||
        !ReadElementId(amx, params[2], element.id)) {
        return false;
    }
    if (params[3] < 0 || params[3] >= static_cast<cell>(Anchor::Count)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid anchor %d", static_cast<int>(params[3]));
        return false;
    }
    element.type = type;
    element.anchor = static_cast<Anchor>(params[3]);
    return ReadCoordinate(amx, params[4], element.x) && ReadCoordinate(amx, params[5], element.y);
}

// True when stored and, for a player, that player's client shows server HUD elements.
cell Shown(int player) {
    return player == kAllPlayers || Hud.Capable(player);
}

cell Commit(AMX* amx, int player, Element element, double end = 0.0) {
    if (!Hud.SetElement(player, std::move(element), end)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid server HUD element");
        return 0;
    }
    return Shown(player);
}

// Panel, avatar and roster outlines: a visible outline color turns the outline on.
void ApplyOutline(Element& element, const Color& outline) {
    element.color2 = outline;
    if (outline.a != 0) {
        element.flags = static_cast<std::uint16_t>(element.flags | flag::Outline);
    }
}

// cse_hud_supported(player)
cell AMX_NATIVE_CALL Supported(AMX* amx, cell* params) {
    if (!HasArguments(amx, params, 1)) {
        return 0;
    }
    if (params[1] < 1 || params[1] > LastClient()) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid player index %d", static_cast<int>(params[1]));
        return 0;
    }
    const int player = static_cast<int>(params[1]);
    return Playing(player) && Hud.Capable(player);
}

// cse_hud_panel(player, element, anchor, x, y, width, height, const color[4], flags, const outline[4])
cell AMX_NATIVE_CALL Panel(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 10, ElementType::Panel, player, element) ||
        !ReadSize(amx, params[6], element.width) || !ReadSize(amx, params[7], element.height) ||
        !ReadFlags(amx, params[9], element.flags)) {
        return 0;
    }
    element.color = ReadColor(amx, params[8]);
    ApplyOutline(element, ReadColor(amx, params[10]));
    return Commit(amx, player, std::move(element));
}

// cse_hud_text(player, element, anchor, x, y, const text[], const color[4], flags, width)
cell AMX_NATIVE_CALL Text(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 9, ElementType::Text, player, element) || !ReadFlags(amx, params[8], element.flags) ||
        !ReadSize(amx, params[9], element.width)) {
        return 0;
    }
    element.text = CleanText(ReadString(amx, params[6], 0), kMaxTextBytes);
    if (element.text.empty()) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Text is empty; use cse_hud_remove to remove an element");
        return 0;
    }
    element.color = ReadColor(amx, params[7]);
    return Commit(amx, player, std::move(element));
}

// cse_hud_image(player, element, anchor, x, y, width, height, const image[], const color[4], flags)
cell AMX_NATIVE_CALL Image(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 10, ElementType::Image, player, element) ||
        !ReadSize(amx, params[6], element.width) || !ReadSize(amx, params[7], element.height) ||
        !ReadFlags(amx, params[10], element.flags)) {
        return 0;
    }
    element.text = ReadString(amx, params[8], 0);
    if (!IsImagePath(element.text)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid image path \"%s\"", element.text.c_str());
        return 0;
    }
    element.color = ReadColor(amx, params[9]);
    return Commit(amx, player, std::move(element));
}

// cse_hud_bar(player, element, anchor, x, y, width, height, Float:fraction, const color[4], const track[4], flags)
cell AMX_NATIVE_CALL Bar(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 11, ElementType::Bar, player, element) ||
        !ReadSize(amx, params[6], element.width) || !ReadSize(amx, params[7], element.height) ||
        !ReadFlags(amx, params[11], element.flags)) {
        return 0;
    }
    const double fraction = amx_ctof(params[8]);
    if (std::isnan(fraction)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Bar fraction is not a number");
        return 0;
    }
    const double clamped = fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction);
    element.value = static_cast<std::int32_t>(std::lround(clamped * kFractionScale));
    element.color = ReadColor(amx, params[9]);
    element.color2 = ReadColor(amx, params[10]);
    return Commit(amx, player, std::move(element));
}

// cse_hud_timer(player, element, anchor, x, y, Float:seconds, const color[4], flags, width, height,
//               const track[4])
cell AMX_NATIVE_CALL Timer(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    double seconds = 0.0;
    if (!ReadHeader(amx, params, 11, ElementType::Timer, player, element) || !ReadSeconds(amx, params[6], seconds) ||
        !ReadFlags(amx, params[8], element.flags) || !ReadSize(amx, params[9], element.width) ||
        !ReadSize(amx, params[10], element.height)) {
        return 0;
    }
    element.color = ReadColor(amx, params[7]);
    element.color2 = ReadColor(amx, params[11]);
    return Commit(amx, player, std::move(element), gpGlobals->time + seconds);
}

// cse_hud_avatar(player, element, anchor, x, y, size, target, flags, const outline[4])
cell AMX_NATIVE_CALL Avatar(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 9, ElementType::Avatar, player, element) ||
        !ReadSize(amx, params[6], element.width) || !ReadFlags(amx, params[8], element.flags)) {
        return 0;
    }
    if (params[7] < 1 || params[7] > static_cast<cell>(kMaxPlayers)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid avatar player %d", static_cast<int>(params[7]));
        return 0;
    }
    element.height = element.width;
    element.value = static_cast<std::int32_t>(params[7]);
    ApplyOutline(element, ReadColor(amx, params[9]));
    return Commit(amx, player, std::move(element));
}

// cse_hud_roster(player, element, anchor, x, y, size, slots, CseHudTeam:team, flags, players, const outline[4])
cell AMX_NATIVE_CALL Roster(AMX* amx, cell* params) {
    int player = 0;
    Element element;
    if (!ReadHeader(amx, params, 11, ElementType::Roster, player, element) ||
        !ReadSize(amx, params[6], element.width) || !ReadFlags(amx, params[9], element.flags)) {
        return 0;
    }
    if (params[7] < 1 || params[7] > kMaxRosterSlots) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Roster slots must be 1 to %d", kMaxRosterSlots);
        return 0;
    }
    element.height = static_cast<std::uint16_t>(params[7]);
    element.flags = static_cast<std::uint16_t>(element.flags & ~flag::PlayerMask);
    const cell team = params[8];
    if (team == kPawnTeamPlayers) {
        element.flags = static_cast<std::uint16_t>(element.flags | flag::PlayerMask);
        element.value = static_cast<std::int32_t>(params[10]);
    } else if (team == static_cast<cell>(Team::Terrorist) || team == static_cast<cell>(Team::CounterTerrorist)) {
        element.value = static_cast<std::int32_t>(team);
    } else {
        MF_LogError(amx, AMX_ERR_NATIVE, "Roster team must be Terrorist, CounterTerrorist or Players");
        return 0;
    }
    element.color = kRosterNameColor;
    ApplyOutline(element, ReadColor(amx, params[11]));
    return Commit(amx, player, std::move(element));
}

// cse_hud_remove(player, element)
cell AMX_NATIVE_CALL Remove(AMX* amx, cell* params) {
    int player = 0;
    std::uint8_t id = 0;
    if (!HasArguments(amx, params, 2) || !ReadPlayer(amx, params[1], player) || !ReadElementId(amx, params[2], id)) {
        return 0;
    }
    return Hud.RemoveElement(player, id);
}

// cse_hud_clear(player)
cell AMX_NATIVE_CALL Clear(AMX* amx, cell* params) {
    int player = 0;
    if (!HasArguments(amx, params, 1) || !ReadPlayer(amx, params[1], player)) {
        return 0;
    }
    Hud.ClearLayer(player);
    return 1;
}

// cse_hud_scorebar(player, CseHudBarMode:mode, CseHudTimerMode:timer, Float:seconds, const text[])
cell AMX_NATIVE_CALL ScoreBar(AMX* amx, cell* params) {
    int player = 0;
    double seconds = 0.0;
    if (!HasArguments(amx, params, 5) || !ReadPlayer(amx, params[1], player) ||
        !ReadSeconds(amx, params[4], seconds)) {
        return 0;
    }
    if (params[2] < 0 || params[2] >= static_cast<cell>(BarMode::Count) || params[3] < 0 ||
        params[3] >= static_cast<cell>(TimerMode::Count)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid score bar mode %d or timer mode %d", static_cast<int>(params[2]),
                    static_cast<int>(params[3]));
        return 0;
    }
    BarState bar;
    bar.mode = static_cast<BarMode>(params[2]);
    bar.timer = static_cast<TimerMode>(params[3]);
    bar.timerText = CleanText(ReadString(amx, params[5], 0), kMaxTimerTextBytes);
    if (!Hud.SetBar(player, std::move(bar), gpGlobals->time + seconds)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid score bar arguments");
        return 0;
    }
    return Shown(player);
}

// cse_hud_scorebar_side(player, CseHudSide:side, CseHudTeam:team, const label[], const color[3], score, alive,
//                       total, const icon[])
cell AMX_NATIVE_CALL ScoreBarSide(AMX* amx, cell* params) {
    int player = 0;
    if (!HasArguments(amx, params, 9) || !ReadPlayer(amx, params[1], player)) {
        return 0;
    }
    if (params[2] < 0 || params[2] >= static_cast<cell>(Side::Count)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid score bar side %d", static_cast<int>(params[2]));
        return 0;
    }
    if (params[3] < 0 || params[3] > static_cast<cell>(Team::CounterTerrorist)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Score bar team must be Auto, Terrorist or CounterTerrorist");
        return 0;
    }
    SideState side;
    side.side = static_cast<Side>(params[2]);
    side.team = static_cast<Team>(params[3]);
    side.label = CleanText(ReadString(amx, params[4], 0), kMaxLabelBytes);
    if (!side.label.empty()) {
        side.fields |= field::Label;
    }
    const cell* color = MF_GetAmxAddr(amx, params[5]);
    if (color[0] >= 0) {
        side.fields |= field::Color;
        side.color = {ColorComponent(color[0]), ColorComponent(color[1]), ColorComponent(color[2]),
                      static_cast<std::uint8_t>(kMaxColorComponent)};
    }
    constexpr cell kMaxScore = 32767;
    if (params[6] >= 0) {
        side.fields |= field::Score;
        side.score = static_cast<std::int16_t>(params[6] > kMaxScore ? kMaxScore : params[6]);
    }
    const auto readCount = [&](cell value, std::uint8_t bit, std::uint8_t& count) {
        if (value < 0) {
            return true;
        }
        if (value > static_cast<cell>(kMaxPlayers)) {
            MF_LogError(amx, AMX_ERR_NATIVE, "Player counts must be 0 to %u", kMaxPlayers);
            return false;
        }
        side.fields |= bit;
        count = static_cast<std::uint8_t>(value);
        return true;
    };
    if (!readCount(params[7], field::Alive, side.alive) || !readCount(params[8], field::Total, side.total)) {
        return 0;
    }
    side.icon = ReadString(amx, params[9], 1);
    if (!side.icon.empty()) {
        if (!IsImagePath(side.icon)) {
            MF_LogError(amx, AMX_ERR_NATIVE, "Invalid icon path \"%s\"", side.icon.c_str());
            return 0;
        }
        side.fields |= field::Icon;
    }
    if (!Hud.SetSide(player, side)) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid score bar side arguments");
        return 0;
    }
    return Shown(player);
}

// cse_hud_scorebar_reset(player)
cell AMX_NATIVE_CALL ScoreBarReset(AMX* amx, cell* params) {
    int player = 0;
    if (!HasArguments(amx, params, 1) || !ReadPlayer(amx, params[1], player)) {
        return 0;
    }
    Hud.ResetBar(player);
    return 1;
}

AMX_NATIVE_INFO Natives[] = {
    {"cse_hud_supported", Supported},
    {"cse_hud_panel", Panel},
    {"cse_hud_text", Text},
    {"cse_hud_image", Image},
    {"cse_hud_bar", Bar},
    {"cse_hud_timer", Timer},
    {"cse_hud_avatar", Avatar},
    {"cse_hud_roster", Roster},
    {"cse_hud_remove", Remove},
    {"cse_hud_clear", Clear},
    {"cse_hud_scorebar", ScoreBar},
    {"cse_hud_scorebar_side", ScoreBarSide},
    {"cse_hud_scorebar_reset", ScoreBarReset},
    {nullptr, nullptr},
};

} // namespace

void HudAttach() {
    MF_AddNatives(Natives);
    g_engfuncs.pfnCVarRegister(&BombCvar);
    GET_HOOK_TABLES(PLID, &HookedEngine, nullptr, nullptr);
    ResolveBlowOffset();
}

void HudPluginsLoaded() {
    ReadyForward = MF_RegisterForward("cse_hud_ready", ET_IGNORE, FP_CELL, FP_DONE);
}

void HudPluginsUnloading() {
    ReadyForward = kInvalidForward;
}

void HudServerActivate() {
    Hud.Reset();
    PendingRequest = {};
    Defuses = {};
    NextEnableCommand = {};
    Current = {};
    C4Length = -1.0;
    BlowTimePending = false;
    // Register before AMXX's post-activation plugin_init callbacks can look up the id.
    RegisterMessage();
}

void HudServerActivated() {
    HltvId = GET_USER_MSG_ID(PLID, "HLTV", nullptr);
    BombDropId = GET_USER_MSG_ID(PLID, "BombDrop", nullptr);
    BarTimeId = GET_USER_MSG_ID(PLID, "BarTime", nullptr);
    TextMsgId = GET_USER_MSG_ID(PLID, "TextMsg", nullptr);
}

void HudServerDeactivate() {
    Hud.Reset();
    PendingRequest = {};
    Defuses = {};
    NextEnableCommand = {};
    Current = {};
    UserMessageId = 0;
    HltvId = 0;
    BombDropId = 0;
    BarTimeId = 0;
    TextMsgId = 0;
    C4Length = -1.0;
    BlowTimePending = false;
}

void HudStartFrame() {
    const double now = gpGlobals->time;
    Hud.SetBombEnabled(BombCvar.value != 0.0f);
    if (BlowTimePending) {
        BlowTimePending = false;
        ResolveBlowTime();
    }
    Hud.Advance(now);
    if (UserMessageId == 0 || !HookedEngine) {
        return;
    }
    const int last = LastClient();
    for (int index = 1; index <= last; ++index) {
        if (!Hud.Capable(index) || !Playing(index)) {
            continue;
        }
        edict_t* entity = MF_GetPlayerEdict(index);
        if (!entity || entity->free) {
            continue;
        }
        for (const auto& bytes : Hud.Tick(index, now, ViewerOf(index))) {
            Send(entity, bytes);
        }
    }
}

void HudClientEnter(edict_t* entity) {
    const int index = ENTINDEX(entity);
    if (index < 1 || index > LastClient()) {
        return;
    }
    // Disconnects and map changes already emptied the slot; keep what plugins set from client_putinserver.
    Disable(index);
    if (UserMessageId == 0 || !g_engfuncs.pfnQueryClientCvarValue2 ||
        (entity->v.flags & (FL_FAKECLIENT | FL_PROXY)) != 0) {
        return;
    }
    const int request = static_cast<int>(kRequestTag | (++NextRequest & kRequestMask));
    PendingRequest[index] = request;
    g_engfuncs.pfnQueryClientCvarValue2(entity, kEnableCvar, request);
}

void HudClientLeave(edict_t* entity) {
    const int index = ENTINDEX(entity);
    if (index >= 1 && index <= LastClient()) {
        Hud.Disconnect(index);
        PendingRequest[index] = 0;
        Defuses[index] = {};
        NextEnableCommand[index] = 0.0f;
    }
}

bool HudClientCommand(edict_t* entity) {
    if (std::strcmp(g_engfuncs.pfnCmd_Argv(0), kEnableCommand) != 0) {
        return false;
    }
    const int index = ENTINDEX(entity);
    if (g_engfuncs.pfnCmd_Argc() != kEnableCommandArguments || !Playing(index) ||
        gpGlobals->time < NextEnableCommand[index]) {
        return true;
    }
    NextEnableCommand[index] = gpGlobals->time + kEnableCommandCooldown;
    const char* value = g_engfuncs.pfnCmd_Argv(1);
    if (std::strcmp(value, kEnabledValue) == 0) {
        Enable(index);
    } else if (std::strcmp(value, kDisabledValue) == 0) {
        Disable(index);
    }
    return true;
}

void HudCvarReply(const edict_t* entity, int request, const char* name, const char* value) {
    const int index = ENTINDEX(entity);
    if (request == 0 || index < 1 || index > LastClient() || request != PendingRequest[index] || !name || !value ||
        std::strcmp(name, kEnableCvar) != 0) {
        return;
    }
    if (std::strcmp(value, kEnabledValue) == 0 && Playing(index)) {
        Enable(index);
    } else {
        Disable(index);
    }
}

void HudMessageBegin(int destination, int type, edict_t* entity) {
    Current = {};
    if (Sending || type == 0) {
        return;
    }
    if (type == HltvId) {
        Current.kind = Watched::Hltv;
    } else if (type == BombDropId) {
        Current.kind = Watched::BombDrop;
    } else if (type == BarTimeId) {
        Current.kind = Watched::BarTime;
    } else if (type == TextMsgId) {
        Current.kind = Watched::TextMsg;
    } else {
        return;
    }
    Current.destination = destination;
    Current.recipient = entity ? ENTINDEX(entity) : 0;
}

void HudMessageEnd() {
    if (!Sending) {
        FinishWatch();
    }
}

void HudWriteByte(int value) {
    if (Current.kind == Watched::None) {
        return;
    }
    const int field = Current.field++;
    if (Current.kind == Watched::Hltv && field < kHltvFields) {
        Current.hltv[field] = value;
    } else if (Current.kind == Watched::BombDrop && field == kBombDropFlagField) {
        Current.planted = value == kBombPlantedFlag;
    }
}

void HudWriteShort(int value) {
    if (Current.kind == Watched::None) {
        return;
    }
    const int field = Current.field++;
    if (Current.kind == Watched::BarTime && field == 0) {
        Current.hasDuration = true;
        Current.duration = value;
    }
}

void HudWriteCoord(float) {
    if (Current.kind != Watched::None) {
        ++Current.field;
    }
}

void HudWriteString(const char* text) {
    if (Current.kind == Watched::None) {
        return;
    }
    ++Current.field;
    if (Current.kind != Watched::TextMsg || !text) {
        return;
    }
    if (std::strcmp(text, kBombDefused) == 0 || std::strcmp(text, kTargetBombed) == 0) {
        Current.bombEnded = true;
    }
    for (const char* notice : kDefuseNotices) {
        if (std::strcmp(text, notice) == 0) {
            Current.defuseNotice = true;
        }
    }
}
