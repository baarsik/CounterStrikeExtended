#include "parsemsg.h"
#include "resource_text.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <strings.h>
#define _snprintf snprintf
#define _strnicmp strncasecmp
#define stricmp strcasecmp
#define strnicmp strncasecmp
#endif

#define ARRAYSIZE(array) (sizeof(array) / sizeof((array)[0]))
#define ASSERT_AT(expression, line) assert(expression)
#define VectorCopy(from, to) ((to)[0] = (from)[0], (to)[1] = (from)[1], (to)[2] = (from)[2])
#undef min
#undef max

// Stubs of the client types that the production bodies use. Sizes that matter to them match the client's.
constexpr int MAX_PLAYERS = 64;
constexpr int MAX_PLAYER_NAME_LENGTH = 32;
constexpr int MAX_AMMO_TYPES = 32;
constexpr int MAX_WEAPONS = 32;
constexpr int MAX_WEAPON_NAME = 128;
constexpr int MAX_TEAMS = 64;
constexpr int MAX_HOSTAGES = 24;
constexpr int HISTSLOT_WEAP = 1;
constexpr int ScreenWidth = 640;
constexpr int ScreenHeight = 480;

using HSPRITE = int;
using std::max;

struct Vector {
    float x;
    float y;
    float z;

    float& operator[](int axis) {
        return axis == 0 ? x : axis == 1 ? y : z;
    }
};

struct wrect_t {
    int left;
    int right;
    int top;
    int bottom;
};

struct cvar_t {
    float value;
};

struct model_t {
    char* entities;
};

struct cl_entity_t {
    int index;
    model_t* model;
    float origin[3];
    float angles[3];
};

struct client_sprite_t {
    char szName[64];
    char szSprite[64];
    int hspr;
    int iRes;
    wrect_t rc;
};

struct WEAPON {
    char szName[MAX_WEAPON_NAME];
    HSPRITE hActive;
    wrect_t rcActive;
    HSPRITE hInactive;
    wrect_t rcInactive;
    HSPRITE hAmmo;
    wrect_t rcAmmo;
    HSPRITE hAmmo2;
    wrect_t rcAmmo2;
    HSPRITE hCrosshair;
    wrect_t rcCrosshair;
    HSPRITE hAutoaim;
    wrect_t rcAutoaim;
    HSPRITE hZoomedCrosshair;
    wrect_t rcZoomedCrosshair;
    HSPRITE hZoomedAutoaim;
    wrect_t rcZoomedAutoaim;
};

struct hostage_info_t {
    Vector origin;
    float radarflash;
    int radarflashon;
    int radarflashes;
    bool dead;
    char teamname[16];
};

struct extra_player_info_t {
    bool vip;
};

struct hud_player_info_t {
    const char* name;
};

std::string g_command;
std::string g_file;
std::string g_loadedList;
std::string g_corpseModel;
cl_entity_t g_entities[MAX_PLAYERS + 1];
client_sprite_t g_sprites[1];
int g_spriteCount;
bool g_spectateOnly;

char* ParseFile(char* data, char* token) {
    constexpr int tokenBytes = 1024;
    int length = 0;
    token[0] = 0;
    if (!data) {
        return nullptr;
    }
    while (*data && *data <= ' ') {
        ++data;
    }
    if (!*data) {
        return nullptr;
    }
    const bool quoted = *data == '"';
    data += quoted;
    const bool single = !quoted && std::strchr("{}", *data);
    while (*data && (quoted ? *data != '"' : *data > ' ') && length < tokenBytes - 1) {
        token[length++] = *data++;
        if (single) {
            break;
        }
    }
    token[length] = 0;
    return data + (quoted && *data == '"');
}

struct {
    int IsSpectateOnly() {
        return g_spectateOnly;
    }
    double GetClientTime() {
        return 1.0;
    }
    void Con_DPrintf(const char*, ...) {
    }
    void pfnServerCmd(const char* text) {
        g_command = text;
    }
    void pfnClientCmd(const char* text) {
        g_command = text;
    }
    void* COM_LoadFile(const char*, int, int*) {
        return g_file.empty() ? nullptr : g_file.data();
    }
    void COM_FreeFile(void*) {
    }
    char* COM_ParseFile(char* data, char* token) {
        return ParseFile(data, token);
    }
    cl_entity_t* GetEntityByIndex(int index) {
        return &g_entities[index];
    }
    void pfnDrawSetTextColor(float, float, float) {
    }
    void pfnVGUI2DrawCharacter(int, int, wchar_t, int) {
        ++drawn;
    }
    int drawn = 0;
} gEngfuncs;

client_sprite_t* SPR_GetList(const char* name, int* count) {
    g_loadedList = name;
    *count = g_spriteCount;
    return g_sprites;
}

client_sprite_t* GetSpriteList(client_sprite_t* list, const char* name, int, int count) {
    return count && !std::strcmp(list->szName, name) ? list : nullptr;
}

HSPRITE SPR_Load(const char* name) {
    return static_cast<HSPRITE>(std::strlen(name));
}

namespace vgui2 {

struct Surface {
    int GetFontTall(int) {
        return 10;
    }
    void GetCharABCwide(int, wchar_t, int& a, int& b, int& c) {
        a = c = 0;
        b = 1;
    }
};

Surface* surface() {
    static Surface instance;
    return &instance;
}

struct Panel {
};

struct MenuItem {
    void SetChecked(bool) {
    }
};

struct Menu : Panel {
    std::vector<std::string> items;
    std::vector<Menu*> children;

    Menu(Panel*, const char*) {
    }
    ~Menu() {
        for (Menu* child : children) {
            delete child;
        }
    }
    void SetVisible(bool) {
    }
    void AddCascadingMenuItem(const char* text, Panel*, Menu* child, void*) {
        items.push_back(text);
        children.push_back(child);
    }
    void AddMenuItem(const char* text, const char*, Panel*, void*) {
        items.push_back(text);
    }
    void AddCheckableMenuItem(const char* text, const char*, Panel*, void*) {
        items.push_back(text);
    }
    int GetItemCount() {
        return static_cast<int>(items.size());
    }
    int GetMenuID(int row) {
        return row;
    }
    MenuItem* GetMenuItem(int) {
        static MenuItem item;
        return &item;
    }
};

} // namespace vgui2

using namespace vgui2;

struct ClientDll {
    int GetMaxPlayers() {
        return MAX_PLAYERS;
    }
    void* COM_LoadFile(const char*, int, int* bytes) {
        *bytes = static_cast<int>(g_file.size());
        return g_file.data();
    }
    void COM_FreeFile(void*) {
    }
    char* COM_ParseFile(char* data, char* token) {
        return ParseFile(data, token);
    }
    const char* GetLevelName() {
        return "maps/de_dust.bsp";
    }
};

struct ViewPort {
    ClientDll* GetClientDllInterface() {
        static ClientDll instance;
        return &instance;
    }
    void GetAllPlayersInfo() {
    }
    void UpdateSpectatorPanel() {
    }
    void UpdateBuyPresets() {
    }
};

ViewPort g_viewPort;
ViewPort* gViewPortInterface = &g_viewPort;
ViewPort* gCSViewPortInterface = &g_viewPort;

template <class T> struct MenuStack {
    std::vector<T> entries;

    void Push(T entry) {
        entries.push_back(entry);
    }
    void Pop() {
        entries.pop_back();
    }
    T Top() {
        return entries.back();
    }
};

struct CCreateCommandComboMenu {
    MenuStack<Menu*> m_pMenuStack;
    int m_iDepth = 0;
    int m_iIgnoreDepth = 0;

    Menu* CreateCommandMenu(char* file, int team, Panel* parent);
    Menu* CreateCustomButton(Panel*, Menu*, char*, char*, char*, bool) {
        return nullptr;
    }
    bool IsCustomToken(const char*) {
        return false;
    }
};

int g_characterWidth = 1;

struct CHudVGUI2Print {
    int m_hudfont = 1;

    int DrawVGUI2String(wchar_t* text, int x, int y, float r, float g, float b);
    void GetStringSize(wchar_t* text, int* width, int* height) {
        *width = static_cast<int>(std::wcslen(text)) * g_characterWidth;
        *height = 10;
    }
};

constexpr int CHAT_LINE_CHARACTERS = 256;

struct SayTextLine {
    wchar_t text[CHAT_LINE_CHARACTERS] = {};

    wchar_t* GetText() {
        return text;
    }
    void Colorize() {
    }
    int GetSource() {
        return 0;
    }
    void SetSource(int) {
    }
};

// The chat cases start with free lines.
int ScrollTextUp() {
    std::abort();
}

struct CHudSayText {
    int line_height = 0;

    void EnsureTextFitsInOneLineAndWrapIfHaveTo(int line);
};

struct CHud {
    CHudVGUI2Print m_VGUI2Print;
    void MsgFunc_HostagePos(const char*, int size, void* buffer);
    void MsgFunc_HostageK(const char*, int size, void* buffer);
    int MsgFunc_HLTV(const char*, int size, void* buffer);
    void SendAutoBuyString();
    void SendRebuyString();

    float m_flTime = 5.0f;
    int m_PlayerFOV[MAX_PLAYERS] = {};
};

struct CHudHealth {
    int MsgFunc_ClCorpse(const char*, int size, void* buffer);
};

struct CHudAmmo {
    int MsgFunc_AmmoX(const char*, int size, void* buffer);
    int MsgFunc_WeapPickup(const char*, int size, void* buffer);
};

struct WeaponsResource {
    int riAmmo[MAX_AMMO_TYPES] = {};

    void LoadWeaponSprites(WEAPON* weapon);
    void SetAmmo(int index, int count) {
        riAmmo[index] = count;
    }
};

struct HistoryResource {
    int iHistoryGap = 0;
    int additions[MAX_WEAPONS] = {};

    void AddToHistory(int, int index) {
        ++additions[index];
    }
};

struct CHudSpectator {
    float m_cameraOrigin[3];
    float m_cameraAngles[3];

    void FindPlayer(const char* name);
};

constexpr int SCOREBOARD_TEAMS = 5;

struct ScoreBoard {
    std::string names[SCOREBOARD_TEAMS];
    int frags[SCOREBOARD_TEAMS] = {};

    const char* GetTeamName(int team) {
        return team >= 0 && team < SCOREBOARD_TEAMS && !names[team].empty() ? names[team].c_str() : nullptr;
    }
    void SetTeamName(int team, const char* name) {
        names[team] = name;
    }
    void SetTeamDetails(int team, int score, int) {
        if (team >= 0 && team < SCOREBOARD_TEAMS) {
            frags[team] = score;
        }
    }
};

struct CounterStrikeViewport {
    ScoreBoard board;
    ScoreBoard* m_pClientScoreBoard = &board;
    char* m_sTeamNames[SCOREBOARD_TEAMS] = {};
    int m_iNumTeams = 0;

    ~CounterStrikeViewport() {
        for (char* name : m_sTeamNames) {
            std::free(name);
        }
    }
    int GetNumberOfTeams() {
        return m_iNumTeams;
    }
    int MsgFunc_TeamScore(const char*, int size, void* buffer);
};

CHud gHUD;
WeaponsResource gWR;
HistoryResource gHR;
hostage_info_t g_HostageInfo[MAX_HOSTAGES + 1];
extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];
hud_player_info_t g_PlayerInfoList[MAX_PLAYERS + 1];
const char* sPlayerModelFiles[] = {"models/player.mdl"};
cvar_t g_fov{90.0f};
cvar_t* default_fov = &g_fov;
cvar_t g_minimumModels{0.0f};
cvar_t* cl_minmodels = &g_minimumModels;
cvar_t* cl_min_t = nullptr;
cvar_t* cl_min_ct = nullptr;
int g_iUser2;
int iJumpSpectator;
float vJumpOrigin[3];
float vJumpAngles[3];
int g_legacyHealthUpdates;

void RadarHooks_OnHostage(int, const Vector&) {
}

void RadarHooks_OnHostageKilled(int) {
}

void CSE_UpdateLegacyHealth(int, int) {
    ++g_legacyHealthUpdates;
}

void CSE_ResetExtendedStats(bool) {
}

bool BIsValidTModelIndex(int) {
    return false;
}

bool BIsValidCTModelIndex(int) {
    return false;
}

bool IsActivePlayer(cl_entity_t*) {
    return true;
}

void CreateCorpse(Vector, Vector, const char* model, float, int, int) {
    g_corpseModel = model;
}

void UTIL_StringToVector(float* vector, const char* text) {
    std::sscanf(text, "%f %f %f", &vector[0], &vector[1], &vector[2]);
}

#include "bodies.inc"

struct SpriteRects {
    wrect_t* m_rgrcRects;

    SPRITE_RECT_MEMBERS
};

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition);        \
            std::exit(1);                                                       \
        }                                                                       \
    } while (false)

// Exact-size heap copies let the address sanitizer see a read past the message.
struct Message {
    std::vector<unsigned char> bytes;

    Message(std::initializer_list<int> values) {
        for (int value : values) {
            bytes.push_back(static_cast<unsigned char>(value));
        }
        bytes.shrink_to_fit();
    }
    int size() const {
        return static_cast<int>(bytes.size());
    }
    void* data() {
        return bytes.data();
    }
};

void TestFloat() {
    Message full{0, 0, 0xc0, 0x3f};
    BEGIN_READ(full.data(), full.size());
    CHECK(READ_FLOAT() == 1.5f);
    CHECK(READ_OK());
    Message cut{0, 0, 0xc0};
    BEGIN_READ(cut.data(), cut.size());
    CHECK(READ_FLOAT() == -1.0f);
    CHECK(!READ_OK());
}

void TestHostages() {
    Message position{1, 24, 8, 0, 16, 0, 24, 0};
    gHUD.MsgFunc_HostagePos(nullptr, position.size(), position.data());
    CHECK(g_HostageInfo[MAX_HOSTAGES].origin.x == 1.0f);
    CHECK(g_HostageInfo[MAX_HOSTAGES].radarflashon == 1);
    Message killed{24};
    gHUD.MsgFunc_HostageK(nullptr, killed.size(), killed.data());
    CHECK(g_HostageInfo[MAX_HOSTAGES].dead);
    Message beyond{1, 25, 8, 0, 16, 0, 24, 0};
    gHUD.MsgFunc_HostagePos(nullptr, beyond.size(), beyond.data());
    Message cut{1};
    gHUD.MsgFunc_HostagePos(nullptr, cut.size(), cut.data());
    gHUD.MsgFunc_HostageK(nullptr, 0, cut.data());
}

void TestAmmo() {
    CHudAmmo ammo;
    Message full{31, 90};
    CHECK(ammo.MsgFunc_AmmoX(nullptr, full.size(), full.data()) == 1);
    CHECK(gWR.riAmmo[31] == 90);
    Message weapon{31};
    CHECK(ammo.MsgFunc_WeapPickup(nullptr, weapon.size(), weapon.data()) == 1);
    CHECK(gHR.additions[31] == 1);
    Message beyond{32, 1};
    CHECK(ammo.MsgFunc_AmmoX(nullptr, beyond.size(), beyond.data()) == 0);
    CHECK(ammo.MsgFunc_WeapPickup(nullptr, beyond.size(), beyond.data()) == 0);
    CHECK(ammo.MsgFunc_AmmoX(nullptr, 0, beyond.data()) == 0);
    CHECK(ammo.MsgFunc_WeapPickup(nullptr, 0, beyond.data()) == 0);
}

void TestHltv() {
    g_spectateOnly = true;
    Message one{63, 40};
    gHUD.MsgFunc_HLTV(nullptr, one.size(), one.data());
    CHECK(gHUD.m_PlayerFOV[63] == 40);
    Message everyone{0, 0};
    gHUD.MsgFunc_HLTV(nullptr, everyone.size(), everyone.data());
    CHECK(gHUD.m_PlayerFOV[0] == 90 && gHUD.m_PlayerFOV[63] == 90);
    Message health{0, 0x80 | 100};
    gHUD.MsgFunc_HLTV(nullptr, health.size(), health.data());
    CHECK(g_legacyHealthUpdates == MAX_PLAYERS);
    for (int player : {64, 65, 200, 255}) {
        Message beyond{player, 40};
        gHUD.MsgFunc_HLTV(nullptr, beyond.size(), beyond.data());
    }
    for (int fieldOfView : gHUD.m_PlayerFOV) {
        CHECK(fieldOfView == 90);
    }
}

void TestCorpse() {
    constexpr int fixedBytes = 12 + 6 + 4;
    g_minimumModels.value = 1.0f;
    std::vector<unsigned char> bytes{'v', 'i', 'p', 0};
    bytes.resize(bytes.size() + fixedBytes);
    bytes.insert(bytes.end(), {1, 0, 2, MAX_PLAYERS});
    g_PlayerExtraInfo[MAX_PLAYERS].vip = true;
    CHudHealth health;
    health.MsgFunc_ClCorpse(nullptr, static_cast<int>(bytes.size()), bytes.data());
    CHECK(g_corpseModel == "models/player/vip/vip.mdl");
    for (int player : {MAX_PLAYERS + 1, 255}) {
        bytes.back() = static_cast<unsigned char>(player);
        health.MsgFunc_ClCorpse(nullptr, static_cast<int>(bytes.size()), bytes.data());
        CHECK(g_corpseModel == "models/player/gign/gign.mdl");
    }
    // Without its last byte the message names player -1.
    health.MsgFunc_ClCorpse(nullptr, static_cast<int>(bytes.size()) - 1, bytes.data());
    CHECK(g_corpseModel == "models/player/gign/gign.mdl");
}

void TestWeaponSprites() {
    WEAPON weapon{};
    std::strcpy(weapon.szName, "weapon_ak47");
    gWR.LoadWeaponSprites(&weapon);
    CHECK(g_loadedList == "sprites/weapon_ak47.txt");
    std::memset(weapon.szName, 'w', sizeof(weapon.szName) - 1);
    gWR.LoadWeaponSprites(&weapon);
    CHECK(g_loadedList == "sprites/" + std::string(sizeof(weapon.szName) - 1, 'w') + ".txt");
}

void TestFollow() {
    CHudSpectator spectator;
    spectator.FindPlayer("Player One");
    CHECK(g_command == "follow Player One");
    const std::string longest(MAX_PLAYER_NAME_LENGTH - 1, 'n');
    spectator.FindPlayer(longest.c_str());
    CHECK(g_command == "follow " + longest);
}

void TestMapEntity() {
    model_t world{};
    g_entities[0].model = &world;
    float origin[3] = {};
    float angles[3] = {};
    std::string map = "{ \"classname \" \"info_player_start\" \"origin\" \"1 2 3\" \"angle\" \"90\" }";
    world.entities = map.data();
    char name[] = "info_player_start";
    CHECK(UTIL_FindEntityInMap(name, origin, angles) == 1);
    CHECK(origin[2] == 3.0f && angles[1] == 90.0f);
    map = "{ \"" + std::string(900, 'k') + "\" \"1\" \"classname\" \"info_player_start\" }";
    world.entities = map.data();
    CHECK(UTIL_FindEntityInMap(name, origin, angles) == 1);
}

void TestSpriteRect() {
    std::vector<wrect_t> rectangles(1);
    rectangles[0] = {2, 12, 3, 8};
    SpriteRects sprites{rectangles.data()};
    CHECK(sprites.GetSpriteWidth(0) == 10 && sprites.GetSpriteHeight(0) == 5);
    CHECK(&sprites.GetSpriteRect(0) == rectangles.data());
    CHECK(sprites.GetSpriteWidth(-1) == 0 && sprites.GetSpriteHeight(-1) == 0);
}

void TestTracers() {
#ifdef CSE_TRACER_COUNTER
    for (int entity = -1; entity <= 2000; ++entity) {
        ++*TracerCounter(entity);
    }
    CHECK(*TracerCounter(1) == 1 && *TracerCounter(32) == 1);
    CHECK(TracerCounter(33) == TracerCounter(0) && TracerCounter(-1) == TracerCounter(0));
#else
    CHECK(!"the tracer counters are indexed with an unchecked entity number");
#endif
}

void TestWrappedText() {
    CHudVGUI2Print print;
    std::wstring text = L"two\rlines";
    print.DrawVGUI2String(text.data(), 0, 0, 1, 1, 1);
    CHECK(gEngfuncs.drawn == 2 * 8);
    text.assign(3000, L'w');
    print.DrawVGUI2String(text.data(), 0, 0, 1, 1, 1);
    CHECK(gEngfuncs.drawn == 2 * (8 + 1023));
}

// Every character of a chat message must appear, in order, on lines that fit the screen.
void CheckChatLines(const std::wstring& message, int expectedLines) {
    for (SayTextLine& line : g_sayTextLine) {
        line = SayTextLine();
    }
    std::wcscpy(g_sayTextLine[0].text, message.c_str());
    CHudSayText().EnsureTextFitsInOneLineAndWrapIfHaveTo(0);
    std::wstring shown;
    int lines = 0;
    for (; lines < MAX_LINES && g_sayTextLine[lines].text[0]; ++lines) {
        const std::wstring text = g_sayTextLine[lines].text;
        CHECK(static_cast<int>(text.size()) * g_characterWidth <= MAX_LINE_WIDTH);
        shown += text;
    }
    CHECK(lines == expectedLines);
    const auto withoutSpaces = [](std::wstring text) {
        text.erase(std::remove(text.begin(), text.end(), L' '), text.end());
        return text;
    };
    CHECK(withoutSpaces(shown) == withoutSpaces(message));
}

void TestChatLines() {
    g_characterWidth = 8;
    std::wstring word;
    for (int index = 0; index < 120; ++index) {
        word += static_cast<wchar_t>(L'a' + index % 26);
    }
    CheckChatLines(L"player: hello", 1);
    CheckChatLines(L"player: " + word.substr(0, 60) + L" " + word.substr(0, 40), 2);
    CheckChatLines(word, 2);
    CheckChatLines(L"player: " + word, 3);
}

void CheckBuyCommand(const std::string& name, void (CHud::*send)()) {
    const std::string prefix = name + " \"";
    g_file = "m4a1 ak47\nprimammo\n";
    (gHUD.*send)();
    CHECK(g_command == prefix + "m4a1 ak47 primammo\"");
    for (const char* contents : {"m4a1\";quit", "\"m4a1\nquit\"", "\"m4a1\rquit\n\" ak47"}) {
        g_file = contents;
        (gHUD.*send)();
        CHECK(g_command.compare(0, prefix.size(), prefix) == 0);
        CHECK(g_command.find('"', prefix.size()) == g_command.size() - 1);
        CHECK(g_command.find_first_of("\r\n") == std::string::npos);
    }
    g_file.assign(900, 'b');
    (gHUD.*send)();
    CHECK(g_command.size() == 255);
}

Menu* LoadMenu(const char* contents) {
    g_file = contents;
    char name[] = "commandmenu.txt";
    CCreateCommandComboMenu loader;
    return loader.CreateCommandMenu(name, 1, nullptr);
}

void CheckMenu(const char* contents, std::size_t rows) {
    Menu* menu = LoadMenu(contents);
    CHECK(menu && menu->items.size() == rows);
    delete menu;
}

void TestCommandMenu() {
    CheckMenu("\"1\" \"Drop\" \"drop\" \"2\" \"Radio\" { \"1\" \"Go\" \"go\" } \"3\" \"Say\" \"say hi\"", 3);
    const std::string key(200, 'k');
    CheckMenu((key + " \"Drop\" \"drop\"").c_str(), 1);
    CheckMenu("\"1\" \"Radio\" { \"1\" \"Go\" \"go\"", 1);
}

void TestCommandMenuCustom() {
    CheckMenu("CUSTOM \"1\" \"Skipped\" \"!X\" { { \"a\" } } } \"2\" \"Drop\" \"drop\"", 1);
    CheckMenu("CUSTOM \"1\" \"Skipped\" \"!X\" { { \"a\"", 0);
}

void TestCommandMenuMap() {
    CheckMenu("MAP de_dust \"1\" \"Dust\" { \"1\" \"Go\" \"go\" }", 1);
    CheckMenu("MAP cs_office \"1\" \"Office\" { \"1\" \"Go\" \"go\" } \"2\" \"Drop\" \"drop\"", 1);
    CheckMenu("MAP cs_office \"1\" \"Office\" { \"1\" \"Go\"", 0);
}

void SendTeamScore(CounterStrikeViewport& viewport, const std::string& name, unsigned char score) {
    std::vector<unsigned char> bytes(name.begin(), name.end());
    bytes.insert(bytes.end(), {0, score, 0});
    viewport.MsgFunc_TeamScore(nullptr, static_cast<int>(bytes.size()), bytes.data());
}

void TestTeamScore() {
    CounterStrikeViewport viewport;
    SendTeamScore(viewport, "TERRORIST", 3);
    SendTeamScore(viewport, "CT", 4);
    SendTeamScore(viewport, "TERRORIST", 5);
    CHECK(viewport.m_iNumTeams == 2);
    CHECK(viewport.board.frags[1] == 5 && viewport.board.frags[2] == 4);
    for (const char* name : {"third", "fourth", "fifth", "sixth"}) {
        SendTeamScore(viewport, name, 1);
    }
    CHECK(viewport.m_iNumTeams == SCOREBOARD_TEAMS - 1);

    // TeamNames raises the count without naming the scoreboard's teams.
    CounterStrikeViewport unnamed;
    unnamed.m_iNumTeams = 3;
    SendTeamScore(unnamed, "CT", 4);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> scenarios = {
        {"float", TestFloat},
        {"hostages", TestHostages},
        {"ammo", TestAmmo},
        {"hltv", TestHltv},
        {"corpse", TestCorpse},
        {"weapon-sprites", TestWeaponSprites},
        {"follow", TestFollow},
        {"map-entity", TestMapEntity},
        {"sprite-rect", TestSpriteRect},
        {"tracers", TestTracers},
        {"wrapped-text", TestWrappedText},
        {"chat-lines", TestChatLines},
        {"autobuy", [] { CheckBuyCommand("cl_setautobuy", &CHud::SendAutoBuyString); }},
        {"rebuy", [] { CheckBuyCommand("cl_setrebuy", &CHud::SendRebuyString); }},
        {"command-menu", TestCommandMenu},
        {"command-menu-custom", TestCommandMenuCustom},
        {"command-menu-map", TestCommandMenuMap},
        {"team-score", TestTeamScore},
    };
    if (argc != 2 || !scenarios.count(argv[1])) {
        std::fprintf(stderr, "usage: cs_client_messages <scenario>\n");
        return 2;
    }
    scenarios.at(argv[1])();
    std::printf("PASS: %s\n", argv[1]);
    return 0;
}
