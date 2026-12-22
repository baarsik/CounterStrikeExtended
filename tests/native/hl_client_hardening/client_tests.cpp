// Runs production Half-Life client functions on the data that a server, a map or a text file supplies.
#include "parsemsg.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#if defined(_WIN32)
#define stricmp _stricmp
#define strnicmp _strnicmp
#else
#include <strings.h>
#define stricmp strcasecmp
#define strnicmp strncasecmp
#endif
#undef min
#undef max
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))
#define FALSE 0
#define TRUE 1
#define VectorCopy(a, b) { (b)[0] = (a)[0]; (b)[1] = (a)[1]; (b)[2] = (a)[2]; }

namespace {

void Require(bool condition, const char* text) {
    if (!condition) {
        std::fprintf(stderr, "failed: %s\n", text);
        std::exit(1);
    }
}

#define REQUIRE(condition) Require(condition, #condition)

// Limits of the production headers
constexpr int MAX_PLAYERS = 64;
constexpr int MAX_TEAMS = 64;
constexpr int MAX_TEAM_NAME = 16;
constexpr int MAX_TEAMNAME_SIZE = 32;
constexpr int NUM_ROWS = MAX_PLAYERS + 10;
constexpr int MAX_PLAYER_NAME_LENGTH = 32;
constexpr int MAX_AMMO_TYPES = 32;
constexpr int MAX_WEAPONS = 32;
constexpr int MAX_COMMAND_SIZE = 256;
constexpr int MAX_PHYSENTS = 600;
constexpr int HUD_ACTIVE = 1;
constexpr int HISTSLOT_WEAP = 2;
constexpr int TEAM_NO = 0;
constexpr int TEAM_YES = 1;
constexpr int TEAM_SPECTATORS = 2;
constexpr int TEAM_BLANK = 3;
constexpr int PORT_MASTER = 27010;
constexpr const char* VALVE_MASTER_ADDRESS = "half-life.example:27010";
constexpr const char* MASTER_PARSE_FILE = "valvecomm.lst";

using qboolean = int;
using vec3_t = float[3];
using HSPRITE = int;

struct wrect_t {
    int left;
    int right;
    int top;
    int bottom;
};

struct netadr_t {
    int type;
};

struct model_s {
    char name[64];
    char* entities;
};

struct cl_entity_t {
    int index;
    vec3_t origin;
    vec3_t angles;
    model_s* model;
};

struct cvar_t {
    float value;
};

struct pmtrace_t {
    int ent;
    vec3_t deltavelocity;
};

struct physent_t {
    int info;
};

struct playermove_t {
    int numphysent;
    physent_t physents[MAX_PHYSENTS];
    int numvisent;
    physent_t visents[MAX_PHYSENTS];
    int numtouch;
    pmtrace_t touchindex[MAX_PHYSENTS];
    int afterTouches;
    void (*Con_DPrintf)(const char*, ...);
};

struct hud_player_info_t {
    char* name;
    short ping;
    short packetloss;
    bool thisplayer;
};

struct extra_player_info_t {
    short frags;
    short deaths;
    short playerclass;
    short teamnumber;
    char teamname[MAX_TEAM_NAME];
    char afterName[4];
};

struct team_info_t {
    char name[MAX_TEAM_NAME];
    short frags;
    short deaths;
    short ping;
    short packetloss;
    short ownteam;
    short players;
    int already_drawn;
    int scores_overriden;
    int teamnumber;
};

hud_player_info_t g_PlayerInfoList[MAX_PLAYERS + 1];
extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];
team_info_t g_TeamInfo[MAX_TEAMS + 1];
playermove_t movement;
playermove_t* pmove = &movement;
cl_entity_t entities[MAX_PLAYERS + 1];
model_s world;
model_s weapon;
std::string command;
std::string file;
std::vector<std::string> resolved;
bool entityMissing;
bool spectateOnly;
int modelIndex;

void Quiet(const char*, ...) {
}

cl_entity_t* GetEntity(int index) {
    return entityMissing ? nullptr : &entities[index];
}

// Reads one word like the engine: a token that fills the buffer has no terminator.
char* ParseFile(char* data, char* token) {
    constexpr std::size_t TokenBytes = 1024;
    std::string word;
    while (data && *data && static_cast<unsigned char>(*data) <= ' ') {
        ++data;
    }
    if (!data || !*data) {
        token[0] = '\0';
        return nullptr;
    }
    if (*data == '"') {
        ++data;
        while (*data && *data != '"') {
            word += *data++;
        }
        data += *data == '"';
    } else {
        do {
            word += *data++;
        } while (static_cast<unsigned char>(*data) > ' ');
    }
    std::strncpy(token, word.c_str(), TokenBytes);
    return data;
}

struct NetApi {
    int (*StringToAdr)(char*, netadr_t*);
    const char* (*ValueForKey)(const char*, const char*);
};

int StringToAdr(char* text, netadr_t*) {
    resolved.push_back(text);
    return 1;
}

const char* AddressOf(const char* info, const char*) {
    return info;
}

NetApi netApi{StringToAdr, AddressOf};
NetApi* NET_API = &netApi;

struct EventApi {
    int (*EV_FindModelIndex)(const char*);
};

int FindModelIndex(const char* name) {
    REQUIRE(!std::strncmp(name, "models/v_", 9));
    return 7;
}

EventApi eventApi{FindModelIndex};

struct Engine {
    cl_entity_t* (*GetEntityByIndex)(int) = GetEntity;
    char* (*COM_ParseFile)(char*, char*) = ParseFile;
    void (*Con_DPrintf)(const char*, ...) = Quiet;
    int (*IsSpectateOnly)() = [] {
        return static_cast<int>(spectateOnly);
    };
    void (*pfnServerCmd)(char*) = [](char* text) {
        command = text;
    };
    int (*CheckParm)(const char*, char**) = [](const char*, char**) {
        return 0;
    };
    void* (*COM_LoadFile)(const char*, int, int*) = [](const char*, int, int*) -> void* {
        return file.empty() ? nullptr : &file[0];
    };
    void (*COM_FreeFile)(void*) = [](void*) {
    };
    const char* (*pfnGetLevelName)() = nullptr;
    NetApi* pNetAPI = &netApi;
    EventApi* pEventAPI = &eventApi;
} gEngfuncs;

struct {
    model_s* GetModelByIndex(int index) {
        modelIndex = index;
        return index ? &weapon : nullptr;
    }
} IEngineStudio;

void EngineClientCmd(const char* text) {
    command = text;
}

void ConsolePrint(const char*) {
}

float CVAR_GET_FLOAT(const char*) {
    return 6.0f;
}

float* GetClientColor(int client) {
    static float color[3];
    REQUIRE(client >= 0 && client <= MAX_PLAYERS);
    return color;
}

int lastAmmo = -1;
int lastPickup = -1;

struct {
    void SetAmmo(int index, int) {
        static int counts[MAX_AMMO_TYPES];
        counts[index] = 1;
        lastAmmo = index;
    }
} gWR;

struct {
    void AddToHistory(int, int index) {
        lastPickup = index;
    }
} gHR;

struct CHudAmmo {
    int MsgFunc_AmmoX(const char*, int, void*);
    int MsgFunc_WeapPickup(const char*, int, void*);
};

struct CHudDeathNotice {
    int m_iFlags = 0;
    int m_HUD_d_skull = 0;
    int MsgFunc_DeathMsg(const char*, int, void*);
};

struct CHudServers {
    char m_szToken[1024];
    int LoadMasterAddresses(int, int*, netadr_t*);
};

struct CHudSpectator {
    cvar_t autoDirector{};
    cvar_t* m_autoDirector = &autoDirector;
    vec3_t m_cameraOrigin{};
    vec3_t m_cameraAngles{};
    void DeathMessage(int) {
    }
    bool IsActivePlayer(cl_entity_t*) {
        return false;
    }
    void FindPlayer(const char*);
};

struct Hud {
    float m_flTime = 0;
    int m_Teamplay = 1;
    int m_iSpriteCount = 0;
    HSPRITE* m_rghSprites = nullptr;
    wrect_t* m_rgrcRects = nullptr;
    CHudSpectator m_Spectator;
    int GetSpriteIndex(const char*) {
        return -1;
    }
#include "sprites.inc"
} gHUD;

struct ScorePanel {
    int m_iNumTeams = 0;
    int m_iRows = 0;
    int m_iSortedRows[NUM_ROWS]{};
    int m_iIsATeam[NUM_ROWS]{};
    bool m_bHasBeenSorted[MAX_PLAYERS]{};
    void SortTeams();
    void SortPlayers(int, char*);
    void AddRow(int, int);
    void RebuildTeams();
    void Update() {
    }
    void DeathMsg(int, int) {
    }
};

struct TeamFortressViewport {
    ScorePanel* m_pScoreBoard = nullptr;
    int m_iValidClasses[5]{1, 2, 3, 4, 5};
    char m_sTeamNames[5][MAX_TEAMNAME_SIZE]{"none", "red", "blue", "green", "yellow"};
#include "team_names.inc"
    void GetAllPlayersInfo() {
    }
    void DeathMsg(int, int) {
    }
    void MsgFunc_ResetFade(const char*, int, void*) {
    }
    int MsgFunc_TeamInfo(const char*, int, void*);
    int MsgFunc_TeamScore(const char*, int, void*);
} viewport;
TeamFortressViewport* gViewPort = &viewport;

struct Title {
    std::string text;
    void setText(const char* format, ...) {
        char buffer[256];
        va_list arguments;
        va_start(arguments, format);
        std::vsnprintf(buffer, sizeof(buffer), format, arguments);
        va_end(arguments);
        text = buffer;
    }
};

struct Briefing {
    std::string file;
    void BindFile(const char* name, const char*) {
        file = name;
    }
};

struct CTeamMenuPanel {
    bool m_bUpdatedMapName = false;
    Title title;
    Briefing briefing;
    Title* m_pMapTitle = &title;
    Briefing* m_pBriefing = &briefing;
    void Update();
};

struct ServerBrowser {
    int m_nMouseOverRow = 0;
    const char* info = "";
    const char* ServersGetInfo(int) {
        return info;
    }
    void DoCancel() {
    }
#include "connect.inc"
};

int g_iUser2 = 0;
int iJumpSpectator = 0;
vec3_t vJumpOrigin;
vec3_t vJumpAngles;

void V_GetChasePos(int, float*, float*, float*) {
}

void AngleVectors(const float*, float* forward, float*, float*) {
    forward[0] = 1;
    forward[1] = forward[2] = 0;
}

void VectorNormalize(float*) {
}

void VectorMA(const float* start, float scale, const float* direction, float* end) {
    for (int axis = 0; axis < 3; ++axis) {
        end[axis] = start[axis] + scale * direction[axis];
    }
}

#include "client.inc"

// The packet is an exact heap block, so that reads past its end are reported.
template <class Function> int Send(const std::vector<unsigned char>& bytes, Function handler) {
    std::vector<unsigned char> packet(bytes);
    packet.shrink_to_fit();
    return handler(static_cast<int>(packet.size()), packet.data());
}

int SendDeath(const std::vector<unsigned char>& bytes) {
    CHudDeathNotice notice;
    return Send(bytes, [&](int size, void* data) {
        return notice.MsgFunc_DeathMsg("DeathMsg", size, data);
    });
}

void DeathMessage() {
    char killer[] = "killer";
    g_PlayerInfoList[1].name = killer;
    REQUIRE(SendDeath({1, 2, '9', 0}) == 1);
    REQUIRE(!std::strcmp(rgDeathNoticeList[0].szKiller, "killer"));
    REQUIRE(SendDeath({1, 255, 's', 'e', 'n', 't', 'r', 'y', 0}) == 1);
    REQUIRE(rgDeathNoticeList[1].iNonPlayerKill == TRUE);
    REQUIRE(SendDeath({0, MAX_PLAYERS}) == 1);
    REQUIRE(SendDeath({}) == 0);
    REQUIRE(SendDeath({1}) == 0);
    REQUIRE(SendDeath({MAX_PLAYERS + 1, 1}) == 0);
    REQUIRE(SendDeath({255, 1}) == 0);
}

void AmmoMessages() {
    CHudAmmo ammo;
    const auto ammoX = [&](int size, void* data) {
        return ammo.MsgFunc_AmmoX("AmmoX", size, data);
    };
    const auto pickup = [&](int size, void* data) {
        return ammo.MsgFunc_WeapPickup("WeapPickup", size, data);
    };
    REQUIRE(Send({MAX_AMMO_TYPES - 1, 5}, ammoX) == 1 && lastAmmo == MAX_AMMO_TYPES - 1);
    REQUIRE(Send({}, ammoX) == 0);
    REQUIRE(Send({MAX_AMMO_TYPES, 5}, ammoX) == 0);
    REQUIRE(Send({0}, pickup) == 1 && lastPickup == 0);
    REQUIRE(Send({}, pickup) == 0 && lastPickup == 0);
    REQUIRE(Send({MAX_WEAPONS}, pickup) == 0 && lastPickup == 0);
}

void TracerCount() {
    constexpr int kPlayers = 32;
    int* first = EV_TracerCount(1);
    int* last = EV_TracerCount(kPlayers);
    REQUIRE(last - first == kPlayers - 1);
    for (const int index : {-1, 0, kPlayers + 1, 4095}) {
        int* other = EV_TracerCount(index);
        ++*other;
        REQUIRE(other < first || other > last);
    }
}

void WaterDistance() {
    for (int distance = -1024; distance <= 1024; ++distance) {
        REQUIRE(V_LimitWaterDist(static_cast<float>(distance)) == distance);
    }
    REQUIRE(V_LimitWaterDist(4.9f) == 4 && V_LimitWaterDist(-4.9f) == -4);
    REQUIRE(V_LimitWaterDist(1e30f) == 1024 && V_LimitWaterDist(-INFINITY) == -1024);
    REQUIRE(V_LimitWaterDist(NAN) == -1024);
}

void WeaponModel() {
    std::strcpy(weapon.name, "models/p_9mmAR.mdl");
    REQUIRE(V_FindViewModelByWeaponModel(1) == 7);
    std::strcpy(weapon.name, "models/p_satchel.mdl");
    REQUIRE(V_FindViewModelByWeaponModel(1) == 7);
    std::strcpy(weapon.name, "models/unknown.mdl");
    REQUIRE(V_FindViewModelByWeaponModel(1) == 0);
    REQUIRE(V_FindViewModelByWeaponModel(0) == 0);
}

void MapChase() {
    vec3_t view{10, 20, 0};
    vec3_t origin{1, 2, 4};
    vec3_t angles{};
    entities[3].origin[1] = 50;
    V_GetMapChasePosition(3, view, origin, angles);
    REQUIRE(origin[1] == 50);
    vec3_t roaming{1, 2, 4};
    vec3_t missing{1, 2, 4};
    V_GetMapChasePosition(0, view, roaming, angles);
    entityMissing = true;
    V_GetMapChasePosition(3, view, missing, angles);
    REQUIRE(!std::memcmp(roaming, missing, sizeof(missing)));
}

int FindCamera(const std::string& text, float* origin, float* angles) {
    std::vector<char> data(text.begin(), text.end());
    data.push_back('\0');
    world.entities = data.data();
    entities[0].model = &world;
    char name[] = "trigger_camera";
    return UTIL_FindEntityInMap(name, origin, angles);
}

void MapEntities() {
    vec3_t origin{};
    vec3_t angles{};
    const std::string camera = "{ \"classname\" \"trigger_camera\" \"origin \" \"1 2 3\" \"angle\" \"90\" }";
    REQUIRE(FindCamera(camera, origin, angles) == 1);
    REQUIRE(origin[0] == 1 && origin[1] == 2 && origin[2] == 3 && angles[1] == 90);
    for (const std::size_t length : {255u, 256u, 300u, 1023u, 1024u, 5000u}) {
        const std::string text(length, 'k');
        origin[0] = 0;
        REQUIRE(FindCamera("{ \"" + text + "\" \"" + text + "\" }\n" + camera, origin, angles) == 1);
        REQUIRE(origin[0] == 1);
        REQUIRE(FindCamera("{ \"" + text, origin, angles) == 0);
    }
}

void FollowPlayer() {
    CHudSpectator spectator;
    spectator.FindPlayer("player");
    REQUIRE(command == "follow player");
    const std::string name(31, 'n');
    spectator.FindPlayer(name.c_str());
    REQUIRE(command == "follow " + name);
    spectator.FindPlayer(std::string(300, 'n').c_str());
    REQUIRE(command.size() == MAX_COMMAND_SIZE - 1);
}

int SendTeam(int client, const std::string& name) {
    std::vector<unsigned char> bytes{static_cast<unsigned char>(client)};
    bytes.insert(bytes.end(), name.begin(), name.end());
    bytes.push_back(0);
    return Send(bytes, [](int size, void* data) {
        return viewport.MsgFunc_TeamInfo("TeamInfo", size, data);
    });
}

void Teams() {
    static char name[] = "player";
    ScorePanel board;
    viewport.m_pScoreBoard = &board;
    for (int i = 1; i < MAX_PLAYERS; ++i) {
        g_PlayerInfoList[i].name = name;
        std::strcpy(g_PlayerExtraInfo[i].afterName, "xyz");
        SendTeam(i, i % 2 ? "red" : "blue");
    }
    board.SortTeams();
    constexpr int kTwoTeamRows = MAX_PLAYERS - 1 + 4;
    REQUIRE(board.m_iNumTeams == 2 && board.m_iRows == kTwoTeamRows);
    REQUIRE(board.m_iIsATeam[0] == TEAM_YES && board.m_iIsATeam[1] == TEAM_NO);
    REQUIRE(board.m_iIsATeam[kTwoTeamRows - 1] == TEAM_BLANK);

    const std::string longName = "team-name-over-the-limit";
    SendTeam(1, longName);
    REQUIRE(g_PlayerExtraInfo[1].teamname == longName.substr(0, MAX_TEAM_NAME - 1));
    REQUIRE(!std::strcmp(g_TeamInfo[1].name, g_PlayerExtraInfo[1].teamname));
    std::vector<unsigned char> score(longName.begin(), longName.end());
    score.insert(score.end(), {0, 7, 0, 3, 0});
    Send(score, [](int size, void* data) {
        return viewport.MsgFunc_TeamScore("TeamScore", size, data);
    });
    REQUIRE(g_TeamInfo[1].frags == 7 && g_TeamInfo[1].deaths == 3);

    // One team per player needs more rows than the scoreboard has.
    for (int i = 1; i < MAX_PLAYERS; ++i) {
        SendTeam(i, "team" + std::to_string(i));
    }
    ScorePanel crowded;
    crowded.m_iNumTeams = board.m_iNumTeams;
    crowded.SortTeams();
    REQUIRE(crowded.m_iNumTeams == MAX_PLAYERS - 1 && crowded.m_iRows == NUM_ROWS);
}

void TeamNames() {
    REQUIRE(!std::strcmp(viewport.GetTeamName(4), "yellow") && viewport.GetValidClasses(4) == 5);
    for (const int team : {-1, 5, 32767}) {
        REQUIRE(!viewport.HasTeamName(team));
        REQUIRE(viewport.GetTeamName(team)[0] == '\0' && viewport.GetValidClasses(team) == 0);
    }
}

void Sprites() {
    HSPRITE sprites[]{11, 12};
    wrect_t rects[]{{1, 2, 3, 4}, {5, 6, 7, 8}};
    gHUD.m_iSpriteCount = 2;
    gHUD.m_rghSprites = sprites;
    gHUD.m_rgrcRects = rects;
    REQUIRE(gHUD.GetSprite(1) == 12 && &gHUD.GetSpriteRect(1) == &rects[1]);
    for (const int index : {-1, 2, 1000}) {
        REQUIRE(gHUD.GetSprite(index) == 0 && gHUD.GetSpriteRect(index).right == 0);
    }
}

void CheckLevel(const char* name, const char* title, const char* briefing) {
    static const char* level;
    level = name;
    gEngfuncs.pfnGetLevelName = [] {
        return level;
    };
    CTeamMenuPanel menu;
    menu.Update();
    REQUIRE(menu.title.text == title && menu.briefing.file == briefing);
}

void LevelNames() {
    CheckLevel("maps/crossfire.bsp", "crossfire", "maps/crossfire.txt");
    CheckLevel("maps\\bounce.bsp", "bounce", "maps\\bounce.txt");
    CheckLevel("crossfire.bsp", "crossfire", "crossfire.txt");
    CheckLevel("maps/crossfire", "crossfire", "maps/crossfire.txt");
    CheckLevel("%n%s", "%n%s", "%n%s.txt");
}

void MasterServers() {
    const std::string longName(500, 'm');
    file = "Master { first.example : 27010 " + longName + " : 27010 second.example : 0 }";
    CHudServers servers;
    netadr_t addresses[4]{};
    int count = 0;
    REQUIRE(servers.LoadMasterAddresses(4, &count, addresses) == 1);
    REQUIRE(count == 2);
    REQUIRE(resolved == (std::vector<std::string>{"first.example:27010", "second.example:27010"}));
}

void CheckConnect(const char* address, const char* expected) {
    ServerBrowser browser;
    browser.info = address;
    command.clear();
    browser.DoConnect();
    REQUIRE(command == expected);
}

void Connect() {
    CheckConnect("192.0.2.1:27015", "connect 192.0.2.1:27015\n");
    CheckConnect("loopback", "connect loopback\n");
    CheckConnect("", "");
    CheckConnect("192.0.2.1;quit", "");
    CheckConnect("192.0.2.1\nquit", "");
    CheckConnect("192.0.2.1 \"x", "");
}

void Movement() {
    movement.Con_DPrintf = Quiet;
    movement.afterTouches = 42;
    vec3_t velocity{};
    for (int i = 0; i < MAX_PHYSENTS; ++i) {
        pmtrace_t trace{};
        trace.ent = i;
        REQUIRE(PM_AddToTouched(trace, velocity));
    }
    pmtrace_t extra{};
    extra.ent = MAX_PHYSENTS;
    REQUIRE(!PM_AddToTouched(extra, velocity));
    REQUIRE(movement.numtouch == MAX_PHYSENTS && movement.afterTouches == 42);

    movement.numphysent = movement.numvisent = MAX_PHYSENTS;
    movement.physents[MAX_PHYSENTS - 1].info = 9;
    movement.visents[MAX_PHYSENTS - 1].info = 8;
    REQUIRE(PM_GetPhysEntInfo(MAX_PHYSENTS - 1) == 9 && PM_GetVisEntInfo(MAX_PHYSENTS - 1) == 8);
    REQUIRE(PM_GetPhysEntInfo(MAX_PHYSENTS) == -1 && PM_GetVisEntInfo(MAX_PHYSENTS) == -1);
}

} // namespace

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> scenarios = {
        {"death-message", DeathMessage},
        {"ammo-messages", AmmoMessages},
        {"tracer-count", TracerCount},
        {"water-distance", WaterDistance},
        {"weapon-model", WeaponModel},
        {"map-chase", MapChase},
        {"map-entities", MapEntities},
        {"follow-player", FollowPlayer},
        {"teams", Teams},
        {"team-names", TeamNames},
        {"sprites", Sprites},
        {"level-names", LevelNames},
        {"master-servers", MasterServers},
        {"connect", Connect},
        {"movement", Movement},
    };
    const auto scenario = argc == 2 ? scenarios.find(argv[1]) : scenarios.end();
    if (scenario == scenarios.end()) {
        std::fprintf(stderr, "usage: hl_client_tests <scenario>\n");
        return 2;
    }
    scenario->second();
    return 0;
}
