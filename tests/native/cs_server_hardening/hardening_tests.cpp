// Runs the real Counter-Strike server code, ReGameDLL with the project's patch, against an engine made of
// recording callbacks. The engine applies the message limits of the real one: exceeding them ends the game
// there and fails the test here.
#include "precompiled.h"

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <vector>

#undef min
#undef max

void ExtractCommandString(char *rules, char *commands, size_t length);
int USENTENCEG_Pick(int group, char (&found)[64]);
int USENTENCEG_PickSequential(int group, char (&found)[64], int pick, int reset);
void SV_StudioSetupBones(model_t *model, float frame, int sequence, const vec_t *angles, const vec_t *origin,
    const byte *controller, const byte *blending, int bone, const edict_t *entity);
extern "C" int Server_GetBlendingInterface(int version, struct sv_blending_interface_s **blending,
    struct engine_studio_api_s *studio, float *rotation, float *bones);

extern "C" void monster_hevsuit_dead(entvars_t *pev);
extern "C" void func_tank(entvars_t *pev);
extern "C" void trigger_changelevel(entvars_t *pev);
extern "C" void trigger_relay(entvars_t *pev);
extern "C" void info_landmark(entvars_t *pev);

namespace {

constexpr int MaxPlayers = 32;
constexpr int EdictCount = 1024;
constexpr int FirstUserMessage = 64;
constexpr int LastUserMessage = 255;
constexpr std::size_t UserMessageLimit = 192;
constexpr std::size_t MessageBufferLimit = 512;

constexpr int EntityHashSize = 2048;

struct Message {
    int destination = 0;
    int type = 0;
    std::vector<std::uint8_t> bytes;
};

char StringBase[1] = {};
globalvars_t Globals;
std::array<edict_t, EdictCount> Edicts;
std::map<std::string, std::string> Files;
std::map<std::string, std::string> Cvars;
std::map<std::string, int> MessageIds;
std::map<int, int> MessageSizes;
std::vector<Message> Sent;
std::string LoggedText;
std::string ConsoleText;
std::string LevelChange;
Message Current;
cvar_t AnyCvar;
int StoppedSounds = 0;
bool InsideTrigger = false;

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

std::uintptr_t AllocString(const char *text) {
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
        const char *text = nullptr;
        if (std::strcmp(field, "classname") == 0) {
            text = STRING(entity.v.classname);
        } else if (std::strcmp(field, "targetname") == 0) {
            text = STRING(entity.v.targetname);
        }
        if (!entity.free && text && std::strcmp(text, value) == 0) {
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

int MapValid(char *name) {
    return Files.count(std::string("maps/") + name + ".bsp") != 0;
}

void ChangeLevel(char *map, char *) {
    LevelChange = map;
}

void StopSound(edict_t *, int, const char *, float, float, int, int) {
    ++StoppedSounds;
}

cvar_t *CvarPointer(const char *) {
    return &AnyCvar;
}

void PrintConsole(const char *text) {
    ConsoleText += text;
}

void TraceModel(const float *, const float *, int, edict_t *, TraceResult *result) {
    std::memset(static_cast<void *>(result), 0, sizeof(*result));
    result->fStartSolid = InsideTrigger;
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
    g_engfuncs.pfnRandomLong = RandomLong;
    g_engfuncs.pfnRandomFloat = RandomFloat;
    g_engfuncs.pfnLoadFileForMe = LoadFile;
    g_engfuncs.pfnFreeFile = std::free;
    g_engfuncs.pfnIsMapValid = MapValid;
    g_engfuncs.pfnChangeLevel = ChangeLevel;
    g_engfuncs.pfnEmitSound = StopSound;
    g_engfuncs.pfnCVarGetPointer = CvarPointer;
    g_engfuncs.pfnServerPrint = PrintConsole;
    g_engfuncs.pfnTraceModel = TraceModel;

    std::memset(static_cast<void *>(&Globals), 0, sizeof(Globals));
    Globals.pStringBase = StringBase;
    Globals.maxClients = MaxPlayers;
    Globals.maxEntities = EdictCount;
    Globals.time = 10.0f;
    gpGlobals = &Globals;
    static char emptyValue[] = "";
    AnyCvar.string = emptyValue;
    for (edict_t &entity : Edicts) {
        std::memset(static_cast<void *>(&entity), 0, sizeof(entity));
        entity.free = TRUE;
        entity.v.pContainingEntity = &entity;
    }
    Edicts[0].free = FALSE;
    Globals.mapname = AllocString("testmap");
    g_psv_maxvelocity = &AnyCvar;
    if (stringsHashTable.Count() == 0) {
        stringsHashTable.AddMultipleToTail(EntityHashSize);
        for (int index = 0; index < stringsHashTable.Count(); ++index) {
            stringsHashTable[index].next = nullptr;
        }
    }
    LinkUserMessages();
}

entvars_t *CreateEntity(int index, const char *className) {
    edict_t &entity = Edicts[index];
    entity.free = FALSE;
    entity.v.classname = AllocString(className);
    return &entity.v;
}

CBasePlayer *CreatePlayer(int index) {
    entvars_t *vars = CreateEntity(index, "player");
    vars->netname = AllocString("player");
    vars->flags = FL_CLIENT;
    return GetClassPtr<CCSPlayer>(reinterpret_cast<CBasePlayer *>(vars));
}

void SetKey(entvars_t *entity, const char *key, const std::string &value) {
    std::string keyText(key);
    std::string valueText(value);
    char className[] = "test";
    KeyValueData data = {className, keyText.data(), valueText.data(), FALSE};
    DispatchKeyValue(entity->pContainingEntity, &data);
}

std::string TextOf(const Message &message, std::size_t offset) {
    return reinterpret_cast<const char *>(message.bytes.data() + offset);
}

struct SaveBuffer {
    static constexpr int Bytes = 65536;
    static constexpr int Tokens = 1024;
    std::vector<char> data = std::vector<char>(Bytes);
    std::vector<char *> tokens = std::vector<char *>(Tokens);
    ENTITYTABLE table[1] = {};
    SAVERESTOREDATA state = {};

    // Visual Studio 2026 leaves the vectors empty when it inlines this into a loop.
#ifdef _MSC_VER
    __declspec(noinline)
#endif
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

// Messages built from texts of any length.

void TestHudText() {
    constexpr std::size_t HeaderBytes = 23;
    CBasePlayer *player = CreatePlayer(1);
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
    CBasePlayer *player = CreatePlayer(1);
    UTIL_ShowMessage("#Hint", player, true);
    CHECK(Sent.size() == 1 && TextOf(Sent[0], 0) == "#Hint" && Sent[0].bytes.back() == 1);
    UTIL_ShowMessage(std::string(1000, 'x').c_str(), player, true);
    CHECK(Sent[1].bytes.size() == UserMessageLimit && Sent[1].bytes.back() == 1);
}

void TestLoggedEcho() {
    CONSOLE_ECHO_LOGGED("%s", "100%s %n %d");
    CHECK(ConsoleText.find("100%s %n %d") != std::string::npos && LoggedText == "100%s %n %d");
}

// Client commands.

void TestLogo() {
    CBasePlayer *player = CreatePlayer(1);
    constexpr int Presses = 1000;
    constexpr int LogoImpulse = 99;
    for (int press = 0; press < Presses; ++press) {
        player->pev->impulse = LogoImpulse;
        player->ImpulseCommands();
    }
    std::vector<Message> logos;
    for (const Message &message : Sent) {
        if (message.type == MessageIds["Logo"]) {
            logos.push_back(message);
        }
    }
    CHECK(static_cast<int>(logos.size()) == Presses);
    for (int press = 0; press < Presses; ++press) {
        CHECK(logos[press].bytes[0] == (press % 2 == 0));
    }
}

void TestAutoBuyPriority() {
    CBasePlayer *player = CreatePlayer(1);
    char commands[MAX_AUTOBUY_LENGTH] = "ak47 awp vest";
    player->PrioritizeAutoBuyString(commands, "awp m4a1");
    CHECK(std::strcmp(commands, "awp ak47 vest ") == 0);

    // The client sends the list: a separator is added to every word of a full one.
    std::memset(commands, 'x', sizeof(commands));
    for (std::size_t index = 1; index < sizeof(commands); index += 2) {
        commands[index] = ' ';
    }
    commands[sizeof(commands) - 1] = '\0';
    std::string priority;
    for (std::size_t index = 0; index < sizeof(commands); ++index) {
        priority += "x ";
    }
    player->PrioritizeAutoBuyString(commands, priority.c_str());
    CHECK(std::strlen(commands) == sizeof(commands) - 1);
    std::memset(commands, 'x', sizeof(commands) - 1);
    player->PrioritizeAutoBuyString(commands, "x");
    CHECK(std::string(commands) == std::string(sizeof(commands) - 1, 'x'));
}

// Files on the server: map cycle, sentences, navigation.

void TestMapCycle() {
    char commands[MAX_RULE_BUFFER] = {};
    char rules[] = "\\sv_gravity\\800\\exec\\test.cfg\\last";
    ExtractCommandString(rules, commands, sizeof(commands));
    CHECK(std::strcmp(commands, "sv_gravity 800\nexec test.cfg\nlast\n") == 0);
    // The text ends exactly where its buffer does.
    for (const std::size_t length : {511u, 512u, 513u, 900u}) {
        const std::string text = "\\" + std::string(length, 'k');
        std::vector<char> exact(text.c_str(), text.c_str() + text.size() + 1);
        commands[0] = '\0';
        ExtractCommandString(exact.data(), commands, sizeof(commands));
        CHECK(std::strncmp(commands, "kkkk", 4) == 0);
    }
}

void TestMapVotes() {
    constexpr int Maps = 3 * MAX_VOTE_MAPS;
    std::string cycle;
    for (int map = 0; map < Maps; ++map) {
        const std::string name = "map" + std::to_string(map);
        cycle += name + "\n";
        Files["maps/" + name + ".bsp"] = "x";
    }
    Files["mapcycle.txt"] = cycle;
    Cvars["mapcyclefile"] = "mapcycle.txt";
    CBasePlayer *player = CreatePlayer(1);
    // Heap memory of its own shows reads behind the last vote.
    auto *rules = new CHalfLifeMultiplay;
    std::fill(std::begin(rules->m_iMapVotes), std::end(rules->m_iMapVotes), 1);
    Sent.clear();
    rules->DisplayMaps(player, 0);
    CHECK(Sent.size() == Maps);
}

void TestSentenceGroups() {
    // Fill every group, so that a search for a missing one runs through the table.
    std::string text;
    for (int group = 0; group < MAX_SENTENCE_GROUPS; ++group) {
        const char letters[] = {static_cast<char>('A' + group / 26), static_cast<char>('A' + group % 26), '\0'};
        text += std::string("G") + letters + "0 sound\nG" + letters + "1 sound\n";
    }
    Files["sound/sentences.txt"] = text;
    SENTENCEG_Init();
    char found[64] = {};
    CHECK(SENTENCEG_GetIndex("GAA") == 0 && SENTENCEG_GetIndex("MISSING") == -1);
    CHECK(USENTENCEG_Pick(0, found) >= 0 && std::strncmp(found, "!GAA", 4) == 0);
    CHECK(USENTENCEG_Pick(MAX_SENTENCE_GROUPS, found) == -1 && USENTENCEG_Pick(1 << 20, found) == -1);
    CHECK(USENTENCEG_PickSequential(1 << 20, found, 0, TRUE) == -1);
}

void TestUnfinishedQuote() {
    const char text[] = "one \"two words\" \"unfinished";
    std::vector<char> data(text, text + sizeof(text));
    char *position = SharedParse(data.data());
    CHECK(std::strcmp(SharedGetToken(), "one") == 0);
    position = SharedParse(position);
    CHECK(std::strcmp(SharedGetToken(), "two words") == 0);
    position = SharedParse(position);
    CHECK(std::strcmp(SharedGetToken(), "unfinished") == 0 && position == &data.back());
    CHECK(SharedParse(position) == nullptr);
}

struct NavFile {
    static constexpr unsigned int Magic = 0xFEEDFACE;
    static constexpr unsigned int Version = 3;
    std::string bytes;

    explicit NavFile(unsigned int areas) {
        Add(Magic);
        Add(Version);
        Add(areas);
    }

    template <typename Value>
    void Add(Value value) {
        bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
    }

    // An area that leads to the given one in the north.
    void AddArea(unsigned int id, float minX, float minY, float maxX, float maxY, unsigned int link) {
        Add(id);
        Add<unsigned char>(0);
        for (const float value : {minX, minY, 0.0f, maxX, maxY, 0.0f, 0.0f, 0.0f}) {
            Add(value);
        }
        for (int direction = 0; direction < NUM_DIRECTIONS; ++direction) {
            Add<unsigned int>(direction == NORTH ? 2 : 0);
            if (direction == NORTH) {
                Add(link);
                Add<unsigned int>(99);
            }
        }
        Add<unsigned char>(0);
        Add<unsigned char>(0);
        // One way through the area, along a hiding spot that is not in the file.
        Add<unsigned int>(1);
        Add(id);
        Add<unsigned char>(NORTH);
        Add(link);
        Add<unsigned char>(NORTH);
        Add<unsigned char>(1);
        Add<unsigned int>(77);
        Add<unsigned char>(128);
    }
};

void LoadAreas(const NavFile &file, NavErrorType expected) {
    Files["maps\\testmap.nav"] = file.bytes;
    CHECK(LoadNavigationMap() == expected);
}

void TestNavLinks() {
    TheBotPhrases = new BotPhraseManager;
    NavFile file(2);
    file.AddArea(1, 0, 0, 100, 100, 2);
    file.AddArea(2, 0, 100, 100, 200, 1);
    LoadAreas(file, NAV_OK);
    CNavArea *first = TheNavAreaGrid.GetNavAreaByID(1);
    CNavArea *second = TheNavAreaGrid.GetNavAreaByID(2);
    CHECK(first && second && first->GetAdjacentCount(NORTH) == 1);
    CHECK(first->GetAdjacentList(NORTH)->front().area == second);
    SpotEncounter *encounter = first->GetSpotEncounter(first, second);
    CHECK(encounter && encounter->spotList.empty());
    const Vector position(50, 150, 10);
    CHECK(TheNavAreaGrid.GetNavArea(&position) == second);
}

void TestNavGrid() {
    TheBotPhrases = new BotPhraseManager;
    const Vector position(50, 50, 10);
    for (const float limit : {4096.0f, 32768.0f, 1e9f}) {
        TheNavAreaGrid.Initialize(-limit, limit, -limit, limit);
        CHECK(TheNavAreaGrid.GetNavArea(&position) == nullptr);
        TheNavAreaGrid.Initialize(limit, -limit, limit, -limit);
        CHECK(TheNavAreaGrid.GetNavArea(&position) == nullptr);
    }
    for (const float limit : {1e30f, std::numeric_limits<float>::infinity(),
             std::numeric_limits<float>::quiet_NaN()}) {
        TheNavAreaGrid.Initialize(-limit, limit, -limit, limit);
        TheNavAreaGrid.Initialize(limit, -limit, limit, -limit);
    }
}

void TestNavPlaces() {
    TheBotPhrases = new BotPhraseManager;
    NavFile file(1);
    file.AddArea(1, 0, 0, 100, 100, 1);
    LoadAreas(file, NAV_OK);
    // The number of names is far too high, and the area uses one that does not exist.
    Files["maps\\testmap.loc"] = "100000000 BombsiteA";
    LoadLocationFile("maps\\testmap.nav");
    Files["maps\\testmap.loc"] = "1 BombsiteA 1 1000000";
    LoadLocationFile("maps\\testmap.nav");
    CHECK(TheNavAreaGrid.GetNavAreaByID(1)->GetPlace() == UNDEFINED_PLACE);
}

// Entities from maps and saved games.

void TestDeadPose() {
    int index = 50;
    for (const char *pose : {"0", "3", "7", "100000", "-1"}) {
        entvars_t *vars = CreateEntity(index++, "monster_hevsuit_dead");
        monster_hevsuit_dead(vars);
        SetKey(vars, "pose", pose);
        DispatchSpawn(vars->pContainingEntity);
        const int kept = static_cast<CDeadHEV *>(CBaseEntity::Instance(vars))->m_iPose;
        CHECK(kept == (std::strcmp(pose, "3") == 0 ? 3 : 0));
    }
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

void TestDeadPlayersLeave() {
    g_pGameRules = new CHalfLifeRules;
    entvars_t *trigger = CreateEntity(40, "trigger_changelevel");
    trigger_changelevel(trigger);
    SetKey(trigger, "map", "nextmap");
    SetKey(trigger, "percent_of_players", "0.5");
    auto *change = static_cast<CChangeLevel *>(CBaseEntity::Instance(trigger));
    CHECK(change->m_flPercentOfPlayers == 0.5f);
    CBasePlayer *player = CreatePlayer(1);
    player->pev->deadflag = DEAD_DEAD;
    change->TouchChangeLevel(player);
    CHECK(LevelChange.empty());
    player->pev->deadflag = DEAD_NO;
    player->pev->health = 100;
    InsideTrigger = true;
    change->TouchChangeLevel(player);
    CHECK(LevelChange == "nextmap");
}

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

void TestSavedStrings() {
    for (const bool crafted : {false, true}) {
        entvars_t *source = CreateEntity(1, "trigger_relay");
        trigger_relay(source);
        SetKey(source, "killtarget", "door");
        SaveBuffer buffer;
        CSave save(&buffer.state);
        CHECK(CBaseEntity::Instance(source)->Save(save));
        if (crafted) {
            CHECK(buffer.Patch("m_iszKillTarget", "xxxxx", 5));
        }
        buffer.Rewind();
        entvars_t *target = CreateEntity(2, "trigger_relay");
        trigger_relay(target);
        auto *relay = static_cast<CBaseDelay *>(CBaseEntity::Instance(target));
        CRestore restore(&buffer.state);
        relay->Restore(restore);
        CHECK(FStringNull(relay->m_iszKillTarget) == crafted);
        CHECK(crafted || std::strcmp(STRING(relay->m_iszKillTarget), "door") == 0);
    }
}

void TestSavedEntityFlags() {
    SaveBuffer buffer;
    std::vector<ENTITYTABLE> table(2);
    buffer.state.pTable = table.data();
    buffer.state.tableCount = static_cast<int>(table.size());
    CSave save(&buffer.state);
    CHECK(save.EntityFlagsSet(1, 4) == 4 && table[1].flags == 4);
    CHECK(save.EntityFlagsSet(2, 4) == 0 && save.EntityFlagsSet(-1, 4) == 0);
}

// Studio models: the file decides every number below.

struct Model {
    static constexpr int Sequences = 2;
    static constexpr int Frames = 2;
    static constexpr int Groups = 2;
    std::vector<std::uint8_t> bytes;
    std::size_t boneOffset;
    std::size_t controllerOffset;
    std::size_t sequenceOffset;

    explicit Model(int bones, int controllers = 1) {
        const std::size_t count = static_cast<std::size_t>(bones);
        boneOffset = Reserve(sizeof(studiohdr_t));
        controllerOffset = Reserve(count * sizeof(mstudiobone_t));
        sequenceOffset = Reserve(controllers * sizeof(mstudiobonecontroller_t));
        const std::size_t groupOffset = Reserve(Sequences * sizeof(mstudioseqdesc_t));
        const std::size_t partOffset = Reserve(Groups * sizeof(mstudioseqgroup_t));
        const std::size_t nodeOffset = Reserve(sizeof(mstudiobodyparts_t));
        const std::size_t animationOffset = Reserve(4);
        Reserve(count * sizeof(mstudioanim_t));
        studiohdr_t &header = At<studiohdr_t>(0);
        header.numbones = bones;
        header.boneindex = static_cast<int>(boneOffset);
        header.numbonecontrollers = controllers;
        header.bonecontrollerindex = static_cast<int>(controllerOffset);
        header.numseq = Sequences;
        header.seqindex = static_cast<int>(sequenceOffset);
        header.numseqgroups = Groups;
        header.seqgroupindex = static_cast<int>(groupOffset);
        header.numbodyparts = 1;
        header.bodypartindex = static_cast<int>(partOffset);
        header.numtransitions = 2;
        header.transitionindex = static_cast<int>(nodeOffset);
        for (int bone = 0; bone < bones; ++bone) {
            Bone(bone).parent = bone - 1;
            Bone(bone).value[0] = 1;
            for (int &controller : Bone(bone).bonecontroller) {
                controller = -1;
            }
        }
        for (int sequence = 0; sequence < Sequences; ++sequence) {
            Sequence(sequence).numframes = Frames;
            Sequence(sequence).numblends = 1;
            Sequence(sequence).fps = 10;
            Sequence(sequence).animindex = static_cast<int>(animationOffset);
        }
        At<mstudiobodyparts_t>(partOffset).nummodels = 2;
        At<mstudiobodyparts_t>(partOffset).base = 0;
    }

    // Returns the offset behind the reserved bytes.
    std::size_t Reserve(std::size_t size) {
        bytes.resize((bytes.size() + size + 3) / 4 * 4);
        return bytes.size();
    }

    template <typename Type>
    Type &At(std::size_t offset) {
        return *reinterpret_cast<Type *>(bytes.data() + offset);
    }

    mstudiobone_t &Bone(int index) {
        return At<mstudiobone_t>(boneOffset + index * sizeof(mstudiobone_t));
    }

    mstudioseqdesc_t &Sequence(int index) {
        return At<mstudioseqdesc_t>(sequenceOffset + index * sizeof(mstudioseqdesc_t));
    }
};

Model *CurrentModel = nullptr;
float Rotation[3][4];
float Bones[MAXSTUDIOBONES][3][4];

void *StudioAlloc(int number, size_t size) {
    return std::calloc(number, size);
}

void *StudioCheck(cache_user_s *cache) {
    return cache->data;
}

// The group file does not exist.
void StudioLoad(const char *, cache_user_s *) {
}

void *StudioData(model_t *) {
    return CurrentModel->bytes.data();
}

void SetupBones(Model &model, int bone = -1, float frame = 0, int sequence = 0) {
    static server_studio_api_t studio = {};
    studio.Mem_Calloc = StudioAlloc;
    studio.Cache_Check = StudioCheck;
    studio.LoadCacheFile = reinterpret_cast<decltype(studio.LoadCacheFile)>(StudioLoad);
    studio.Mod_Extradata = StudioData;
    sv_blending_interface_s *blending = nullptr;
    CHECK(Server_GetBlendingInterface(SV_BLENDING_INTERFACE_VERSION, &blending,
        reinterpret_cast<engine_studio_api_s *>(&studio), &Rotation[0][0], &Bones[0][0][0]));
    CurrentModel = &model;
    static model_t engineModel;
    const vec3_t zero = {0, 0, 0};
    const byte values[4] = {};
    SV_StudioSetupBones(&engineModel, frame, sequence, zero, zero, values, values, bone, nullptr);
}

void TestStudioBones() {
    // Every bone is one unit away from its parent.
    Model model(MAXSTUDIOBONES, 8);
    SetupBones(model);
    CHECK(Bones[0][0][3] == 1.0f && Bones[MAXSTUDIOBONES - 1][0][3] == static_cast<float>(MAXSTUDIOBONES));
    SetupBones(model, 5);
    CHECK(Bones[5][0][3] == 6.0f);

    Model tooMany(200);
    SetupBones(tooMany);
    Model manyControllers(4, 40);
    SetupBones(manyControllers);
    Model cycle(4);
    cycle.Bone(0).parent = 3;
    SetupBones(cycle, 3);
    Model farParent(4);
    farParent.Bone(1).parent = 5000;
    SetupBones(farParent);
}

void TestStudioSequences() {
    Model model(4);
    for (const float frame : {1e9f, -1e9f, std::numeric_limits<float>::quiet_NaN()}) {
        SetupBones(model, -1, frame);
    }
    for (const int sequence : {-1, 2, 100000}) {
        SetupBones(model, -1, 0, sequence);
        entvars_t vars = {};
        vars.sequence = sequence;
        float rate = 0;
        float speed = 0;
        GetSequenceInfo(model.bytes.data(), &vars, &rate, &speed);
        CHECK(GetSequenceFlags(model.bytes.data(), &vars) == 0);
    }
    for (const int group : {1, 40, -1}) {
        model.Sequence(0).seqgroup = group;
        SetupBones(model);
    }
}

void TestStudioTables() {
    Model model(4);
    int direction = 1;
    model.Sequence(1).entrynode = model.Sequence(1).exitnode = 1;
    for (const int node : {3, 100000, -100000}) {
        model.Sequence(0).entrynode = model.Sequence(0).exitnode = node;
        CHECK(FindTransition(model.bytes.data(), 0, 1, &direction) == 1);
    }
    entvars_t vars = {};
    for (const int group : {-1, 0, 1, 1000}) {
        SetBodygroup(model.bytes.data(), &vars, group, 1);
        CHECK(vars.body == 0 && GetBodygroup(model.bytes.data(), &vars, group) == 0);
    }
}

struct TestCase {
    const char *name;
    void (*run)();
};

constexpr TestCase Tests[] = {
    {"hud-text", TestHudText},
    {"show-message", TestShowMessage},
    {"logged-echo", TestLoggedEcho},
    {"logo", TestLogo},
    {"auto-buy-priority", TestAutoBuyPriority},
    {"map-cycle", TestMapCycle},
    {"map-votes", TestMapVotes},
    {"sentence-groups", TestSentenceGroups},
    {"unfinished-quote", TestUnfinishedQuote},
    {"nav-links", TestNavLinks},
    {"nav-grid", TestNavGrid},
    {"nav-places", TestNavPlaces},
    {"dead-pose", TestDeadPose},
    {"tank-spread", TestTankSpread},
    {"transition-entities", TestTransitionEntities},
    {"dead-players-leave", TestDeadPlayersLeave},
    {"saved-globals", TestSavedGlobals},
    {"saved-strings", TestSavedStrings},
    {"saved-entity-flags", TestSavedEntityFlags},
    {"studio-bones", TestStudioBones},
    {"studio-sequences", TestStudioSequences},
    {"studio-tables", TestStudioTables},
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
    std::fprintf(stderr, "usage: cs_server_hardening_tests <case>\n");
    return 2;
}
