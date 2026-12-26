// Runs the real Half-Life server code against an engine made of recording callbacks. The engine here
// applies the message limits of the real one: exceeding them ends the game there and fails the test here.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "player.h"
#include "saverestore.h"
#include "gamerules.h"
#include "teamplay_gamerules.h"
#include "monsterevent.h"
#include "studio.h"
#include "animation.h"
#include "monsters.h"
#include "nodes.h"
#include "doors.h"
#include "game.h"

#undef min
#undef max

extern enginefuncs_t g_engfuncs;
extern int gmsgSayText;
extern int gmsgHudText;
extern int gmsgTeamNames;
extern int g_teamplay;
extern cvar_t allow_spectators;
void LinkUserMessages();
void ClientCommand(edict_t *entity);
char *COM_Parse(char *data);
int COM_TokenWaiting(char *buffer);
void ExtractCommandString(char *rules, char *commands);
int BuildChangeList(LEVELLIST *levels, int maxLevels);
void SENTENCEG_Init();
int SENTENCEG_GetIndex(const char *group);
int USENTENCEG_Pick(int group, char *found);
int USENTENCEG_PickSequential(int group, char *found, int pick, int reset);
void SENTENCEG_Stop(edict_t *entity, int group, int pick);
void PlayCDTrack(int track);

extern "C" void monster_hevsuit_dead(entvars_t *pev);
extern "C" void monster_barney_dead(entvars_t *pev);
extern "C" void monster_hgrunt_dead(entvars_t *pev);
extern "C" void monster_scientist_dead(entvars_t *pev);
extern "C" void func_door(entvars_t *pev);
extern "C" void func_tank(entvars_t *pev);
extern "C" void multi_manager(entvars_t *pev);
extern "C" void multisource(entvars_t *pev);
extern "C" void trigger_changelevel(entvars_t *pev);
extern "C" void trigger_relay(entvars_t *pev);
extern "C" void info_landmark(entvars_t *pev);
extern "C" void info_player_deathmatch(entvars_t *pev);

namespace {

constexpr int MaxPlayers = 32;
constexpr int EdictCount = 1024;
constexpr int FirstUserMessage = 64;
constexpr int LastUserMessage = 255;
constexpr std::size_t UserMessageLimit = 192;
constexpr std::size_t MessageBufferLimit = 512;

struct Message {
    int destination = 0;
    int type = 0;
    std::vector<std::uint8_t> bytes;
};

char StringBase[1] = {};
globalvars_t Globals;
std::array<edict_t, EdictCount> Edicts;
std::array<std::string, MaxPlayers + 1> Models;
std::map<std::string, std::string> Files;
std::map<std::string, std::string> Cvars;
std::map<std::string, int> MessageIds;
std::map<int, int> MessageSizes;
std::vector<Message> Sent;
std::vector<std::string> Arguments;
char ArgumentText[256];
std::string LoggedText;
std::string ConsoleText;
std::string LevelChange;
Message Current;
std::vector<std::string> StoppedSounds;

void Expect(bool condition, const char *text) {
    if (!condition) {
        std::fprintf(stderr, "check failed: %s\n", text);
        std::exit(1);
    }
}

#define CHECK(...) Expect((__VA_ARGS__), #__VA_ARGS__)

// Default for every callback a test does not need.
std::intptr_t Nothing() {
    return 0;
}

string_t AllocString(const char *text) {
    char *copy = static_cast<char *>(std::malloc(std::strlen(text) + 1));
    std::strcpy(copy, text);
    return CseStringOffset(StringBase, copy);
}

int RegisterMessage(const char *name, int size) {
    if (const auto known = MessageIds.find(name); known != MessageIds.end() && known->first != "Logo") {
        return known->second;
    }
    static int next = FirstUserMessage;
    if (next > LastUserMessage) {
        return 0;
    }
    MessageIds[name] = next;
    MessageSizes[next] = size;
    return next++;
}

void MessageBegin(int destination, int type, const float *, edict_t *) {
    CHECK(type != 0);
    Current = {destination, type, {}};
}

void MessageEnd() {
    if (const auto size = MessageSizes.find(Current.type); size != MessageSizes.end()) {
        if (size->second == -1) {
            CHECK(Current.bytes.size() <= UserMessageLimit);
        } else {
            CHECK(Current.bytes.size() == static_cast<std::size_t>(size->second));
        }
    }
    Sent.push_back(Current);
}

void WriteBytes(std::int64_t value, int count) {
    for (int byte = 0; byte < count; ++byte) {
        Current.bytes.push_back(static_cast<std::uint8_t>(value >> (byte * 8)));
    }
    CHECK(Current.bytes.size() <= MessageBufferLimit);
}

void WriteByte(int value) {
    WriteBytes(value, 1);
}

void WriteShort(int value) {
    WriteBytes(value, 2);
}

void WriteLong(int value) {
    WriteBytes(value, 4);
}

void WriteCoord(float value) {
    WriteBytes(static_cast<int>(value * 8), 2);
}

void WriteString(const char *text) {
    for (const char *character = text; *character; ++character) {
        Current.bytes.push_back(static_cast<std::uint8_t>(*character));
    }
    Current.bytes.push_back(0);
    CHECK(Current.bytes.size() <= MessageBufferLimit);
}

edict_t *EntityOfIndex(int index) {
    return index >= 0 && index < EdictCount ? &Edicts[index] : nullptr;
}

int IndexOfEntity(const edict_t *entity) {
    return entity ? static_cast<int>(entity - Edicts.data()) : 0;
}

edict_t *EntityOfOffset(EOFFSET offset) {
    return reinterpret_cast<edict_t *>(reinterpret_cast<char *>(Edicts.data()) + offset);
}

EOFFSET OffsetOfEntity(const edict_t *entity) {
    return static_cast<EOFFSET>(reinterpret_cast<const char *>(entity) - reinterpret_cast<const char *>(Edicts.data()));
}

entvars_t *VarsOfEntity(edict_t *entity) {
    return &entity->v;
}

edict_t *EntityOfVars(entvars_t *vars) {
    return vars->pContainingEntity;
}

void *AllocPrivateData(edict_t *entity, size_t bytes) {
    entity->pvPrivateData = std::calloc(1, bytes);
    return entity->pvPrivateData;
}

void *PrivateData(edict_t *entity) {
    return entity->pvPrivateData;
}

edict_t *FindByString(edict_t *start, const char *field, const char *value) {
    for (int index = start ? IndexOfEntity(start) + 1 : 1; index < EdictCount; ++index) {
        const edict_t &entity = Edicts[index];
        string_t text = 0;
        if (std::strcmp(field, "classname") == 0) {
            text = entity.v.classname;
        } else if (std::strcmp(field, "targetname") == 0) {
            text = entity.v.targetname;
        }
        if (!entity.free && text && std::strcmp(CseStringAddress(StringBase, text), value) == 0) {
            return &Edicts[index];
        }
    }
    return &Edicts[0];
}

edict_t *EntitiesInPvs(edict_t *) {
    edict_t *chain = &Edicts[0];
    for (int index = 1; index < EdictCount; ++index) {
        if (!Edicts[index].free) {
            Edicts[index].v.chain = chain;
            chain = &Edicts[index];
        }
    }
    return chain;
}

void Alert(ALERT_TYPE type, char *format, ...) {
    char text[4096];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    (type == at_logged ? LoggedText : ConsoleText) += text;
}

const char *CvarString(const char *name) {
    return Cvars[name].c_str();
}

float CvarFloat(const char *name) {
    return static_cast<float>(std::atof(Cvars[name].c_str()));
}

const char *CommandArguments() {
    return ArgumentText;
}

const char *CommandArgument(int index) {
    return index < static_cast<int>(Arguments.size()) ? Arguments[index].c_str() : "";
}

int CommandArgumentCount() {
    return static_cast<int>(Arguments.size());
}

int32 RandomLong(int32 low, int32) {
    return low;
}

float RandomFloat(float low, float) {
    return low;
}

byte *LoadFile(char *name, int *length) {
    const auto file = Files.find(name);
    if (file == Files.end()) {
        *length = 0;
        return nullptr;
    }
    *length = static_cast<int>(file->second.size());
    byte *data = static_cast<byte *>(std::malloc(file->second.size() + 1));
    std::memcpy(data, file->second.c_str(), file->second.size() + 1);
    return data;
}

char *InfoBuffer(edict_t *entity) {
    return Models[IndexOfEntity(entity)].data();
}

// The tests keep only the model in a player's info buffer.
char *InfoValue(char *buffer, char *key) {
    static char empty[1] = {};
    return std::strcmp(key, "model") == 0 ? buffer : empty;
}

void SetClientInfo(int client, char *, char *key, char *value) {
    if (std::strcmp(key, "model") == 0) {
        Models[client] = value;
    }
}

int MapValid(char *name) {
    return Files.count(std::string("maps/") + name + ".bsp") != 0;
}

void ChangeLevel(char *map, char *) {
    LevelChange = map;
}

const char *EmptyString() {
    return "";
}

const char *AuthId(edict_t *) {
    return "ID";
}

void StopSound(edict_t *, int, const char *sample, float, float, int, int) {
    StoppedSounds.emplace_back(sample);
}

void TraceNothing(const float *, const float *end, int, edict_t *, TraceResult *result) {
    std::memset(static_cast<void *>(result), 0, sizeof(*result));
    result->flFraction = 1.0f;
    std::memcpy(&result->vecEndPos, end, sizeof(result->vecEndPos));
}

void StartEngine() {
    std::array<std::intptr_t (*)(), sizeof(enginefuncs_t) / sizeof(void *)> callbacks;
    callbacks.fill(Nothing);
    std::memcpy(static_cast<void *>(&g_engfuncs), callbacks.data(), sizeof(g_engfuncs));
    g_engfuncs.pfnAllocString = AllocString;
    g_engfuncs.pfnRegUserMsg = RegisterMessage;
    g_engfuncs.pfnMessageBegin = MessageBegin;
    g_engfuncs.pfnMessageEnd = MessageEnd;
    g_engfuncs.pfnWriteByte = WriteByte;
    g_engfuncs.pfnWriteChar = WriteByte;
    g_engfuncs.pfnWriteShort = WriteShort;
    g_engfuncs.pfnWriteLong = WriteLong;
    g_engfuncs.pfnWriteCoord = WriteCoord;
    g_engfuncs.pfnWriteString = WriteString;
    g_engfuncs.pfnWriteEntity = WriteShort;
    g_engfuncs.pfnPEntityOfEntIndex = EntityOfIndex;
    g_engfuncs.pfnIndexOfEdict = IndexOfEntity;
    g_engfuncs.pfnPEntityOfEntOffset = EntityOfOffset;
    g_engfuncs.pfnEntOffsetOfPEntity = OffsetOfEntity;
    g_engfuncs.pfnGetVarsOfEnt = VarsOfEntity;
    g_engfuncs.pfnFindEntityByVars = EntityOfVars;
    g_engfuncs.pfnPvAllocEntPrivateData = AllocPrivateData;
    g_engfuncs.pfnPvEntPrivateData = PrivateData;
    g_engfuncs.pfnFindEntityByString = FindByString;
    g_engfuncs.pfnEntitiesInPVS = EntitiesInPvs;
    g_engfuncs.pfnAlertMessage = Alert;
    g_engfuncs.pfnCVarGetString = CvarString;
    g_engfuncs.pfnCVarGetFloat = CvarFloat;
    g_engfuncs.pfnCmd_Args = CommandArguments;
    g_engfuncs.pfnCmd_Argv = CommandArgument;
    g_engfuncs.pfnCmd_Argc = CommandArgumentCount;
    g_engfuncs.pfnRandomLong = RandomLong;
    g_engfuncs.pfnRandomFloat = RandomFloat;
    g_engfuncs.pfnLoadFileForMe = LoadFile;
    g_engfuncs.pfnFreeFile = std::free;
    g_engfuncs.pfnGetInfoKeyBuffer = InfoBuffer;
    g_engfuncs.pfnInfoKeyValue = InfoValue;
    g_engfuncs.pfnSetClientKeyValue = SetClientInfo;
    g_engfuncs.pfnIsMapValid = MapValid;
    g_engfuncs.pfnChangeLevel = ChangeLevel;
    g_engfuncs.pfnGetPlayerAuthId = AuthId;
    g_engfuncs.pfnGetPhysicsInfoString = [](const edict_t *) { return EmptyString(); };
    g_engfuncs.pfnEmitSound = StopSound;
    g_engfuncs.pfnTraceLine = TraceNothing;

    std::memset(static_cast<void *>(&Globals), 0, sizeof(Globals));
    Globals.pStringBase = StringBase;
    Globals.maxClients = MaxPlayers;
    Globals.maxEntities = EdictCount;
    Globals.time = 10.0f;
    Globals.mapname = AllocString("testmap");
    gpGlobals = &Globals;
    for (edict_t &entity : Edicts) {
        std::memset(static_cast<void *>(&entity), 0, sizeof(entity));
        entity.free = TRUE;
        entity.v.pContainingEntity = &entity;
    }
    Edicts[0].free = FALSE;
    LinkUserMessages();
}

entvars_t *CreateEntity(int index, const char *className) {
    edict_t &entity = Edicts[index];
    entity.free = FALSE;
    entity.v.classname = AllocString(className);
    return &entity.v;
}

CBasePlayer *CreatePlayer(int index, const std::string &name, const std::string &model) {
    entvars_t *vars = CreateEntity(index, "player");
    vars->netname = AllocString(name.c_str());
    vars->flags = FL_CLIENT;
    Models[index] = model;
    return GetClassPtr(reinterpret_cast<CBasePlayer *>(vars));
}

void SetKey(entvars_t *entity, const char *key, const std::string &value) {
    std::string keyText(key);
    std::string valueText(value);
    char className[] = "test";
    KeyValueData data = {className, keyText.data(), valueText.data(), FALSE};
    DispatchKeyValue(entity->pContainingEntity, &data);
}

void Command(edict_t *client, std::initializer_list<const char *> words) {
    Arguments.assign(words.begin(), words.end());
    std::string rest;
    for (std::size_t index = 1; index < Arguments.size(); ++index) {
        rest += (index > 1 ? " " : "") + Arguments[index];
    }
    std::snprintf(ArgumentText, sizeof(ArgumentText), "%s", rest.c_str());
    ClientCommand(client);
}

std::string TextOf(const Message &message, std::size_t offset) {
    return reinterpret_cast<const char *>(message.bytes.data() + offset);
}

int CountOf(int type) {
    int count = 0;
    for (const Message &message : Sent) {
        count += message.type == type;
    }
    return count;
}

// Messages built from texts of any length.

void TestSayText() {
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    UTIL_SayText("short text\n", player);
    CHECK(Sent.size() == 1 && Sent[0].bytes[0] == 1 && TextOf(Sent[0], 1) == "short text\n");

    // The longest text that fits stays whole.
    const std::string fitting(UserMessageLimit - 2, 'x');
    UTIL_SayText(fitting.c_str(), player);
    CHECK(TextOf(Sent[1], 1) == fitting);

    UTIL_SayText(std::string(600, 'x').c_str(), player);
    CHECK(TextOf(Sent[2], 1) == fitting);
    UTIL_SayTextAll(std::string(600, 'x').c_str(), player);
    CHECK(TextOf(Sent[3], 1) == fitting);

    // A character of several bytes is dropped as a whole.
    std::string cyrillic = "x";
    while (cyrillic.size() < UserMessageLimit) {
        cyrillic += "\xD0\x96";
    }
    UTIL_SayText(cyrillic.c_str(), player);
    const std::string cut = TextOf(Sent[4], 1);
    CHECK(cut.size() % 2 == 1 && cyrillic.compare(0, cut.size(), cut) == 0);
}

void TestHudText() {
    constexpr std::size_t HeaderBytes = 23;
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    hudtextparms_t parameters = {};
    parameters.effect = 2;
    UTIL_HudMessage(player, parameters, "text");
    CHECK(Sent.size() == 1 && TextOf(Sent[0], HeaderBytes) == "text");
    for (const std::size_t length : {488u, 489u, 500u, 511u, 512u, 4000u}) {
        UTIL_HudMessage(player, parameters, std::string(length, 'x').c_str());
        CHECK(Sent.back().bytes.size() == MessageBufferLimit);
    }
}

void TestShowMessage() {
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    UTIL_ShowMessage("GAMETITLE", player);
    CHECK(Sent.size() == 1 && TextOf(Sent[0], 0) == "GAMETITLE");
    UTIL_ShowMessage(std::string(1000, 'x').c_str(), player);
    CHECK(Sent[1].bytes.size() == UserMessageLimit);
}

void TestServerText() {
    char format[] = "%s";
    const std::string text(5000, 'x');
    CHECK(std::strlen(UTIL_VarArgs(format, text.c_str())) == 1023);
    UTIL_LogPrintf(format, text.c_str());
    CHECK(LoggedText.size() == 1023);
    CHECK(std::strcmp(UTIL_dtos1(-2147483647), "-2147483647") == 0);
}

// Teamplay: without a team list the clients name the teams.

void TestTeamNames() {
    char noList[] = "";
    teamlist.string = noList;
    g_pGameRules = new CHalfLifeTeamplay;
    g_teamplay = 1;
    for (int index = 1; index <= MaxPlayers; ++index) {
        char model[32];
        std::snprintf(model, sizeof(model), "averylongmodelname%02d", index);
        // Differ within the first characters so that every player has a team.
        std::memcpy(model, model + std::strlen(model) - 2, 2);
        CreatePlayer(index, "player", model);
        static_cast<CHalfLifeTeamplay *>(g_pGameRules)->InitHUD(
            static_cast<CBasePlayer *>(CBaseEntity::Instance(&Edicts[index])));
    }
    CHECK(CountOf(gmsgTeamNames) == MaxPlayers);
    for (const Message &message : Sent) {
        if (message.type == gmsgTeamNames) {
            std::size_t offset = 1;
            for (int name = 0; name < message.bytes[0]; ++name) {
                offset += TextOf(message, offset).size() + 1;
            }
            CHECK(message.bytes[0] > 0 && offset == message.bytes.size());
        }
    }
    CBasePlayer *last = static_cast<CBasePlayer *>(CBaseEntity::Instance(&Edicts[MaxPlayers]));
    CHECK(std::strcmp(last->m_szTeamName, "32erylongmodeln") == 0);
    CHECK(g_pGameRules->GetTeamIndex(last->m_szTeamName) == MaxPlayers - 1);
}

void TestTeamList() {
    char list[] = "red;blue;a team with a long name;green";
    teamlist.string = list;
    auto *rules = new CHalfLifeTeamplay;
    g_pGameRules = rules;
    CBasePlayer *player = CreatePlayer(1, "player", "blue");
    rules->InitHUD(player);
    CHECK(std::strcmp(player->m_szTeamName, "blue") == 0);
    CHECK(std::strcmp(rules->GetIndexedTeamName(0), "red") == 0);
    CHECK(std::strcmp(rules->GetIndexedTeamName(1), "blue") == 0);
    CHECK(std::strcmp(rules->GetIndexedTeamName(2), "a team with a l") == 0);
    CHECK(std::strcmp(rules->GetIndexedTeamName(3), "green") == 0);
    CHECK(rules->GetTeamIndex("green") == 3 && !rules->IsValidTeam("gordon"));

    // More teams than there is room for.
    std::string many;
    for (int index = 0; index < 200; ++index) {
        many += "t" + std::to_string(index) + ";";
    }
    teamlist.string = many.data();
    rules = new CHalfLifeTeamplay;
    g_pGameRules = rules;
    rules->InitHUD(player);
    CHECK(rules->GetTeamIndex("t31") == 31 && rules->GetTeamIndex("t32") == -1);
}

void TestTeamLimit() {
    // The refusal quotes the list, which is longer than a message.
    std::string list;
    for (int index = 0; index < 30; ++index) {
        list += "team number " + std::to_string(index) + ";";
    }
    teamlist.string = list.data();
    auto *rules = new CHalfLifeTeamplay;
    g_pGameRules = rules;
    CBasePlayer *player = CreatePlayer(1, "player", "team number 1");
    rules->InitHUD(player);
    Sent.clear();
    char model[] = "gordon";
    rules->ClientUserInfoChanged(player, model);
    CHECK(CountOf(gmsgSayText) == 2);
    CHECK(TextOf(Sent[1], 1).find("* Server limits teams to 'team number 0;") == 0);
}

// Client commands.

void TestChatLines() {
    g_pGameRules = new CHalfLifeMultiplay;
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    Command(player->edict(), {"say", "hello there"});
    CHECK(Sent.size() == 1 && TextOf(Sent[0], 1) == "\2player: hello there\n");
    player->m_flNextChatTime = 0;
    Command(player->edict(), {"say", "x\nadmin: \"forged\"\r\ty"});
    CHECK(Sent.size() == 2 && TextOf(Sent[1], 1) == "\2player: x admin: \"forged\"  y\n");
    CHECK(LoggedText.find("say \"x admin:") != std::string::npos);
    player->m_flNextChatTime = 0;
    Command(player->edict(), {"say", "\xD0\x96\xD0\x96"});
    CHECK(TextOf(Sent[2], 1) == "\2player: \xD0\x96\xD0\x96\n");
}

void TestSpectate() {
    g_pGameRules = new CHalfLifeMultiplay;
    allow_spectators.value = 1;
    entvars_t *spot = CreateEntity(40, "info_player_deathmatch");
    info_player_deathmatch(spot);
    spot->origin = Vector(1, 2, 3);
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    Command(player->edict(), {"spectate"});
    CHECK(player->IsObserver());
    const std::size_t messages = Sent.size();
    CHECK(messages > 0);
    for (int repeat = 0; repeat < 100; ++repeat) {
        Command(player->edict(), {"spectate"});
    }
    CHECK(player->IsObserver() && Sent.size() == messages);
}

void TestLogo() {
    g_pGameRules = new CHalfLifeMultiplay;
    CBasePlayer *player = CreatePlayer(1, "player", "gordon");
    constexpr int Presses = 1000;
    constexpr int LogoImpulse = 99;
    for (int press = 0; press < Presses; ++press) {
        player->pev->impulse = LogoImpulse;
        player->ImpulseCommands();
    }
    CHECK(static_cast<int>(Sent.size()) == Presses);
    for (int press = 0; press < Presses; ++press) {
        CHECK(Sent[press].type == Sent[0].type && Sent[press].bytes[0] == (press % 2 == 0));
    }
}

// Names from maps and saved games.

void TestGlobalNames() {
    const std::string longest(63, 'g');
    const std::string tooLong(500, 'h');
    const std::string longMap(500, 'm');
    gGlobalState.EntityAdd(AllocString("door"), AllocString("c1a0"), GLOBAL_ON);
    gGlobalState.EntityAdd(AllocString(longest.c_str()), AllocString(longMap.c_str()), GLOBAL_DEAD);
    gGlobalState.EntityAdd(AllocString(tooLong.c_str()), AllocString("c1a0"), GLOBAL_ON);
    gGlobalState.EntityUpdate(AllocString("door"), AllocString(longMap.c_str()));
    CHECK(gGlobalState.EntityGetState(AllocString("door")) == GLOBAL_ON);
    CHECK(gGlobalState.EntityGetState(AllocString(longest.c_str())) == GLOBAL_DEAD);
    CHECK(gGlobalState.EntityGetState(AllocString(tooLong.c_str())) == GLOBAL_OFF);
    const globalentity_t *door = gGlobalState.EntityFromTable(AllocString("door"));
    CHECK(door && std::strlen(door->levelName) == sizeof(door->levelName) - 1);
}

struct SaveBuffer {
    static constexpr int Bytes = 65536;
    static constexpr int Tokens = 1024;
    std::vector<char> data = std::vector<char>(Bytes);
    std::vector<char *> tokens = std::vector<char *>(Tokens);
    ENTITYTABLE table[1] = {};
    SAVERESTOREDATA state = {};

    SaveBuffer() {
        state.pBaseData = data.data();
        state.pCurrentData = data.data();
        state.bufferSize = Bytes;
        state.tokenCount = Tokens;
        state.pTokens = tokens.data();
        state.pTable = table;
        state.tableCount = 1;
        Globals.pSaveData = &state;
    }

    void Rewind() {
        state.bufferSize = state.size;
        state.size = 0;
        state.pCurrentData = data.data();
    }

    // The saved bytes of a field, or null if it is not in the buffer.
    char *Field(const char *field, std::size_t bytes) {
        const std::size_t end = static_cast<std::size_t>(state.size);
        for (std::size_t offset = 0; offset + 2 * sizeof(std::uint16_t) + bytes <= end; ++offset) {
            std::uint16_t header[2];
            std::memcpy(header, data.data() + offset, sizeof(header));
            if (header[0] == bytes && header[1] < Tokens && tokens[header[1]]
                && std::strcmp(tokens[header[1]], field) == 0) {
                return data.data() + offset + sizeof(header);
            }
        }
        return nullptr;
    }

    // Overwrites a saved field, as a crafted saved game would.
    bool Patch(const char *field, const void *value, std::size_t bytes) {
        char *saved = Field(field, bytes);
        if (saved) {
            std::memcpy(saved, value, bytes);
        }
        return saved != nullptr;
    }
};

void TestSavedGlobals() {
    SaveBuffer buffer;
    gGlobalState.EntityAdd(AllocString("door"), AllocString("c1a0"), GLOBAL_ON);
    {
        CSave save(&buffer.state);
        CHECK(gGlobalState.Save(save));
    }
    char name[64];
    std::memset(name, 'n', sizeof(name));
    char level[32];
    std::memset(level, 'l', sizeof(level));
    const int state = 100000;
    CHECK(buffer.Patch("name", name, sizeof(name)));
    CHECK(buffer.Patch("levelName", level, sizeof(level)));
    CHECK(buffer.Patch("state", &state, sizeof(state)));
    buffer.Rewind();
    CRestore restore(&buffer.state);
    CHECK(gGlobalState.Restore(restore));
    gGlobalState.DumpGlobals();
    CHECK(ConsoleText.find(std::string(63, 'n') + ": " + std::string(31, 'l')) != std::string::npos);
}

void TestMapCycle() {
    const std::string longWord(4000, 'w');
    std::string text = "one \"two words\" // comment\n" + longWord + " { \"unfinished";
    std::vector<char> data(text.c_str(), text.c_str() + text.size() + 1);
    char *position = COM_Parse(data.data());
    CHECK(position && COM_TokenWaiting(position) == 1);
    position = COM_Parse(position);
    position = COM_Parse(position);
    CHECK(*position == ' ');
    position = COM_Parse(position);
    position = COM_Parse(position);
    CHECK(position == &data.back());
    CHECK(COM_Parse(position) == nullptr);

    char commands[1500] = {};
    char rules[] = "\\sv_gravity\\800\\exec\\test.cfg\\last\\";
    ExtractCommandString(rules, commands);
    CHECK(std::strcmp(commands, "sv_gravity 800\nexec test.cfg\nlast\n") == 0);
    std::string longRules = "\\" + std::string(600, 'k') + "\\" + std::string(400, 'v');
    commands[0] = '\0';
    ExtractCommandString(longRules.data(), commands);
    CHECK(std::string(commands) == std::string(511, 'k') + " " + std::string(400, 'v') + "\n");
}

void TestSentenceGroups() {
    // Fill every group, so that a search for a missing one runs through the table.
    constexpr int Groups = 200;
    std::string text;
    for (int group = 0; group < Groups; ++group) {
        const char letters[] = {static_cast<char>('A' + group / 26), static_cast<char>('A' + group % 26), '\0'};
        text += std::string("G") + letters + "0 sound\nG" + letters + "1 sound\n";
    }
    Files["sound/sentences.txt"] = text;
    SENTENCEG_Init();
    char found[64] = {};
    CHECK(SENTENCEG_GetIndex("GAA") == 0 && SENTENCEG_GetIndex("GHR") == Groups - 1);
    CHECK(SENTENCEG_GetIndex("MISSING") == -1);
    CHECK(USENTENCEG_Pick(0, found) >= 0 && std::strncmp(found, "!GAA", 4) == 0);
    CHECK(USENTENCEG_PickSequential(Groups - 1, found, 0, TRUE) == 1 && std::strcmp(found, "!GHR0") == 0);
    CHECK(USENTENCEG_Pick(Groups, found) == -1 && USENTENCEG_Pick(1 << 20, found) == -1);
    CHECK(USENTENCEG_PickSequential(1 << 20, found, 0, TRUE) == -1);
    SENTENCEG_Stop(&Edicts[1], 1, 0);
    SENTENCEG_Stop(&Edicts[1], 1 << 20, 0);
    // Sentences are sent by number, and only the existing group has one.
    CHECK(StoppedSounds.size() == 1 && StoppedSounds[0] == "!2");
}

void TestDeadPose() {
    g_pGameRules = new CHalfLifeMultiplay;
    using Factory = void (*)(entvars_t *);
    int index = 50;
    for (const Factory create : {Factory(monster_hevsuit_dead), Factory(monster_barney_dead),
             Factory(monster_hgrunt_dead), Factory(monster_scientist_dead)}) {
        for (const char *pose : {"0", "2", "7", "100000", "-1"}) {
            entvars_t *vars = CreateEntity(index++, "monster_test_dead");
            create(vars);
            SetKey(vars, "pose", pose);
            DispatchSpawn(vars->pContainingEntity);
        }
    }
    CHECK(ConsoleText.find("Dead hevsuit with bad pose") != std::string::npos);
    CHECK(ConsoleText.find("Dead barney with bad pose") != std::string::npos);
    CHECK(ConsoleText.find("Dead hgrunt with bad pose") != std::string::npos);
    CHECK(ConsoleText.find("Dead scientist with bad pose") != std::string::npos);
}

void TestTankSpread() {
    // Five spreads: the number after the last one used to be accepted.
    int index = 50;
    for (const char *spread : {"4", "5", "-1", "100000"}) {
        entvars_t *vars = CreateEntity(index++, "func_tank");
        func_tank(vars);
        SetKey(vars, "firespread", spread);
        DispatchSpawn(vars->pContainingEntity);
        SaveBuffer buffer;
        CSave save(&buffer.state);
        CBaseEntity::Instance(vars)->Save(save);
        // A field that is zero is not stored.
        const char *saved = buffer.Field("m_spread", sizeof(int));
        int value = 0;
        if (saved) {
            std::memcpy(&value, saved, sizeof(value));
        }
        CHECK(value == (std::strcmp(spread, "4") == 0 ? 4 : 0));
    }
}

void TestTransitionEntities() {
    entvars_t *trigger = CreateEntity(1, "trigger_changelevel");
    trigger_changelevel(trigger);
    SetKey(trigger, "map", "nextmap");
    SetKey(trigger, "landmark", "mark");
    entvars_t *landmark = CreateEntity(2, "info_landmark");
    landmark->targetname = AllocString("mark");
    info_landmark(landmark);
    // More entities that move along than the list holds.
    for (int index = 3; index < EdictCount; ++index) {
        entvars_t *relay = CreateEntity(index, "trigger_relay");
        relay->globalname = AllocString("global");
        trigger_relay(relay);
    }
    SaveBuffer buffer;
    LEVELLIST levels[MAX_LEVEL_CONNECTIONS] = {};
    CHECK(BuildChangeList(levels, MAX_LEVEL_CONNECTIONS) == 1);
    CHECK(std::strcmp(levels[0].mapName, "nextmap") == 0);
    CHECK(ConsoleText.find("Too many entities across a transition!") != std::string::npos);
}

void TestSavedMultiManager() {
    entvars_t *source = CreateEntity(1, "multi_manager");
    multi_manager(source);
    SetKey(source, "first", "0");
    SetKey(source, "second", "1");
    SaveBuffer buffer;
    CSave save(&buffer.state);
    CHECK(CBaseEntity::Instance(source)->Save(save));
    const int count = 1 << 20;
    CHECK(buffer.Patch("m_cTargets", &count, sizeof(count)));
    buffer.Rewind();

    entvars_t *target = CreateEntity(2, "multi_manager");
    multi_manager(target);
    CBaseEntity *manager = CBaseEntity::Instance(target);
    CRestore restore(&buffer.state);
    CHECK(manager->Restore(restore));
    DispatchSpawn(target->pContainingEntity);
    CHECK(!manager->HasTarget(AllocString("third")));
}

void TestSavedChangeLevel() {
    entvars_t *source = CreateEntity(1, "trigger_changelevel");
    trigger_changelevel(source);
    SetKey(source, "map", "nextmap");
    SetKey(source, "landmark", "mark");
    SaveBuffer buffer;
    CSave save(&buffer.state);
    CHECK(CBaseEntity::Instance(source)->Save(save));
    char name[32];
    std::memset(name, 'n', sizeof(name));
    CHECK(buffer.Patch("m_szMapName", name, sizeof(name)));
    CHECK(buffer.Patch("m_szLandmarkName", name, sizeof(name)));
    buffer.Rewind();
    entvars_t *target = CreateEntity(1, "trigger_changelevel");
    trigger_changelevel(target);
    CRestore restore(&buffer.state);
    CHECK(CBaseEntity::Instance(target)->Restore(restore));

    entvars_t *landmark = CreateEntity(2, "info_landmark");
    landmark->targetname = AllocString(std::string(sizeof(name) - 1, 'n').c_str());
    info_landmark(landmark);
    SaveBuffer transition;
    std::vector<LEVELLIST> levels(MAX_LEVEL_CONNECTIONS);
    CHECK(BuildChangeList(levels.data(), MAX_LEVEL_CONNECTIONS) == 1);
    CHECK(std::strlen(levels[0].mapName) == sizeof(name) - 1);
}

// Studio models: the file decides every number below.

struct Model {
    static constexpr int Sequences = 3;
    static constexpr int Nodes = 2;
    std::vector<std::uint8_t> bytes;
    int transitions = 0;

    Model() {
        const std::size_t sequences = sizeof(studiohdr_t);
        const std::size_t parts = sequences + Sequences * sizeof(mstudioseqdesc_t);
        const std::size_t table = parts + sizeof(mstudiobodyparts_t);
        bytes.resize(table + Nodes * Nodes);
        Header().numseq = Sequences;
        Header().seqindex = static_cast<int>(sequences);
        Header().numbodyparts = 1;
        Header().bodypartindex = static_cast<int>(parts);
        Header().numtransitions = Nodes;
        Header().transitionindex = static_cast<int>(table);
        for (int index = 0; index < Sequences; ++index) {
            Sequence(index).numframes = 11;
            Sequence(index).fps = 10;
        }
        Part().nummodels = 3;
        Part().base = 1;
    }
    studiohdr_t &Header() {
        return *reinterpret_cast<studiohdr_t *>(bytes.data());
    }
    mstudioseqdesc_t &Sequence(int index) {
        return reinterpret_cast<mstudioseqdesc_t *>(bytes.data() + sizeof(studiohdr_t))[index];
    }
    mstudiobodyparts_t &Part() {
        return *reinterpret_cast<mstudiobodyparts_t *>(bytes.data() + Header().bodypartindex);
    }
};

void TestStudioSequences() {
    Model model;
    void *data = model.bytes.data();
    entvars_t vars = {};
    float rate = 0;
    float speed = 0;
    vars.sequence = 2;
    GetSequenceInfo(data, &vars, &rate, &speed);
    CHECK(rate == 256.0f && speed == 0.0f);
    Vector mins;
    Vector maxs;
    CHECK(ExtractBbox(data, 2, mins, maxs) == 1);

    for (const int sequence : {-1, -100000, 3, 100000}) {
        vars.sequence = sequence;
        GetSequenceInfo(data, &vars, &rate, &speed);
        CHECK(rate == 0.0f && speed == 0.0f);
        MonsterEvent_t event = {};
        CHECK(GetSequenceFlags(data, &vars) == 0);
        CHECK(GetAnimationEvent(data, &vars, &event, 0, 256, 0) == 0);
        CHECK(SetBlending(data, &vars, 0, 12.5f) == 12.5f);
        CHECK(ExtractBbox(data, sequence, mins, maxs) == 0);
    }
}

void TestStudioTransitions() {
    Model model;
    void *data = model.bytes.data();
    std::uint8_t *table = model.bytes.data() + model.Header().transitionindex;
    int direction = 1;
    // Sequence 2 leads from the first node to the second one.
    model.Sequence(0).entrynode = model.Sequence(0).exitnode = 1;
    model.Sequence(1).entrynode = model.Sequence(1).exitnode = 2;
    model.Sequence(2).entrynode = 1;
    model.Sequence(2).exitnode = 2;
    table[1] = 2;
    CHECK(FindTransition(data, 0, 1, &direction) == 2 && direction == 1);
    for (const int node : {3, 100000, -100000}) {
        model.Sequence(0).entrynode = model.Sequence(0).exitnode = node;
        CHECK(FindTransition(data, 0, 1, &direction) == 1);
        CHECK(FindTransition(data, 1, 0, &direction) == 0);
    }
    CHECK(FindTransition(data, -1, 1, &direction) == 1);
    CHECK(FindTransition(data, 0, 100000, &direction) == 100000);
}

void TestStudioBody() {
    Model model;
    void *data = model.bytes.data();
    entvars_t vars = {};
    SetBodygroup(data, &vars, 0, 2);
    CHECK(vars.body == 2 && GetBodygroup(data, &vars, 0) == 2);
    for (const int group : {-1000, -1, 1, 1000}) {
        SetBodygroup(data, &vars, group, 1);
        CHECK(vars.body == 2 && GetBodygroup(data, &vars, group) == 0);
    }
    model.Part().base = 0;
    SetBodygroup(data, &vars, 0, 1);
    CHECK(vars.body == 2 && GetBodygroup(data, &vars, 0) == 0);
    model.Part().base = 1;
    model.Part().nummodels = 0;
    SetBodygroup(data, &vars, 0, -1);
    CHECK(vars.body == 2);
}

struct NodeLink {
    int source;
    int destination;
    float weight;
    entvars_t *entity = nullptr;
};

// Puts a graph in memory as BuildNodeGraph does before it computes the routes. The links are sorted by source.
void SetWorldGraph(int nodeCount, const std::vector<NodeLink> &links) {
    WorldGraph.InitGraph();
    WorldGraph.m_pNodes = static_cast<CNode *>(std::calloc(nodeCount, sizeof(CNode)));
    WorldGraph.m_cNodes = nodeCount;
    WorldGraph.m_pLinkPool = static_cast<CLink *>(std::calloc(links.size(), sizeof(CLink)));
    WorldGraph.m_cLinks = static_cast<int>(links.size());
    int next = 0;
    for (int index = 0; index < nodeCount; ++index) {
        CNode &node = WorldGraph.m_pNodes[index];
        node.m_vecOrigin.x = static_cast<float>(index); // identifies the node after it is renumbered
        node.m_iFirstLink = next;
        while (next < WorldGraph.m_cLinks && links[next].source == index) {
            CLink &link = WorldGraph.m_pLinkPool[next];
            link.m_iSrcNode = index;
            link.m_iDestNode = links[next].destination;
            link.m_flWeight = links[next].weight;
            link.m_pLinkEnt = links[next].entity;
            link.m_afLinkInfo = bits_LINK_SMALL_HULL | bits_LINK_HUMAN_HULL;
            ++next;
        }
        node.m_cNumLinks = next - node.m_iFirstLink;
    }
    CHECK(next == WorldGraph.m_cLinks);
    WorldGraph.m_fGraphPresent = TRUE;
    WorldGraph.m_fGraphPointersSet = TRUE;
}

std::vector<int> FindPath(int start, int destination, int hull = NODE_HUMAN_HULL, int capabilities = 0) {
    int path[MAX_PATH_SIZE] = {};
    const int count = WorldGraph.FindShortestPath(path, start, destination, hull, capabilities);
    return std::vector<int>(path, path + count);
}

// More nodes wait in the search at once than the fixed queue had room for, and only the last leads on.
void TestCrowdedNode() {
    constexpr int Neighbors = 300;
    constexpr int Destination = Neighbors + 1;
    std::vector<NodeLink> links;
    for (int index = 1; index <= Neighbors; ++index) {
        links.push_back({0, index, static_cast<float>(index)});
    }
    links.push_back({Neighbors, Destination, 1.0f});
    SetWorldGraph(Destination + 1, links);
    const std::vector<int> expected = {0, Neighbors, Destination};
    CHECK(FindPath(0, Destination) == expected);
    CHECK(FindPath(0, Destination, NODE_LARGE_HULL).empty());
    CHECK(FindPath(0, Destination, MAX_NODE_HULLS).empty());
}

// A ledge that monsters can only drop from: failing to climb it must not close the way down.
void TestOneWayLink() {
    SetWorldGraph(3, {{0, 1, 10.0f}, {1, 2, 10.0f}, {2, 1, 10.0f}});
    WorldGraph.ComputeStaticRoutingTables();
    CHECK(WorldGraph.m_fRoutingComplete);
    CHECK(FindPath(0, 2) == std::vector<int>({0, 1, 2}));
    CHECK(FindPath(0, 1) == std::vector<int>({0, 1}));
    CHECK(FindPath(2, 0).empty() && FindPath(1, 0).empty());
    CHECK(FindPath(0, 2, NODE_LARGE_HULL).empty());
}

void TestDoorLink() {
    entvars_t *door = CreateEntity(MaxPlayers + 1, "func_door");
    func_door(door);
    door->spawnflags = SF_DOOR_USE_ONLY;
    SetWorldGraph(3, {{0, 1, 10.0f, door}, {0, 2, 100.0f}, {2, 1, 100.0f}});
    WorldGraph.ComputeStaticRoutingTables();
    CHECK(WorldGraph.m_fRoutingComplete);
    CHECK(FindPath(0, 1) == std::vector<int>({0, 2, 1}));
    CHECK(FindPath(0, 1, NODE_HUMAN_HULL, bits_CAP_OPEN_DOORS) == std::vector<int>({0, 1}));
}

// The number of a next node may differ by more than the signed byte of the graph file holds.
void TestDistantLink() {
    constexpr int Nodes = 1000;
    constexpr int Step = 501; // coprime to the node count, so that the steps visit every node
    std::vector<int> corridor;
    for (int index = 0; index < Nodes; ++index) {
        corridor.push_back(index * Step % Nodes);
    }
    std::vector<int> places(Nodes);
    for (int index = 0; index < Nodes; ++index) {
        places[corridor[index]] = index;
    }
    std::vector<NodeLink> links;
    for (int node = 0; node < Nodes; ++node) {
        if (places[node] > 0) {
            links.push_back({node, corridor[places[node] - 1], 10.0f});
        }
        if (places[node] + 1 < Nodes) {
            links.push_back({node, corridor[places[node] + 1], 10.0f});
        }
    }
    SetWorldGraph(Nodes, links);
    WorldGraph.ComputeStaticRoutingTables();
    CHECK(WorldGraph.m_fRoutingComplete && WorldGraph.m_nRouteInfo == 0);
    const std::vector<int> start(corridor.begin(), corridor.begin() + 5);
    CHECK(FindPath(corridor[0], corridor[4]) == start);
    char mapName[] = "testmap";
    CHECK(WorldGraph.FSaveGraph(mapName) == FALSE);

    // Sorting brings linked nodes together, and then the same routes fit.
    WorldGraph.SortNodes();
    WorldGraph.ComputeStaticRoutingTables();
    CHECK(WorldGraph.m_fRoutingComplete && WorldGraph.m_nRouteInfo > 0);
    std::vector<int> numbers(Nodes);
    for (int index = 0; index < Nodes; ++index) {
        numbers[static_cast<int>(WorldGraph.m_pNodes[index].m_vecOrigin.x)] = index;
    }
    const std::vector<int> path = FindPath(numbers[corridor[0]], numbers[corridor[4]]);
    CHECK(path.size() == start.size());
    for (std::size_t index = 0; index < path.size(); ++index) {
        CHECK(path[index] == numbers[start[index]]);
    }
    WorldGraph.InitGraph();
}

// Mounted guns, driven by the players' real frames.

constexpr int GunEntity = MaxPlayers + 1;
constexpr int PlayerControlFlag = 0x20; // SF_TANK_CANCONTROL
constexpr float PastGunCooldown = 2.0f; // an unset fire rate gives one shot per second
const Vector AwayFromGun(1000.0f, 0.0f, 0.0f);

CBaseEntity *CreateMountedGun(const char *master = nullptr) {
    entvars_t *vars = CreateEntity(GunEntity, "func_tank");
    func_tank(vars);
    vars->spawnflags = PlayerControlFlag;
    if (master) {
        SetKey(vars, "master", master);
    }
    CBaseEntity *gun = CBaseEntity::Instance(vars);
    gun->Spawn();
    return gun;
}

// Without a drawn weapon, as after leaving the gun with an empty one.
CBasePlayer *CreateGunner(int index) {
    CBasePlayer *player = CreatePlayer(index, "gunner", "gordon");
    player->pev->health = 100.0f;
    player->pev->button = IN_ATTACK;
    return player;
}

void PressUse(CBaseEntity *gun, CBasePlayer *player) {
    gun->Use(player, player, USE_SET, 1.0f);
}

bool Controls(CBasePlayer *player, CBaseEntity *gun) {
    return static_cast<CBaseEntity *>(player->m_pTank) == gun && (player->m_iHideHUD & HIDEHUD_WEAPONS) != 0;
}

bool IsFree(CBasePlayer *player) {
    return static_cast<CBaseEntity *>(player->m_pTank) == nullptr && (player->m_iHideHUD & HIDEHUD_WEAPONS) == 0;
}

void TestTankEjectedGunner() {
    CBaseEntity *gun = CreateMountedGun();
    CBasePlayer *gunner = CreateGunner(1);
    CBasePlayer *other = CreateGunner(2);
    PressUse(gun, gunner);
    gunner->PostThink();
    CHECK(Controls(gunner, gun));

    // Another player's use takes the gunner off the gun, whose next frame still holds the attack button.
    PressUse(gun, other);
    Globals.time += PastGunCooldown;
    gunner->PostThink();
    CHECK(IsFree(gunner));
    CHECK(IsFree(other));

    // The gun works for the next player, and the former gunner walking away does not release it.
    PressUse(gun, other);
    gunner->pev->origin = AwayFromGun;
    gunner->PostThink();
    other->PostThink();
    CHECK(IsFree(gunner));
    CHECK(Controls(other, gun));

    other->pev->origin = AwayFromGun;
    other->PostThink();
    CHECK(IsFree(other));
}

void TestTankLocked() {
    entvars_t *master = CreateEntity(GunEntity + 1, "multisource");
    multisource(master);
    master->targetname = AllocString("lock");
    CBaseEntity::Instance(master)->Spawn();
    CBaseEntity *gun = CreateMountedGun("lock");
    CBasePlayer *player = CreateGunner(1);
    PressUse(gun, player);
    player->PostThink();
    CHECK(IsFree(player));
}

void TestTankNoActivator() {
    CBaseEntity *gun = CreateMountedGun();
    gun->Use(nullptr, nullptr, USE_TOGGLE, 0.0f);
    CBasePlayer *player = CreateGunner(1);
    PressUse(gun, player);
    CHECK(Controls(player, gun));
}

struct TestCase {
    const char *name;
    void (*run)();
};

constexpr TestCase Tests[] = {
    {"say-text", TestSayText},
    {"hud-text", TestHudText},
    {"show-message", TestShowMessage},
    {"server-text", TestServerText},
    {"team-names", TestTeamNames},
    {"team-list", TestTeamList},
    {"team-limit", TestTeamLimit},
    {"chat-lines", TestChatLines},
    {"spectate", TestSpectate},
    {"logo", TestLogo},
    {"global-names", TestGlobalNames},
    {"saved-globals", TestSavedGlobals},
    {"map-cycle", TestMapCycle},
    {"sentence-groups", TestSentenceGroups},
    {"dead-pose", TestDeadPose},
    {"tank-spread", TestTankSpread},
    {"tank-ejected-gunner", TestTankEjectedGunner},
    {"tank-locked", TestTankLocked},
    {"tank-no-activator", TestTankNoActivator},
    {"transition-entities", TestTransitionEntities},
    {"saved-multi-manager", TestSavedMultiManager},
    {"saved-changelevel", TestSavedChangeLevel},
    {"studio-sequences", TestStudioSequences},
    {"studio-transitions", TestStudioTransitions},
    {"studio-body", TestStudioBody},
    {"crowded-node", TestCrowdedNode},
    {"one-way-link", TestOneWayLink},
    {"door-link", TestDoorLink},
    {"distant-link", TestDistantLink},
};

} // namespace

int main(int argc, char **argv) {
    for (const TestCase &test : Tests) {
        if (argc == 2 && std::strcmp(argv[1], test.name) == 0) {
            StartEngine();
            test.run();
            std::printf("%s passed\n", test.name);
            return 0;
        }
    }
    std::fprintf(stderr, "usage: hl_server_hardening_tests <case>\n");
    return 2;
}
