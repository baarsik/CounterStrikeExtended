"""Which bot plays, ZBot or bbot, as the adapter carries it out: who is kicked when, who joins after, who learns a
map, and what is said. Compiles that part of the adapter with a small game around it, and reads ReGameDLL's sources as
the build patches them."""
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import SUBMODULE, body, patched_sources, run_probe, words  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'

# What the adapter's part needs of the game, whose rules are those of ReGameDLL: kicks wait in the command buffer, a
# round that starts spawns also the bots just kicked, and a bot that spawns where nothing is known of the map learns it.
GAME = r'''
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "bbot_type.h"
#include "bot_brain_adapter.h"

constexpr int MaxClients = 32;
constexpr int HUD_PRINTTALK = 3;
constexpr int BotBrainOff = 0;
constexpr int BotBrainLearned = 2;
constexpr float FrameSeconds = 0.3f;
constexpr int SampleFrames = 6;
constexpr int LearnFrames = 10;

enum { UNASSIGNED, TERRORIST, CT, SPECTATOR };
enum JoinState { JOINED, SHOWLTEXT, READINGLTEXT, SHOWTEAMSELECT, PICKINGTEAM, GETINTOGAME };

struct entvars_t {
    std::string netname;
};

class CBasePlayer {
public:
    bool IsBot() const { return bot; }

    entvars_t vars;
    entvars_t *pev = &vars;
    bool bot = false;
    int m_iTeam = UNASSIGNED;
    JoinState m_iJoiningState = SHOWLTEXT;
    bool learns = false;
    int learned = 0;
};

class CCSBot : public CBasePlayer {};

struct CCSBotManager {
    bool IsLearningMap() const { return flag; }
    void SetLearningMapFlag() { flag = true; }
    void ClearLearningMapFlag() { flag = false; }

    bool flag = false;
};

struct Rules {
    bool IsCareer() const { return false; }
};

struct Cvar {
    std::string string;
    float value = 0.0f;
};

struct Globals {
    float time = 1.0f;
    int maxClients = MaxClients;
    std::string mapname = "test_map";
};

Globals g_globals;
Globals *gpGlobals = &g_globals;
CCSBotManager g_manager;
Rules g_rules;
CCSBot g_players[MaxClients + 1];
bool g_here[MaxClients + 1];
std::vector<int> TheNavAreaList;
Cvar cv_bot_type { "zbot" };
Cvar cv_bot_quota;
Cvar cv_bot_brain_model { "a.bbmodel" };
Cvar cv_bot_brain_model_t;
Cvar cv_bot_brain { "0" };
Cvar cv_bot_brain_looks { "2", 2.0f };
Cvar cv_bot_brain_looks_model { "looks.bbintent" };
Cvar cv_bot_brain_way { "0" };
constexpr int WayOff = 0;
constexpr int WayPlan = 1;
constexpr int WayKeys = 2;
bool g_dedicated = true;
std::vector<std::string> g_console;
std::vector<std::string> g_chat;
std::vector<std::string> g_commands;

// The map: whether it has a .nav, one made for this version of it, a bot finds ground to start from, the file can be
// written, and what is left over of learning that nobody finished, on which another learner would build.
bool g_hasNav = true;
bool g_navFits = true;
bool g_hasGround = true;
bool g_canWrite = true;
int g_nodes = 0;
bool g_spoilt = false;
int g_begun = 0;
// Areas that hostages may know were deleted under them.
bool g_areasLost = false;

CCSBotManager *TheCSBots() { return &g_manager; }
Rules *CSGameRules() { return &g_rules; }
const char *STRING(const std::string &text) { return text.c_str(); }
bool FStrEq(const char *a, const char *b) { return std::strcmp(a, b) == 0; }
bool IS_DEDICATED_SERVER() { return g_dedicated; }
std::string CVarString(const Cvar &cvar) { return cvar.string; }
CBasePlayer *UTIL_PlayerByIndex(int index) { return g_here[index] ? &g_players[index] : nullptr; }
bool UTIL_IsValidPlayer(const CBasePlayer *player) { return player != nullptr; }
void SERVER_COMMAND(char *command) { g_commands.push_back(command); }
void ClientPrint(entvars_t *, int, const char *, const char *text) { g_chat.push_back(text); }
void DestroyNavigationMap() { g_areasLost = g_areasLost || !TheNavAreaList.empty(); g_nodes = 0; }

void CONSOLE_ECHO(const char *format, ...) {
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    g_console.push_back(line);
}

int UTIL_BotsInGame() {
    int bots = 0;
    for (int index = 1; index <= MaxClients; index++) {
        bots += g_here[index] && g_players[index].bot ? 1 : 0;
    }

    return bots;
}

// The file of looks, and how often it was read.
int g_looksSize = 1;
bool g_looksFit = true;
int g_looksReads = 0;

struct GameFile {
    explicit GameFile(const std::string &) { g_looksReads++; }
    const uint8_t *Data() const { return nullptr; }
    int Size() const { return g_looksSize; }
};

enum { BB_OK, BB_INVALID_MODEL };
enum { BB_LOOKS_OFF, BB_LOOKS_REIN, BB_LOOKS_STEER };
struct bb_looks {} g_loadedLooks;
bb_looks *g_looks = nullptr;
std::string g_looksPath;
uint32_t g_looksId = 0;
void bb_looks_destroy(bb_looks *) {}

int bb_looks_create(const uint8_t *, int, bb_looks **looks) {
    *looks = g_looksFit ? &g_loadedLooks : nullptr;
    return g_looksFit ? BB_OK : BB_INVALID_MODEL;
}

struct BrainSlot {} g_slots[1];
void ReleaseSlot(BrainSlot &) {}
namespace cse::botbrain_watch { uint32_t Checksum(const uint8_t *, int) { return 1; } }

struct bb_model {};
bb_model g_loaded;
bool g_modelMissing = false;
bb_model *g_model = nullptr;
std::string g_modelPath;
std::string g_modelTPath;
bool g_worldHasMap = false;
extern bool g_onlyNavMissing;
extern bool g_navMisfit;

int g_planWay = WayOff;
int g_toldOfWay = 0;

void LoadModel();
void LoadWantedLooks();
int WantedWay();

void TellCoordinatorsOfWay() {
    g_planWay = WantedWay();
    g_toldOfWay++;
}

void ReadMap() {
    g_worldHasMap = g_hasNav && g_navFits;
    g_onlyNavMissing = !g_hasNav;
    g_navMisfit = g_hasNav && !g_navFits;
    g_looks = nullptr;
    g_looksPath.clear();
    LoadModel();
    LoadWantedLooks();
}

void LoadModel() {
    g_modelPath = CVarString(cv_bot_brain_model);
    g_model = g_modelMissing ? nullptr : &g_loaded;
    TellCoordinatorsOfWay();
}
'''

TESTS = r'''
int g_failures = 0;
int g_wait = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "test line %d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

void SpawnBot(CCSBot &bot) {
    if (!TheNavAreaList.empty() || g_manager.IsLearningMap()) {
        return;
    }

    g_manager.SetLearningMapFlag();
    g_begun++;
    if (!g_hasGround) {
        BotBrain_MapLearned();
        return;
    }

    g_spoilt = g_spoilt || g_nodes > 0;
    g_nodes++;
    bot.learns = true;
    bot.learned = 0;
}

void ClearMap() {
    TheNavAreaList.clear();
    g_nodes = 0;
}

// Samples the map first, then makes areas of it and works them out.
void Learn(CCSBot &bot) {
    if (!bot.learns) {
        return;
    }

    bot.learned++;
    if (bot.learned == SampleFrames) {
        TheNavAreaList.push_back(1);
    }

    if (bot.learned < LearnFrames) {
        return;
    }

    bot.learns = false;
    g_hasNav = g_canWrite;
    g_manager.flag = false;
    ClearMap();
    if (g_hasNav) {
        TheNavAreaList.push_back(1);
    }

    BotBrain_MapLearned();
}

// The bot at work on the map, if any.
const CCSBot *Learner() {
    for (int index = 1; index <= MaxClients; index++) {
        if (g_here[index] && g_players[index].learns) {
            return &g_players[index];
        }
    }

    return nullptr;
}

void Join() {
    for (int index = 2; index <= MaxClients; index++) {
        if (!g_here[index]) {
            g_here[index] = true;
            g_players[index] = CCSBot();
            g_players[index].pev = &g_players[index].vars;
            g_players[index].vars.netname = "Bot " + std::to_string(index);
            g_players[index].bot = true;
            SpawnBot(g_players[index]);
            return;
        }
    }
}

void Kick(const std::string &command) {
    for (int index = 1; index <= MaxClients; index++) {
        if (g_here[index] && command == "kick \"" + g_players[index].vars.netname + "\"\n") {
            Leave(index);
        }
    }
}

// One frame, 0.3 s after the one before, so that the game looks at its settings in each.
void Frame(bool roundStarts = false) {
    g_globals.time += FrameSeconds;
    if (g_wait > 0) {
        g_wait--;
    } else {
        for (const std::string &command : std::vector<std::string>(std::move(g_commands))) {
            Kick(command);
        }

        g_commands.clear();
    }

    for (int index = 1; index <= MaxClients; index++) {
        if (g_here[index]) {
            Learn(g_players[index]);
        }
    }

    BotBrain_Frame();
    const int wanted = static_cast<int>(cv_bot_quota.value);
    if (!g_manager.IsLearningMap() && BotBrain_BotMayJoin() && UTIL_BotsInGame() < wanted) {
        Join();
    }

    if (!roundStarts) {
        return;
    }

    if (BotBrain_RoundRestart()) {
        BotBrain_KickBots();
    }

    for (int index = 1; index <= MaxClients; index++) {
        if (g_here[index] && g_players[index].bot) {
            SpawnBot(g_players[index]);
        }
    }
}

void Frames(int count) {
    for (int frame = 0; frame < count; frame++) {
        Frame();
    }
}

// Long enough for a map to be learned and for the bots to join, also where each of them tries to learn it.
constexpr int Long = 6 * LearnFrames;
constexpr int Quota = 5;

void StartMap(const char *type) {
    g_manager = CCSBotManager();
    ClearMap();
    g_areasLost = false;
    for (bool &here : g_here) {
        here = false;
    }

    g_type = cse::bbot::TypeLatch();
    cv_bot_type.string = type;
    cv_bot_quota.value = Quota;
    g_dedicated = true;
    g_hasGround = true;
    g_canWrite = true;
    g_spoilt = false;
    g_begun = 0;
    g_wait = 0;
    g_commands.clear();
    LoadModel();
    g_console.clear();
    g_chat.clear();
    if (g_hasNav) {
        TheNavAreaList.push_back(1);
    }

    BotBrain_ServerActivate();
}

void ChangeType(const char *type) {
    cv_bot_type.string = type;
    Frame(true);
}

int Kicked() {
    return static_cast<int>(g_commands.size());
}

void TestChangeOfType() {
    g_hasNav = true;
    StartMap("zbot");
    Frames(Long);
    CHECK(UTIL_BotsInGame() == Quota && !PlaysBbot());
    cv_bot_type.string = "bbot";
    Frames(Long);
    CHECK(UTIL_BotsInGame() == Quota && !PlaysBbot());
    Frame(true);
    CHECK(PlaysBbot() && Kicked() == Quota);
    Frames(Long);
    CHECK(UTIL_BotsInGame() == Quota && PlaysBbot());
    Frame(true);
    CHECK(Kicked() == 0 && g_console.empty() && g_begun == 0);
}

// The folder cannot be written, or there is no place to start from. ZBots play all the same. After bbot was tried,
// which says why it does not play, they come back.
void TestMapNobodyCanLearn() {
    for (const bool ground : { false, true }) {
        g_hasNav = false;
        StartMap("zbot");
        g_hasGround = ground;
        g_canWrite = false;
        Frames(Long);
        const int before = UTIL_BotsInGame();
        CHECK(before > 0);

        const int begun = g_begun;
        ChangeType("bbot");
        Frames(Long);
        CHECK(UTIL_BotsInGame() == 0 && !g_manager.IsLearningMap());
        CHECK(g_console.size() == 1);
        // Neither those just kicked nor anybody else tries again.
        CHECK(g_begun == begun);

        ChangeType("zbot");
        Frames(Long);
        CHECK(UTIL_BotsInGame() == before);
    }
}

// The first learner is a bbot and fails; the ZBot that follows succeeds, and is left alone until it is done.
void TestSecondLearner() {
    g_hasNav = false;
    StartMap("bbot");
    g_hasGround = false;
    Frames(Long);
    CHECK(UTIL_BotsInGame() == 0 && g_begun == 1 && g_console.size() == 1);

    cv_bot_type.string = "zbot";
    g_hasGround = true;
    Frames(3);
    CHECK(UTIL_BotsInGame() == 1 && g_begun == 2);
    ChangeType("bbot");
    CHECK(Kicked() == 0 && !PlaysBbot());
    Frames(Long);
    CHECK(g_hasNav && !g_spoilt && UTIL_BotsInGame() == Quota && !PlaysBbot());
    Frame(true);
    Frames(Long);
    CHECK(UTIL_BotsInGame() == Quota && PlaysBbot());
}

// Kicked by hand in the middle of it: the next one starts afresh and not on what is left over.
void TestLearnerKickedByHand() {
    for (const char *type : { "zbot", "bbot" }) {
        g_hasNav = false;
        StartMap(type);
        Frames(3);
        CHECK(UTIL_BotsInGame() == 1 && g_nodes > 0);
        BotsGoByHand();
        Frames(Long);
        CHECK(g_hasNav && !g_spoilt && g_begun == 2 && UTIL_BotsInGame() == Quota);
        CHECK(g_console.empty());
    }

    // Only the learner goes, at any moment of its work, and others stay: the game waits on, but the type still changes.
    for (int moment = 1; moment < LearnFrames; moment++) {
        g_hasNav = false;
        StartMap("zbot");
        g_canWrite = false;
        Frames(Long);
        Frame(true);
        Frames(moment);
        const CCSBot *learner = Learner();
        CHECK(UTIL_BotsInGame() == Quota && learner != nullptr);
        if (learner == nullptr) {
            continue;
        }

        g_commands.push_back("kick \"" + learner->vars.netname + "\"\n");
        Frames(3);
        CHECK(UTIL_BotsInGame() == Quota - 1 && Learner() == nullptr && !PlaysBbot());

        ChangeType("bbot");
        Frames(Long);
        CHECK(UTIL_BotsInGame() == 0 && PlaysBbot() && !g_manager.IsLearningMap() && g_console.size() == 1);
        ChangeType("zbot");
        Frames(Long);
        CHECK(UTIL_BotsInGame() == Quota && !PlaysBbot() && !g_spoilt && !g_areasLost);
    }

    // The areas are there already: those stay, and ZBots play with them.
    g_hasNav = false;
    StartMap("zbot");
    Frames(SampleFrames + 2);
    CHECK(UTIL_BotsInGame() == 1 && !TheNavAreaList.empty() && g_manager.IsLearningMap());
    BotsGoByHand();
    Frames(Long);
    CHECK(!g_areasLost && UTIL_BotsInGame() == Quota);
}

// With a .nav of another version of the map nobody joins or learns, and what is said tells the remedy.
void TestNavOfAnotherVersion() {
    g_hasNav = true;
    g_navFits = false;
    StartMap("bbot");
    Frames(Long);
    CHECK(UTIL_BotsInGame() == 0 && g_begun == 0 && cv_bot_quota.value == Quota && g_console.size() == 1);
    CHECK(!g_console.empty() && g_console[0].find(".nav does not fit the map; delete it") != std::string::npos);
    g_navFits = true;
}

// Each time bbot is chosen the console says why no bot joins, once.
void TestToldAtEachChoice() {
    g_hasNav = true;
    g_modelMissing = true;
    StartMap("zbot");
    Frames(Long);
    for (std::size_t choice = 1; choice <= 3; choice++) {
        ChangeType("bbot");
        Frames(Long);
        CHECK(UTIL_BotsInGame() == 0 && g_console.size() == choice);
        // The round after is the same choice, and so is any other wish given up before it counted.
        Frame(true);
        Frames(Long);
        CHECK(g_console.size() == choice);
        // Without bots it counts at once.
        cv_bot_type.string = "zbot";
        Frames(Long);
        CHECK(UTIL_BotsInGame() == Quota && g_console.size() == choice);
        cv_bot_type.string = "bbot";
        Frames(2);
        cv_bot_type.string = "zbot";
        Frame(true);
        Frames(Long);
        CHECK(UTIL_BotsInGame() == Quota && g_console.size() == choice);
    }

    // The same where a round start finds no bot.
    g_console.clear();
    cv_bot_quota.value = 0.0f;
    BotsGoByHand();
    ChangeType("zbot");
    cv_bot_quota.value = Quota;
    ChangeType("bbot");
    Frames(Long);
    CHECK(UTIL_BotsInGame() == 0 && g_console.size() == 1);
    g_modelMissing = false;
}

// The host of a listen server reads it once he is in the game, past the menus that cover the chat.
void TestHostIsTold() {
    g_hasNav = true;
    g_modelMissing = true;
    StartMap("bbot");
    g_dedicated = false;
    CBasePlayer &host = g_players[1];
    host.bot = false;
    host.vars.netname = "Host";
    g_here[1] = true;
    host.m_iTeam = UNASSIGNED;
    host.m_iJoiningState = SHOWTEAMSELECT;
    Frames(3);
    // The class menu.
    host.m_iTeam = CT;
    host.m_iJoiningState = PICKINGTEAM;
    Frames(Long);
    CHECK(g_chat.empty() && g_console.size() == 1);
    host.m_iJoiningState = JOINED;
    Frames(Long);
    CHECK(g_chat.size() == 1 && g_console.size() == 1);

    ChangeType("zbot");
    Frames(Long);
    ChangeType("bbot");
    Frames(Long);
    CHECK(g_chat.size() == 2 && g_console.size() == 2);
    g_modelMissing = false;
}

// A "wait" in the host's commands holds the kicks back. Until the last one left the bots stay silent, nobody joins and
// nobody is kicked again.
void TestKicksThatWait() {
    g_hasNav = true;
    for (const char *first : { "zbot", "bbot" }) {
        const bool toBbot = std::string(first) == "zbot";
        StartMap(first);
        Frames(Long);
        ChangeType(toBbot ? "bbot" : "zbot");
        CHECK(Kicked() == Quota);
        g_wait = 4;
        for (int frame = 0; frame < 4; frame++) {
            Frame();
            CHECK(UTIL_BotsInGame() == Quota && Kicked() == Quota);
            CHECK(BotBrain_Silent(static_cast<CBasePlayer *>(&g_players[2])));
            CHECK(!BotBrain_BotMayJoin(true));
        }

        Frames(Long);
        CHECK(UTIL_BotsInGame() == Quota && PlaysBbot() == toBbot && Kicked() == 0);
        CHECK(BotBrain_Silent(static_cast<CBasePlayer *>(&g_players[2])) == toBbot);
    }
}

// ZBot neither reads the looks of bbots nor asks for them. Without a file that fits bbots play all the same, and the
// console says so once a map.
void TestLooks() {
    g_hasNav = true;
    for (const bool there : { true, false }) {
        for (const bool fits : { true, false }) {
            g_looksSize = there ? 1 : 0;
            g_looksFit = fits;
            g_looksReads = 0;
            StartMap("zbot");
            Frames(Long);
            CHECK(UTIL_BotsInGame() == Quota && g_looksReads == 0 && g_looks == nullptr && g_console.empty());
            for (int choice = 0; choice < 2; choice++) {
                ChangeType("bbot");
                Frames(Long);
                CHECK(UTIL_BotsInGame() == Quota && PlaysBbot() && g_looksReads == 1);
                CHECK((g_looks != nullptr) == (there && fits));
                CHECK(g_console.size() == (there && fits ? 0 : 1));
                ChangeType("zbot");
                Frames(Long);
            }

            CHECK(g_console.empty() || g_console[0].find("bots hold no looks") != std::string::npos);
        }
    }

    // Nobody misses a file that no bot is to use.
    cv_bot_brain_looks.value = 0.0f;
    StartMap("bbot");
    Frames(Long);
    CHECK(UTIL_BotsInGame() == Quota && g_console.empty());
    cv_bot_brain_looks.value = 2.0f;
    g_looksSize = 1;
    g_looksFit = true;
}

void TestWay() {
    StartMap("bbot");
    Frames(Long);
    CHECK(g_planWay == WayOff);

    // The coordinators are told at once, and only of a change. What is none of the values asks for nothing.
    constexpr struct {
        float value;
        int way;
        int told;
    } Settings[] = { { 1.0f, WayPlan, 1 }, { 2.0f, WayKeys, 1 }, { 3.0f, WayOff, 1 }, { 0.5f, WayOff, 0 },
        { 2.0f, WayKeys, 1 }, { 0.0f, WayOff, 1 } };
    for (const auto &setting : Settings) {
        const int before = g_toldOfWay;
        cv_bot_brain_way.value = setting.value;
        Frames(Long);
        CHECK(g_planWay == setting.way && g_toldOfWay == before + setting.told);
    }
}

int main() {
    TestChangeOfType();
    TestLooks();
    TestWay();
    TestMapNobodyCanLearn();
    TestSecondLearner();
    TestLearnerKickedByHand();
    TestNavOfAnotherVersion();
    TestToldAtEachChoice();
    TestHostIsTold();
    TestKicksThatWait();
    return g_failures == 0 ? 0 : 1;
}
'''

LEAVING = r'''
void Leave(int index) {
    if (g_players[index].learns) {
        BotBrain_LearnerLeft();
    }

    g_here[index] = false;
}

void BotsGoByHand() {
    for (int index = 1; index <= MaxClients; index++) {
        if (g_here[index] && g_players[index].bot) {
            Leave(index);
        }
    }
}
'''


# The adapter's functions on which bot plays, in an order that compiles.
FUNCTIONS = ('bool PlaysBbot()', 'int BrainMode()', 'bool BotsLeave()', 'uint32_t WantedLooks()',
             'int WantedWay()', 'void LoadRenamedModels()', 'void LoadWantedLooks()', 'BotType WantedType()',
             'void TellAgainAfter(', 'void CatchUp()', 'bool LearnsMap()', 'void EndLearning()',
             'cse::bbot::JoinInput JoinFacts()', 'std::string WhyNot()', 'void TellWhyNot(',
             'void BotBrain_ServerActivate()', 'void BotBrain_Frame()', 'bool BotBrain_BotMayJoin(',
             'bool BotBrain_RoundRestart()', 'void BotBrain_KickBots()', 'void BotBrain_MapLearned()',
             'void BotBrain_LearnerLeft()', 'bool BotBrain_EasiestProfiles()', 'bool BotBrain_Silent(CBasePlayer *',
             'bool BotBrain_Silent(CCSBot *')


def adapter_part():
    """The adapter's globals and functions on which bot plays, as they are."""
    source = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
    known = source[source.index('cse::bbot::TypeLatch g_type;'):source.index('struct KeptSkill {')]
    return '\n\n'.join(['using cse::bbot::BotType;', known, *(function(source, name) for name in FUNCTIONS)])


# Which profile a new bot takes, by the difficulties a server's BotProfile.db has free ones of.
PROFILES = r'''
#include <cstdio>

enum BotDifficultyType { BOT_EASY, BOT_NORMAL, BOT_HARD, BOT_EXPERT, NUM_DIFFICULTY_LEVELS };
struct BotProfile { BotDifficultyType difficulty; };
struct Profiles {
    const BotProfile *GetRandomProfile(BotDifficultyType difficulty, int) const {
        return (free & (1 << difficulty)) != 0 ? &all[difficulty] : nullptr;
    }

    BotProfile all[NUM_DIFFICULTY_LEVELS] = { { BOT_EASY }, { BOT_NORMAL }, { BOT_HARD }, { BOT_EXPERT } };
    int free = 0;
} g_profiles;

Profiles *TheBotProfiles = &g_profiles;
bool g_bbot = false;
BotDifficultyType g_difficulty = BOT_EASY;

bool BotBrain_EasiestProfiles() { return g_bbot; }
BotDifficultyType GetDifficultyLevel() { return g_difficulty; }

int Taken() {
    const int team = 0;
    const BotProfile *profile = nullptr;
    @TAKE@
    return profile != nullptr ? profile->difficulty : -1;
}

int main() {
    for (g_profiles.free = 0; g_profiles.free < 1 << NUM_DIFFICULTY_LEVELS; g_profiles.free++) {
        for (int difficulty = BOT_EASY; difficulty < NUM_DIFFICULTY_LEVELS; difficulty++) {
            g_difficulty = static_cast<BotDifficultyType>(difficulty);
            g_bbot = false;
            const int zbot = Taken();
            g_bbot = true;
            std::printf("%d %d %d %d\n", g_profiles.free, difficulty, zbot, Taken());
        }
    }
}
'''


# What the adapter makes of a map and its .nav, by whether the library reads the two, reads the map alone, and
# whether there is a .nav.
MAP_FACTS = r'''
#include <cstdio>

enum { BB_OK, BB_INVALID_MAP_DATA };
struct GameFile { int size; int Data() const { return 0; } int Size() const { return size; } };

bool g_mapReads = false;
int bb_map_check(int, int) { return g_mapReads ? BB_OK : BB_INVALID_MAP_DATA; }

int main() {
    bool g_worldHasMap = false;
    for (int facts = 0; facts < 8; facts++) {
        const GameFile bsp { 1 };
        const GameFile nav { facts & 1 };
        g_mapReads = (facts & 2) != 0;
        g_worldHasMap = (facts & 4) != 0;
        bool g_onlyNavMissing = false;
        bool g_navMisfit = false;
        @FACTS@
        std::printf("%d %d %d %d %d\n", g_worldHasMap, g_mapReads, facts & 1, g_onlyNavMissing, g_navMisfit);
    }
}
'''


class BotTypeTests(unittest.TestCase):
    def test_what_is_wrong_with_a_map(self):
        read = function((GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8'), 'void ReadMap()')
        facts = read[read.index('g_worldHasMap = '):]
        facts = facts[facts.index(';') + 1:facts.index('if (')]
        output = run_probe(self, MAP_FACTS.replace('@FACTS@', facts))
        rows = [tuple(map(int, line.split())) for line in output.splitlines()]
        self.assertEqual(len(rows), 8)
        for has_map, reads, nav, missing, misfit in rows:
            with self.subTest(has_map=has_map, reads=reads, nav=nav):
                self.assertEqual(missing, int(not has_map and reads and not nav))
                self.assertEqual(misfit, int(not has_map and reads and nav))

    def test_the_adapter_in_a_small_game(self):
        run_probe(self, GAME + adapter_part() + LEAVING + '\n#line 1 "test"\n' + TESTS, GAME_SIDE / 'bbot_type.cpp',
                  include=GAME_SIDE)


@unittest.skipUnless((SUBMODULE / 'regamedll').is_dir(), 'needs the ReGameDLL submodule')
class PatchedGameTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources = patched_sources()

    def test_bot_difficulty_reaches_a_bbot_only_through_its_skill(self):
        uses = [(name, words(line)) for name, source in sorted(self.sources.items()) for line in source.splitlines()
                if re.search(r'GetDifficultyLevel\(\)', line) and not re.search(r'static BotDifficultyType', line)]
        self.assertEqual([name for name, _ in uses], ['dlls/bot/cs_bot_manager.cpp', 'dlls/bot/states/cs_bot_buy.cpp'])
        self.assertIn('BotBrain_EasiestProfiles() ? BOT_EASY : GetDifficultyLevel()', uses[0][1])
        self.assertIn('!BotBrain_EasiestProfiles() && TheCSBots()->GetDifficultyLevel() >= BOT_HARD', uses[1][1])

    def test_a_bbot_takes_the_easiest_profile_that_is_free(self):
        add = function(self.sources['dlls/bot/cs_bot_manager.cpp'], 'bool CCSBotManager::BotAddCommand(')
        take = add[add.index('profile = TheBotProfiles->GetRandomProfile('):]
        output = run_probe(self, PROFILES.replace('@TAKE@', take[:take.index('if (!profile)')]))
        rows = [tuple(map(int, line.split())) for line in output.splitlines()]
        self.assertEqual(len(rows), 16 * 4)
        for free, difficulty, zbot, bbot in rows:
            with self.subTest(free=free, difficulty=difficulty):
                levels = [level for level in range(4) if free & 1 << level]
                self.assertEqual(bbot, levels[0] if levels else -1)
                self.assertEqual(zbot, difficulty if difficulty in levels else -1)

    def test_the_game_tells_when_a_learner_leaves(self):
        leave = body(self.sources['dlls/bot/cs_bot_init.cpp'], 'void CCSBot::Disconnect()')
        self.assertRegex(leave, r'if \(m_processMode != PROCESS_NORMAL\) \{[^}]*BotBrain_LearnerLeft\(\); \}')

    def test_the_game_asks_before_it_counts_bots(self):
        monitor = body(self.sources['dlls/bot/cs_bot_manager.cpp'], 'void CCSBotManager::MonitorBotCVars()')
        self.assertIn('BotBrain_Frame(); MaintainBotQuota();', monitor)


if __name__ == '__main__':
    unittest.main()
