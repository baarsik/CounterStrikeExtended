// When and where learned bots throw grenades, and what the log tells of it: the
// server's rules and log, run against a small stand-in for the game.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "fake_game/precompiled.h"

#include "../../../src/cstrike/regamedll/bot_brain_grenades.h"
#include "botbrain/botbrain.h"
#include "map_fixture.h"
#include "nade_places.h"
#include "presence.h"
#include "threats.h"

namespace {

using namespace botbrain_fixture;
using cse::botbrain::NadePlaces;
using cse::botbrain::PersonThrow;
using cse::botbrain::PresenceBins;
using cse::botbrain::PresenceCell;
using cse::botbrain::PresenceMap;
using cse::botbrain::PresenceTeams;
using cse::botbrain::ThreatCell;
using cse::botbrain::ThreatMap;
using cse::botbrain::ThreatTeams;
using cse::botbrain::Vec3;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "grenade_rules_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float CommandSeconds = 0.01f;
constexpr float RoundStart = 100.0f;
constexpr int BotIndex = 1;
constexpr int MateIndex = 2;
constexpr int EnemyIndex = 3;
constexpr const char *PresenceSetting = "bot_brain_grenade_presence";
constexpr const char *PlacesSetting = "bot_brain_grenade_places";
constexpr const char *LeadSetting = "bot_brain_grenade_lead";
constexpr const char *RunSetting = "bot_brain_grenade_run";
constexpr const char *LogSetting = "bot_brain_grenade_log";

// Where enemies show up from everywhere, and where people throw, both in an open
// room.
const Vector ThreatHeads(350.0f, 200.0f, 53.0f);
const Vector PeoplesBurst(200.0f, -350.0f, 3.0f);

std::uint32_t SizeOf(const std::vector<std::uint8_t> &bytes) {
    return static_cast<std::uint32_t>(bytes.size());
}

struct Landing {
    int weaponId = 0;
    float time = 0.0f;
    Vector eye;
    Vector velocity;
    Vector view;
};

// A bot of the terrorists in the north-west of the room, a teammate beside it and an
// enemy in the far corner, some time after a round's start.
class Match {
public:
    explicit Match(const std::vector<TestBox> &boxes = {}) {
        const std::vector<std::uint8_t> bsp = BoxesMap(boxes);
        const std::vector<std::uint8_t> nav = NavFile(TestAreas, SizeOf(bsp));
        CHECK(FakeLoadMap(bsp));
        bb_world_desc desc {};
        desc.map_name = "room";
        desc.bsp_data = bsp.data();
        desc.bsp_size = SizeOf(bsp);
        desc.nav_data = nav.data();
        desc.nav_size = SizeOf(nav);
        CHECK(bb_world_create(&desc, &m_world) == BB_OK);
        std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
        for (ThreatCell &cell : cells) {
            cell.rate = 3.0f;
            cell.places[0].share = 1.0f;
            cell.places[0].point = Vec3(ThreatHeads.x, ThreatHeads.y, ThreatHeads.z);
        }

        const std::vector<std::uint8_t> threats = ThreatMap::Serialize(bb_world_map_crc(m_world), 1, cells);
        bb_world_destroy(m_world);
        desc.threat_data = threats.data();
        desc.threat_size = SizeOf(threats);
        CHECK(bb_world_create(&desc, &m_world) == BB_OK && bb_world_has_threats(m_world) == 1);
        CHECK(bb_coordinator_create(m_world, nullptr, 0, BB_TEAM_TERRORIST, 1, &m_team) == BB_OK);

        BotBrainGrenades_Reset();
        FakeGame &game = TheGame();
        std::fill(game.players.begin(), game.players.end(), nullptr);
        game.grenades.clear();
        game.lines.clear();
        game.rules = CHalfLifeMultiplay();
        game.manager = CCSBotManager();
        game.rules.m_fRoundStartTime = RoundStart;
        game.globals.time = RoundStart + 20.0f;
        for (const char *setting : { PresenceSetting, PlacesSetting, LeadSetting, RunSetting, LogSetting }) {
            FakeSetCVar(setting, 0.0f);
        }

        Place(m_bot, BotIndex, TERRORIST, Vector(-450.0f, 200.0f, 36.0f));
        Place(m_mate, MateIndex, TERRORIST, Vector(-480.0f, 260.0f, 36.0f));
        Place(m_enemy, EnemyIndex, CT, Vector(450.0f, -450.0f, 36.0f));
    }

    ~Match() {
        BotBrainGrenades_Reset();
        bb_coordinator_destroy(m_team);
        bb_world_destroy(m_world);
    }

    Match(const Match &) = delete;
    Match &operator=(const Match &) = delete;

    CCSBot &Bot() {
        return m_bot;
    }

    CBasePlayer &Mate() {
        return m_mate;
    }

    CBasePlayer &Enemy() {
        return m_enemy;
    }

    // What the bot's brain and route tell the rules at each command.
    BotBrainGrenadeFacts &Facts() {
        return m_facts;
    }

    // Enemies are near everywhere in share of the games, from fromSeconds of the
    // round on, and never before.
    void LoadPresence(float share, float fromSeconds = 0.0f) {
        std::vector<PresenceCell> cells(TestAreas.size() * PresenceTeams);
        for (PresenceCell &cell : cells) {
            for (int bin = 0; bin < PresenceBins; bin++) {
                const bool counts = static_cast<float>(bin) * cse::botbrain::PresenceBinSeconds >= fromSeconds;
                cell[static_cast<std::size_t>(bin)] =
                    static_cast<std::uint8_t>(counts ? std::lround(share * 255.0f) : 0);
            }
        }

        const std::vector<std::uint8_t> file = PresenceMap::Serialize(bb_world_map_crc(m_world), 30, cells);
        CHECK(bb_world_load_presence(m_world, file.data(), SizeOf(file)) == BB_OK);
    }

    // People throw weaponId from about where the bot is at burst.
    void LoadPlaces(int weaponId, const Vector &burst) {
        std::vector<PersonThrow> throws;
        for (int index = 0; index < 4; index++) {
            PersonThrow thrown;
            thrown.origin = Vec3(-430.0f, 180.0f, 36.0f);
            thrown.burst = Vec3(burst.x, burst.y, burst.z);
            thrown.pitch = -5.0f;
            thrown.yaw = UTIL_VecToYaw(burst - Vector(-430.0f, 180.0f, 36.0f));
            thrown.roundSeconds = 20.0f;
            thrown.team = BB_TEAM_TERRORIST;
            thrown.weaponId = weaponId;
            thrown.recording = index;
            throws.push_back(thrown);
        }

        const std::vector<std::uint8_t> file = NadePlaces::Serialize(bb_world_map_crc(m_world), 4, throws);
        CHECK(bb_world_load_nade_places(m_world, file.data(), SizeOf(file)) == BB_OK);
    }

    // The team sees the enemy where it stands now.
    void TeamSeesEnemy() {
        bb_player_state mate {};
        mate.entity_index = MateIndex;
        mate.team = BB_TEAM_TERRORIST;
        mate.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        const Vector &enemyAt = m_enemy.pev->origin;
        mate.origin = { enemyAt.x - 100.0f, enemyAt.y, enemyAt.z };
        bb_player_state enemy = mate;
        enemy.entity_index = EnemyIndex;
        enemy.team = BB_TEAM_CT;
        enemy.origin = { enemyAt.x, enemyAt.y, enemyAt.z };
        const bb_player_state players[] = { mate, enemy };
        bb_round_state round {};
        round.flags = BB_ROUND_FREEZE_PERIOD;
        bb_coordinator_update(m_team, players, 2, &round, gpGlobals->time - 0.1f);
        round.flags = 0;
        round.time_remaining = 90.0f;
        bb_coordinator_update(m_team, players, 2, &round, gpGlobals->time);
    }

    // The bot saw an enemy at place a second ago, which has taken cover since.
    void EnemyTookCover(const Vector &place) {
        m_bot.m_enemy = &m_enemy;
        m_bot.m_enemyPlace = place;
        m_bot.m_sawEnemyAt = gpGlobals->time - 1.0f;
    }

    // Time in which nobody asks the bot for a throw, as while its route holds it.
    void Wait(float seconds) {
        gpGlobals->time += seconds;
    }

    void NextRound() {
        TheGame().rules.m_fRoundStartTime = gpGlobals->time;
    }

    // The most traces one command took.
    long MostTraces() const {
        return m_mostTraces;
    }

    // Runs the bot's commands for some seconds; each is told of its time since the
    // start, before it.
    void Run(float seconds, const std::function<void(float)> &each = nullptr) {
        const int commands = static_cast<int>(std::lround(seconds / CommandSeconds));
        for (int command = 0; command < commands; command++) {
            if (each) {
                each(static_cast<float>(command) * CommandSeconds);
            }

            BotBrainGrenades_Frame();
            if (m_bot.IsAlive()) {
                const long traces = TheGame().traces;
                BotBrainGrenades_Update(&m_bot, m_world, m_team, false, m_facts);
                usercmd_t cmd;
                cmd.viewangles = m_bot.pev->v_angle;
                BotBrainGrenades_Command(&m_bot, m_bot.pev->v_angle, CommandSeconds, false, cmd);
                m_mostTraces = std::max(m_mostTraces, TheGame().traces - traces);
                const int thrown = FakeRunCommand(m_bot, cmd, CommandSeconds);
                if (thrown != 0) {
                    m_landings.push_back({ thrown, gpGlobals->time, m_bot.pev->origin + m_bot.pev->view_ofs,
                        m_bot.pev->velocity, cmd.viewangles });
                }
            }

            gpGlobals->time += CommandSeconds;
        }
    }

    const std::vector<Landing> &Thrown() const {
        return m_landings;
    }

private:
    static void Place(CBasePlayer &player, int index, int team, const Vector &origin) {
        player.m_index = index;
        player.m_iTeam = team;
        player.pev->origin = origin;
        TheGame().players[static_cast<std::size_t>(index)] = &player;
    }

    bb_world *m_world = nullptr;
    bb_coordinator *m_team = nullptr;
    CCSBot m_bot;
    CBasePlayer m_mate;
    CBasePlayer m_enemy;
    BotBrainGrenadeFacts m_facts;
    std::vector<Landing> m_landings;
    long m_mostTraces = 0;
};

// Whether a throw heads for place, by its view alone.
bool HeadsFor(const Landing &thrown, const Vector &place) {
    constexpr float Degrees = 12.0f;
    return std::fabs(NormalizeAngle(thrown.view.y - UTIL_VecToYaw(place - thrown.eye))) < Degrees;
}

// Where a thrown flash or explosive is seconds later, flown apart from the rules: the
// game throws it 10 degrees above the view, faster the higher. A flash falls at half the
// gravity and a bounce keeps a fifth of its speed into the surface; an explosive falls at
// 0.55 of it and keeps three tenths.
bool FlightEnd(const Landing &thrown, float seconds, Vector &end) {
    constexpr float Step = 0.005f;
    const bool explosive = thrown.weaponId == WEAPON_HEGRENADE;
    const float gravity = explosive ? 440.0f : 400.0f;
    const float bounce = explosive ? 1.3f : 1.2f;
    const float pitch = thrown.view.x < 0.0f ? -10.0f + thrown.view.x * 80.0f / 90.0f
                                             : -10.0f + thrown.view.x * 100.0f / 90.0f;
    UTIL_MakeVectors(Vector(pitch, thrown.view.y, 0.0f));
    Vector velocity = gpGlobals->v_forward * std::min((90.0f - pitch) * 6.0f, 750.0f) + thrown.velocity;
    end = thrown.eye + gpGlobals->v_forward * 16.0f;
    for (float time = 0.0f; time < seconds; time += Step) {
        velocity.z -= gravity * Step;
        TraceResult trace;
        UTIL_TraceLine(end, end + velocity * Step, ignore_monsters, nullptr, &trace);
        if (trace.fAllSolid != 0) {
            return false;
        }

        end = trace.vecEndPos;
        if (trace.flFraction < 1.0f) {
            velocity = velocity - trace.vecPlaneNormal * (DotProduct(velocity, trace.vecPlaneNormal) * bounce);
            end = end + trace.vecPlaneNormal * 0.5f;
        }
    }

    return true;
}

bool Logged(const std::string &text) {
    const std::vector<std::string> &lines = TheGame().lines;
    return std::any_of(lines.begin(), lines.end(),
        [&text](const std::string &line) { return line.find(text) != std::string::npos; });
}

// Today's rules: one throw ahead in a round, whatever tables there are.
void TestSettingsOff() {
    for (const bool tables : { false, true }) {
        Match match;
        if (tables) {
            match.LoadPresence(0.0f);
            match.LoadPlaces(WEAPON_HEGRENADE, PeoplesBurst);
        }

        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Run(5.0f);
        CHECK(match.Thrown().size() == 1);
        CHECK(match.Thrown()[0].weaponId == WEAPON_HEGRENADE && HeadsFor(match.Thrown()[0], ThreatHeads));
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Run(20.0f);
        CHECK(match.Thrown().size() == 1);
        match.NextRound();
        match.Run(20.0f);
        CHECK(match.Thrown().size() == 2);
        CHECK(TheGame().lines.empty());
    }
}

void TestPresence() {
    // No enemy is ever there at this time: no throw, which stays possible.
    Match match;
    FakeSetCVar(PresenceSetting, 1.0f);
    match.LoadPresence(0.6f, 45.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Run(20.0f);
    CHECK(match.Thrown().empty());
    match.Run(10.0f);
    CHECK(match.Thrown().size() == 1);
    // The burst, not the plan, has to come at a time enemies are there.
    CHECK(match.Thrown()[0].time > RoundStart + 42.0f && match.Thrown()[0].time < RoundStart + 45.5f);

    // Under half of the games are too few.
    Match seldom;
    FakeSetCVar(PresenceSetting, 1.0f);
    seldom.LoadPresence(0.49f);
    seldom.Bot().Give(WEAPON_HEGRENADE, 1);
    seldom.Run(5.0f);
    CHECK(seldom.Thrown().empty());
    // But the team saw one near.
    seldom.TeamSeesEnemy();
    seldom.Run(5.0f);
    CHECK(seldom.Thrown().size() == 1);

    // Too long ago.
    Match forgotten;
    FakeSetCVar(PresenceSetting, 1.0f);
    forgotten.LoadPresence(0.0f);
    forgotten.TeamSeesEnemy();
    forgotten.Run(10.5f);
    forgotten.Bot().Give(WEAPON_HEGRENADE, 1);
    forgotten.Run(5.0f);
    CHECK(forgotten.Thrown().empty());

    // Without the table the rules are today's.
    Match bare;
    FakeSetCVar(PresenceSetting, 1.0f);
    bare.Bot().Give(WEAPON_HEGRENADE, 1);
    bare.Run(5.0f);
    CHECK(bare.Thrown().size() == 1);
}

// Smoke is refused in the same way; a throw at an enemy that took cover is not.
void TestPresenceBySort() {
    for (const float share : { 0.0f, 1.0f }) {
        Match match;
        FakeSetCVar(PresenceSetting, 1.0f);
        match.LoadPresence(share);
        match.Bot().Give(WEAPON_SMOKEGRENADE, 1);
        match.Run(5.0f);
        CHECK(match.Thrown().size() == (share > 0.0f ? 1u : 0u));
    }

    Match hidden({ { 0.0f, 100.0f, 40.0f, 300.0f, 80.0f } });
    FakeSetCVar(PresenceSetting, 1.0f);
    hidden.LoadPresence(0.0f);
    hidden.Bot().Give(WEAPON_HEGRENADE, 1);
    hidden.EnemyTookCover(Vector(250.0f, 200.0f, 36.0f));
    hidden.Run(3.0f);
    CHECK(hidden.Thrown().size() == 1);
}

void TestPeoplesPlaces() {
    Match match;
    FakeSetCVar(PlacesSetting, 1.0f);
    match.LoadPlaces(WEAPON_HEGRENADE, PeoplesBurst);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().Give(WEAPON_FLASHBANG, 2);
    match.Run(5.0f);
    CHECK(match.Thrown().size() == 1);
    CHECK(match.Thrown()[0].weaponId == WEAPON_HEGRENADE && HeadsFor(match.Thrown()[0], PeoplesBurst));
    match.Run(15.0f);
    CHECK(match.Thrown().size() == 1);

    // A wall hides where enemies show up, so that today's rules throw no smoke.
    Match smoke({ { 150.0f, 180.0f, 200.0f, 280.0f, 150.0f } });
    FakeSetCVar(PlacesSetting, 1.0f);
    smoke.LoadPlaces(WEAPON_SMOKEGRENADE, PeoplesBurst);
    smoke.Bot().Give(WEAPON_SMOKEGRENADE, 1);
    smoke.Bot().pev->origin = Vector(-450.0f, 300.0f, 36.0f);
    smoke.Run(5.0f);
    CHECK(smoke.Thrown().size() == 1 && HeadsFor(smoke.Thrown()[0], PeoplesBurst));

    // A teammate at the place: today's rules follow.
    Match near;
    FakeSetCVar(PlacesSetting, 1.0f);
    near.LoadPlaces(WEAPON_HEGRENADE, PeoplesBurst);
    near.Mate().pev->origin = Vector(200.0f, -300.0f, 36.0f);
    near.Bot().Give(WEAPON_HEGRENADE, 1);
    near.Run(5.0f);
    CHECK(near.Thrown().size() == 1 && HeadsFor(near.Thrown()[0], ThreatHeads));

    // A flash the thrower would see: the open room hides none.
    Match seen;
    FakeSetCVar(PlacesSetting, 1.0f);
    seen.LoadPlaces(WEAPON_FLASHBANG, PeoplesBurst);
    seen.Bot().Give(WEAPON_FLASHBANG, 2);
    seen.Run(5.0f);
    CHECK(seen.Thrown().empty());

    // With presence on too, no enemy is there now.
    Match both;
    FakeSetCVar(PlacesSetting, 1.0f);
    FakeSetCVar(PresenceSetting, 1.0f);
    both.LoadPlaces(WEAPON_HEGRENADE, PeoplesBurst);
    both.LoadPresence(0.0f);
    both.Bot().Give(WEAPON_HEGRENADE, 1);
    both.Run(5.0f);
    CHECK(both.Thrown().empty());
    both.LoadPresence(1.0f);
    both.Run(5.0f);
    CHECK(both.Thrown().size() == 1 && HeadsFor(both.Thrown()[0], PeoplesBurst));
}

// A throw broken off by an enemy in sight is none: with one of the settings on it comes
// later.
void TestGivenUp() {
    for (const char *setting : { "", PresenceSetting, LeadSetting }) {
        const bool settingOn = setting[0] != '\0';
        Match match;
        if (settingOn) {
            FakeSetCVar(setting, 1.0f);
        }

        match.LoadPresence(1.0f);
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Run(12.0f, [&match](float time) {
            match.Bot().m_enemyVisible = time > 0.8f && time < 1.5f;
            if (match.Bot().m_enemyVisible) {
                match.Bot().m_sawEnemyAt = gpGlobals->time;
            }
        });
        CHECK(match.Thrown().size() == (settingOn ? 1u : 0u));
        CHECK(!match.Bot().IsUsingGrenade());
    }
}

// Nor does it begin again at once, whatever sort it was.
void TestWaitsAfterGivingUp() {
    for (const int weaponId : { WEAPON_HEGRENADE, WEAPON_SMOKEGRENADE }) {
        Match match;
        FakeSetCVar(PresenceSetting, 1.0f);
        match.LoadPresence(1.0f);
        match.Bot().Give(weaponId, 1);
        bool broken = false;
        float again = 0.0f;
        match.Run(8.0f, [&match, &broken, &again](float time) {
            if (time > 0.8f && !broken) {
                CHECK(BotBrainGrenades_Throwing(&match.Bot()));
                broken = true;
            } else if (time > 0.92f && again == 0.0f && BotBrainGrenades_Throwing(&match.Bot())) {
                again = time;
            }

            match.Bot().m_enemyVisible = time > 0.8f && time < 0.9f;
        });
        CHECK(again > 3.7f && again < 4.5f);
    }
}

int CountLogged(const std::string &text) {
    const std::vector<std::string> &lines = TheGame().lines;
    return static_cast<int>(std::count_if(lines.begin(), lines.end(),
        [&text](const std::string &line) { return line.find(text) != std::string::npos; }));
}

// Throws of weaponId made in 2 s by bots that run past a wall between them and the
// enemies' place, from a few places.
int ThrowsOnTheRun(int weaponId, const Vector &velocity, bool table) {
    constexpr int Starts = 6;
    int thrown = 0;
    for (int start = 0; start < Starts; start++) {
        Match match({ { 100.0f, 150.0f, 140.0f, 250.0f, 90.0f } });
        FakeSetCVar(PresenceSetting, table ? 1.0f : 0.0f);
        match.LoadPresence(1.0f);
        match.Bot().Give(weaponId, 1);
        // Beside the wall about when the grenade is in hand.
        match.Bot().pev->origin = Vector(-300.0f + static_cast<float>(start) * 20.0f - velocity.x * 0.3f,
            100.0f - velocity.y, 36.0f);
        match.Mate().pev->origin = Vector(-480.0f, -480.0f, 36.0f);
        match.Bot().pev->velocity = velocity;
        match.Run(2.0f, [&match, &velocity](float) {
            match.Bot().pev->origin = match.Bot().pev->origin + velocity * CommandSeconds;
        });
        thrown += static_cast<int>(match.Thrown().size());
    }

    return thrown;
}

// The flight carries the thrower's speed: a bot that ran across its throw found
// none, and one whose planned burst had come into its sight by then looked for no
// other.
void TestThrowsOnTheRun() {
    const Vector across(120.0f, 250.0f, 0.0f);
    CHECK(ThrowsOnTheRun(WEAPON_HEGRENADE, across, false) == 0);
    CHECK(ThrowsOnTheRun(WEAPON_HEGRENADE, across, true) >= 4);
    const Vector back(120.0f, -250.0f, 0.0f);
    CHECK(ThrowsOnTheRun(WEAPON_FLASHBANG, back, false) == 0);
    CHECK(ThrowsOnTheRun(WEAPON_FLASHBANG, back, true) >= 2);
}

// What becomes of throws by bots that run at velocity, from a few places along it, for
// some seconds or until something stands in their way.
struct RunsTold {
    int thrown = 0;
    int narrow = 0;
    int givenUpPinIn = 0;
    int givenUpPinOut = 0;
    // Flashes that went off in sight of the bot, wherever it looked, and explosives that
    // went off near it.
    int ownSights = 0;
    int ownBlasts = 0;
    long mostTraces = 0;
};

struct RunOptions {
    // The velocity from when a bot has begun a throw, if it is to change.
    const Vector *turned = nullptr;
    bool ducks = false;
    // Where people's throws went, if there are any.
    const Vector *peoplesBurst = nullptr;
    // With bot_brain_grenade_run, and turned the way of the bot's route.
    bool runs = false;
};

// A route that does not end soon.
constexpr float FarAway = 2000.0f;
constexpr float DuckingOrigin = 18.0f;
constexpr float DuckingEyeHeight = 12.0f;

void Duck(CCSBot &bot) {
    bot.pev->flags |= FL_DUCKING;
    bot.pev->view_ofs = Vector(0.0f, 0.0f, DuckingEyeHeight);
}

RunsTold TellRuns(int weaponId, const std::vector<TestBox> &boxes, const Vector &from, const Vector &velocity,
    bool lead, const RunOptions &options = {}) {
    constexpr int Starts = 8;
    constexpr float StartGap = 15.0f;
    constexpr float RunSeconds = 4.5f;
    constexpr float FuseSeconds = 1.5f;
    // The rules keep 350 units; their flights, in coarser steps, end up to 7 units off.
    constexpr float BlastReach = 340.0f;
    constexpr float StepHeight = 18.0f;
    const int hull = options.ducks ? head_hull : human_hull;
    RunsTold told;
    for (int start = 0; start < Starts; start++) {
        Match match(boxes);
        FakeSetCVar(LogSetting, 1.0f);
        FakeSetCVar(PresenceSetting, 1.0f);
        FakeSetCVar(LeadSetting, lead ? 1.0f : 0.0f);
        FakeSetCVar(RunSetting, options.runs ? 1.0f : 0.0f);
        if (options.turned != nullptr) {
            match.Facts() = { false, false, true, UTIL_VecToYaw(*options.turned), FarAway };
        }

        match.LoadPresence(1.0f);
        if (options.peoplesBurst != nullptr) {
            FakeSetCVar(PlacesSetting, 1.0f);
            match.LoadPlaces(weaponId, *options.peoplesBurst);
        }

        if (options.ducks) {
            Duck(match.Bot());
        }

        match.Bot().Give(weaponId, 1);
        match.Bot().pev->origin = from + velocity * (static_cast<float>(start) * StartGap / velocity.Length());
        match.Mate().pev->origin = Vector(-480.0f, -480.0f, 36.0f);
        Vector way = velocity;
        std::size_t burst = 0;
        match.Run(RunSeconds, [&](float) {
            if (options.turned != nullptr && BotBrainGrenades_Throwing(&match.Bot())) {
                way = *options.turned;
            }

            entvars_t &bot = *match.Bot().pev;
            TraceResult trace;
            const auto move = [&](const Vector &by) {
                UTIL_TraceHull(bot.origin, bot.origin + by, ignore_monsters, hull, nullptr, &trace);
                bot.origin = trace.vecEndPos;
            };
            // Up a step, on, and down again.
            move(Vector(0.0f, 0.0f, StepHeight));
            move(way * CommandSeconds);
            bot.velocity = trace.flFraction < 1.0f ? Vector() : way;
            move(Vector(0.0f, 0.0f, -StepHeight * 2.0f));
            if (burst < match.Thrown().size() && gpGlobals->time >= match.Thrown()[burst].time + FuseSeconds) {
                Vector end;
                CHECK(FlightEnd(match.Thrown()[burst], FuseSeconds, end));
                const Vector eye = bot.origin + bot.view_ofs;
                UTIL_TraceLine(eye, end, ignore_monsters, nullptr, &trace);
                told.ownSights += weaponId == WEAPON_FLASHBANG && trace.flFraction >= 1.0f ? 1 : 0;
                told.ownBlasts += weaponId == WEAPON_HEGRENADE && (end - eye).Length() < BlastReach ? 1 : 0;
                burst++;
            }
        });
        told.thrown += static_cast<int>(match.Thrown().size());
        told.narrow += CountLogged("reason narrow");
        told.givenUpPinIn += CountLogged("pin 0 reason blocked");
        told.givenUpPinOut += CountLogged("pin 1 reason blocked");
        told.mostTraces = std::max(told.mostTraces, match.MostTraces());
    }

    return told;
}

const std::vector<TestBox> LowBox = { { 100.0f, 150.0f, 140.0f, 250.0f, 90.0f } };
const std::vector<TestBox> LongBox = { { 0.0f, 60.0f, 40.0f, 340.0f, 90.0f } };
constexpr float RunSpeed = 240.0f;
// Each of TellRuns' starts.
constexpr int AllRuns = 8;

// A running bot's throw is planned from where it will be with the pin out. Without
// bot_brain_grenade_lead it is planned from where the bot stood, and given up there.
void TestLeadPlansAhead() {
    const Vector from(-250.0f, 350.0f, 36.0f);
    const Vector south(0.0f, -RunSpeed, 0.0f);
    const RunsTold today = TellRuns(WEAPON_HEGRENADE, LowBox, from, south, false);
    CHECK(today.givenUpPinOut >= AllRuns - 1);
    const RunsTold ahead = TellRuns(WEAPON_HEGRENADE, LowBox, from, south, true);
    CHECK(ahead.thrown == AllRuns);
    CHECK(ahead.givenUpPinIn + ahead.givenUpPinOut == 0);
}

// What works from the place ahead only is not begun: no grenade comes out.
void TestLeadDropsNarrowThrows() {
    const Vector from(-250.0f, 200.0f, 36.0f);
    const float slant = RunSpeed * std::sqrt(0.5f);
    const Vector southEast(slant, -slant, 0.0f);
    const RunsTold today = TellRuns(WEAPON_HEGRENADE, LowBox, from, southEast, false);
    CHECK(today.givenUpPinOut == AllRuns);
    const RunsTold ahead = TellRuns(WEAPON_HEGRENADE, LowBox, from, southEast, true);
    CHECK(ahead.narrow >= AllRuns - 1);
    CHECK(ahead.givenUpPinIn <= 1);
    CHECK(ahead.givenUpPinOut == 0);
    CHECK(today.narrow == 0);
}

// A bot that turns off its way while it draws the grenade leaves the pin in.
void TestLeadKeepsThePinIn() {
    const Vector from(-250.0f, 200.0f, 36.0f);
    const Vector north(0.0f, RunSpeed, 0.0f);
    const Vector east(RunSpeed, 0.0f, 0.0f);
    const RunsTold today = TellRuns(WEAPON_FLASHBANG, LongBox, from, north, false, { &east });
    CHECK(today.givenUpPinOut == AllRuns);
    const RunsTold ahead = TellRuns(WEAPON_FLASHBANG, LongBox, from, north, true, { &east });
    CHECK(ahead.givenUpPinIn == AllRuns);
    CHECK(ahead.givenUpPinOut == 0);
}

// The bot runs on while the fuse burns, and does not run into sight of its own flash.
void TestLeadHidesFlashesFromTheThrower() {
    const Vector from(-350.0f, 0.0f, 36.0f);
    const Vector north(0.0f, RunSpeed, 0.0f);
    const RunsTold today = TellRuns(WEAPON_FLASHBANG, LongBox, from, north, false);
    CHECK(today.thrown == AllRuns);
    CHECK(today.ownSights >= AllRuns / 2);
    const RunsTold ahead = TellRuns(WEAPON_FLASHBANG, LongBox, from, north, true);
    CHECK(ahead.thrown == AllRuns);
    CHECK(ahead.ownSights == 0);
    // A command still flies one sweep of flights at most; the walk ahead is little.
    constexpr long WalkTraces = 150;
    CHECK(ahead.mostTraces <= today.mostTraces + WalkTraces);
}

// How fast a bot runs along each axis on a slant, and a ducking one.
const float RunSlant = RunSpeed * std::sqrt(0.5f);
constexpr float DuckSpeed = 100.0f;
const float DuckSlant = DuckSpeed * std::sqrt(0.5f);

// Nor does it run on to where its explosive goes off, be it thrown ahead or at people's
// place: it throws none, or later, and has not taken it out for nothing.
void TestLeadKeepsOffItsExplosives() {
    const Vector east(RunSpeed, 0.0f, 0.0f);
    const RunsTold toward = TellRuns(WEAPON_HEGRENADE, LowBox, Vector(-350.0f, 200.0f, 36.0f), east, true);
    CHECK(toward.thrown == 0);
    CHECK(toward.ownBlasts == 0);
    CHECK(toward.givenUpPinIn + toward.givenUpPinOut == 0);

    const Vector northEast(RunSlant, RunSlant, 0.0f);
    const RunsTold past = TellRuns(WEAPON_HEGRENADE, LowBox, Vector(-345.0f, -115.0f, 36.0f), northEast, true);
    CHECK(past.thrown == AllRuns);
    CHECK(past.ownBlasts == 0);

    const Vector from(-340.0f, 240.0f, 36.0f);
    const Vector burst(450.0f, -100.0f, 5.0f);
    const Vector gap(burst.x - from.x, burst.y - from.y, 0.0f);
    RunOptions options;
    options.peoplesBurst = &burst;
    const RunsTold people = TellRuns(WEAPON_HEGRENADE, {}, from, gap * (RunSpeed / gap.Length()), true, options);
    CHECK(people.thrown == AllRuns);
    CHECK(people.ownBlasts == 0);
    CHECK(people.givenUpPinIn + people.givenUpPinOut == 0);
}

// Once the pin is out the bot aims from where it is, not from where it would be after
// drawing the grenade.
void TestLeadAimsFromWhereItIs() {
    const Vector southEast(RunSlant, -RunSlant, 0.0f);
    const RunsTold ahead = TellRuns(WEAPON_HEGRENADE, LowBox, Vector(-450.0f, 200.0f, 36.0f), southEast, true);
    CHECK(ahead.thrown == AllRuns);
    CHECK(ahead.givenUpPinOut == 0);
}

// The walk ahead takes steps as players do: a bot taken to stop at one would run near its
// own explosive.
void TestLeadTakesSteps() {
    const std::vector<TestBox> ledge = { { 60.0f, -300.0f, 500.0f, -200.0f, 16.0f } };
    const Vector north(0.0f, RunSpeed, 0.0f);
    const RunsTold ahead = TellRuns(WEAPON_HEGRENADE, ledge, Vector(100.0f, -460.0f, 36.0f), north, true);
    CHECK(ahead.thrown == AllRuns);
    CHECK(ahead.ownBlasts == 0);
}

// A ducking bot stays low on its way: behind this wall it does not see its flash, which a
// standing player would.
void TestLeadOfDuckingBots() {
    const std::vector<TestBox> lowWall = { { 60.0f, -60.0f, 500.0f, -20.0f, 38.0f } };
    RunOptions options;
    options.ducks = true;
    const Vector east(DuckSpeed, 0.0f, 0.0f);
    const Vector from(-120.0f, -120.0f, DuckingOrigin);
    const RunsTold behind = TellRuns(WEAPON_FLASHBANG, lowWall, from, east, true, options);
    CHECK(behind.thrown == AllRuns);
    CHECK(behind.ownSights == 0);
    CHECK(behind.givenUpPinIn + behind.givenUpPinOut == 0);

    // While the fuse burns it goes on at its full speed, not at the share of it that it is
    // taken to go until then.
    const Vector corner(-460.0f, 460.0f, DuckingOrigin);
    const RunsTold along = TellRuns(WEAPON_FLASHBANG, LongBox, corner, east, true, options);
    CHECK(along.thrown > 0);
    CHECK(along.ownSights == 0);
    CHECK(along.givenUpPinOut == 0);
}

// A bot stuck in the map stays where it is, though the engine lets it through everything.
void TestLeadOfStuckBots() {
    constexpr float InTheFloor = 10.0f;
    Match match(LowBox);
    FakeSetCVar(LeadSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->origin = Vector(-250.0f, 200.0f, InTheFloor);
    match.Bot().pev->velocity = Vector(RunSpeed, 0.0f, 0.0f);
    match.Mate().pev->origin = Vector(-480.0f, -480.0f, 36.0f);
    match.Run(2.0f);
    CHECK(match.Thrown().size() == 1);
}

// Before a plan is dropped as narrow, any throw at its target will do.
void TestLeadTriesTheTarget() {
    RunOptions options;
    options.ducks = true;
    const Vector northEast(DuckSlant, DuckSlant, 0.0f);
    const Vector from(-250.0f, -300.0f, DuckingOrigin);
    const RunsTold ahead = TellRuns(WEAPON_FLASHBANG, {}, from, northEast, true, options);
    CHECK(ahead.thrown >= AllRuns / 2);
}

// What was not begun was no throw: once one works, the bot begins it, in the same round
// and without the wait after a throw given up.
void TestLeadForgetsNarrowThrows() {
    constexpr float NextPlanSeconds = 0.6f;
    const Vector southEast(RunSlant, -RunSlant, 0.0f);
    Match match(LowBox);
    FakeSetCVar(LogSetting, 1.0f);
    FakeSetCVar(LeadSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->origin = Vector(-250.0f, 200.0f, 36.0f);
    match.Mate().pev->origin = Vector(-480.0f, -480.0f, 36.0f);
    float narrowAt = 0.0f;
    float begunAt = 0.0f;
    match.Run(3.0f, [&](float time) {
        entvars_t &bot = *match.Bot().pev;
        if (narrowAt == 0.0f && Logged("reason narrow")) {
            narrowAt = time;
        }

        if (begunAt == 0.0f && BotBrainGrenades_Throwing(&match.Bot())) {
            begunAt = time;
        }

        bot.velocity = narrowAt == 0.0f ? southEast : Vector();
        bot.origin = bot.origin + bot.velocity * CommandSeconds;
    });
    CHECK(narrowAt > 0.0f);
    CHECK(begunAt > narrowAt && begunAt < narrowAt + NextPlanSeconds);
    CHECK(match.Thrown().size() == 1);
}

// Has the bot, 1 s after an enemy took cover, plan a throw that it has not begun.
void PlanOnly(Match &match) {
    FakeSetCVar(LogSetting, 1.0f);
    FakeSetCVar(LeadSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->origin = Vector(-250.0f, 350.0f, 36.0f);
    match.Mate().pev->origin = Vector(-480.0f, -480.0f, 36.0f);
    match.EnemyTookCover(Vector(300.0f, 200.0f, 36.0f));
    match.Run(CommandSeconds);
    CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
}

// A plan not begun goes when an enemy comes into sight, when the plan has got old and when
// the setting goes off.
void TestLeadDropsPlansNotBegun() {
    constexpr float FewCommands = 0.1f;
    {
        Match match(LowBox);
        PlanOnly(match);
        match.Run(FewCommands);
        CHECK(BotBrainGrenades_Throwing(&match.Bot()));
    }

    {
        Match match(LowBox);
        PlanOnly(match);
        match.Bot().m_enemyVisible = true;
        match.Bot().m_sawEnemyAt = gpGlobals->time;
        match.Run(FewCommands);
        match.Bot().m_enemyVisible = false;
        match.Run(FewCommands);
        CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
        CHECK(!Logged("given-up"));
    }

    // The enemy is forgotten 4 s after it was seen, and the bot has not been calm for 5 s.
    {
        Match match(LowBox);
        PlanOnly(match);
        match.Wait(3.5f);
        match.Run(FewCommands);
        CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
    }

    // Until it plans again no flight is tried, and then it throws by today's rules: the
    // plan counts neither as the round's throw nor as one at that place.
    {
        Match match;
        FakeSetCVar(LeadSetting, 1.0f);
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Run(CommandSeconds);
        CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
        FakeSetCVar(LeadSetting, 0.0f);
        const long traces = TheGame().traces;
        match.Run(FewCommands);
        CHECK(TheGame().traces == traces);
        CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
        match.Run(5.0f);
        CHECK(match.Thrown().size() == 1);
    }
}

// How a bot that begins a throw in an open room moves, when it runs at velocity and its route
// leads wayYaw for wayLeft more, and the way it goes.
BotBrainGrenadeFeet FeetOf(
    const Vector &velocity, float wayYaw, float wayLeft, float &yaw, bool wantsToMove = false) {
    Match match;
    FakeSetCVar(RunSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->velocity = velocity;
    match.Facts() = { false, wantsToMove, true, wayYaw, wayLeft };
    match.Run(CommandSeconds * 3.0f);
    CHECK(BotBrainGrenades_Throwing(&match.Bot()));
    return BotBrainGrenades_Feet(&match.Bot(), yaw);
}

bool IsYaw(float yaw, float wanted) {
    constexpr float Slack = 0.5f;
    return std::fabs(NormalizeAngle(yaw - wanted)) < Slack;
}

// A bot on its way runs on: along its route, or as it ran where that ends or leads back, if
// there is room. One that stands stays.
void TestRunChoosesTheWay() {
    constexpr float ShortWay = 200.0f;
    constexpr float Aside = 40.0f;
    constexpr float Back = 170.0f;
    const Vector east(RunSpeed, 0.0f, 0.0f);
    float yaw = 0.0f;
    CHECK(FeetOf(east, Aside, FarAway, yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Aside));
    CHECK(FeetOf(east, Back, FarAway, yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, 0.0f));
    CHECK(FeetOf(east, Aside, ShortWay, yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, 0.0f));
    CHECK(FeetOf(Vector(), Aside, FarAway, yaw) == BotBrainGrenadeFeet::Stand);
    // Setting out, whichever way it drifts.
    const Vector drift(-RunSpeed / 10.0f, 0.0f, 0.0f);
    CHECK(FeetOf(drift, Aside, FarAway, yaw, true) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Aside));
    CHECK(FeetOf(drift, Aside, ShortWay, yaw, true) == BotBrainGrenadeFeet::Own);

    // The room ends just before it.
    constexpr float SettingOut = 60.0f;
    const Vector west(-SettingOut, 0.0f, 0.0f);
    constexpr float Inward = 10.0f;
    CHECK(FeetOf(west, Inward, FarAway, yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Inward));
    CHECK(FeetOf(west, Inward, ShortWay, yaw) == BotBrainGrenadeFeet::Own);
}

// It turns with its route, goes on where that ends, and stops being led once it gets nowhere.
void TestRunFollowsTheRoute() {
    constexpr float Turned = 60.0f;
    constexpr float AlmostThere = 50.0f;
    constexpr float NearlyStuck = 0.25f;
    Match match;
    FakeSetCVar(RunSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->velocity = Vector(RunSpeed, 0.0f, 0.0f);
    match.Facts() = { false, false, true, 0.0f, FarAway };
    match.Run(0.1f);
    match.Facts().wayYaw = Turned;
    match.Run(0.1f);
    float yaw = 0.0f;
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Turned));
    match.Facts().wayLeft = AlmostThere;
    match.Run(0.1f);
    match.Facts() = { false, false, true, 0.0f, FarAway };
    match.Run(0.1f);
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Turned));
    match.Bot().pev->velocity = Vector();
    match.Run(NearlyStuck);
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Run);
    match.Run(0.1f);
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Own);
    match.Run(3.0f);
    CHECK(match.Thrown().size() == 1);
}

// One told to stand sets out as soon as its policy does, along its route or, without one, by the
// policy's own keys, and is not told to stand again when the policy lets go.
void TestRunSetsOutMeanwhile() {
    constexpr float Aside = 40.0f;
    constexpr float ShortWay = 200.0f;
    for (const float wayLeft : { FarAway, ShortWay }) {
        Match match;
        FakeSetCVar(RunSetting, 1.0f);
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Facts() = { false, false, true, Aside, wayLeft };
        match.Run(0.5f);
        float yaw = 0.0f;
        CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Stand);
        match.Facts().wantsToMove = true;
        match.Run(CommandSeconds);
        const BotBrainGrenadeFeet feet = wayLeft == FarAway ? BotBrainGrenadeFeet::Run : BotBrainGrenadeFeet::Own;
        CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == feet);
        CHECK(feet == BotBrainGrenadeFeet::Own || IsYaw(yaw, Aside));
        match.Facts().wantsToMove = false;
        match.Run(0.1f);
        CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == feet);
        match.Run(3.0f);
        CHECK(match.Thrown().size() == 1);
    }
}

// One that ran its own way takes the route once a wall ends that.
void TestRunTurnsAtAWall() {
    constexpr float Back = 170.0f;
    constexpr float BeforeTheWall = 40.0f;
    Match match;
    FakeSetCVar(RunSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Bot().pev->velocity = Vector(RunSpeed, 0.0f, 0.0f);
    match.Facts() = { false, false, true, Back, FarAway };
    match.Run(0.1f);
    float yaw = 0.0f;
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, 0.0f));
    match.Bot().pev->origin.x = RoomHalfWidth - BeforeTheWall;
    match.Run(0.1f);
    CHECK(BotBrainGrenades_Feet(&match.Bot(), yaw) == BotBrainGrenadeFeet::Run && IsYaw(yaw, Back));
}

// Planned from where its route takes it, a throw is made that a bot which only turned off its
// way would give up.
void TestRunPlansAlongTheRoute() {
    const Vector from(-250.0f, 200.0f, 36.0f);
    const Vector northEast(RunSlant, RunSlant, 0.0f);
    const Vector north(0.0f, RunSpeed, 0.0f);
    RunOptions options;
    options.turned = &north;
    const RunsTold today = TellRuns(WEAPON_FLASHBANG, LongBox, from, northEast, true, options);
    options.runs = true;
    const RunsTold led = TellRuns(WEAPON_FLASHBANG, LongBox, from, northEast, true, options);
    CHECK(led.thrown >= today.thrown);
    CHECK(led.givenUpPinIn + led.givenUpPinOut <= today.givenUpPinIn + today.givenUpPinOut);
    CHECK(led.ownSights == 0);
}

// With the pin in, a grenade goes away once the bot's brain sees an enemy, whom ZBot takes
// none of while it holds one; with the pin out it is thrown. Meanwhile it is not ZBot's.
void TestRunMindsEnemies() {
    constexpr float Drawing = 0.4f;
    constexpr float PinOut = 0.95f;
    for (const bool on : { false, true }) {
        for (const float seenAt : { Drawing, PinOut }) {
            Match match;
            FakeSetCVar(LogSetting, 1.0f);
            FakeSetCVar(RunSetting, on ? 1.0f : 0.0f);
            match.Bot().Give(WEAPON_HEGRENADE, 1);
            match.Run(2.5f, [&match, seenAt](float time) { match.Facts().seesEnemy = time >= seenAt; });
            const bool putAway = on && seenAt == Drawing;
            CHECK(match.Thrown().size() == (putAway ? 0u : 1u));
            CHECK(Logged("pin 0 reason enemy") == putAway);
        }

        Match match;
        FakeSetCVar(RunSetting, on ? 1.0f : 0.0f);
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        CHECK(!BotBrainGrenades_KeepsFromZBot(&match.Bot()));
        match.Run(Drawing);
        CHECK(BotBrainGrenades_KeepsFromZBot(&match.Bot()) == on);
        float yaw = 0.0f;
        CHECK((BotBrainGrenades_Feet(&match.Bot(), yaw) != BotBrainGrenadeFeet::Own) == on);
        // Once its policy no longer moves the bot, the grenade is ZBot's.
        BotBrainGrenades_Drop(&match.Bot());
        CHECK(!BotBrainGrenades_Throwing(&match.Bot()));
        CHECK(!BotBrainGrenades_KeepsFromZBot(&match.Bot()));
        // Nor is one planned with an enemy in sight.
        Match seeing;
        FakeSetCVar(RunSetting, on ? 1.0f : 0.0f);
        seeing.Bot().Give(WEAPON_HEGRENADE, 1);
        seeing.Facts().seesEnemy = true;
        seeing.Run(Drawing);
        CHECK(BotBrainGrenades_Throwing(&seeing.Bot()) != on);
    }
}

void TestLog() {
    Match match;
    FakeSetCVar(LogSetting, 1.0f);
    FakeSetCVar(PresenceSetting, 1.0f);
    match.LoadPresence(0.0f);
    match.Bot().m_iAccount = 700;
    match.Bot().m_canBuy = true;
    match.Run(0.6f);
    // Two flashes and a smoke.
    CHECK(match.Bot().m_iAccount == 0);
    CHECK(Logged("bot_brain: grenade refused room entry T at 20.0 reason presence\n"));
    const std::size_t lines = TheGame().lines.size();
    match.Run(3.0f);
    CHECK(TheGame().lines.size() == lines);

    match.LoadPresence(1.0f);
    match.Bot().Take(WEAPON_SMOKEGRENADE);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Run(3.0f);
    CHECK(match.Thrown().size() == 1);
    // The grenade goes off: the game tells of it with its model gone.
    CGrenade grenade;
    grenade.pev->origin = Vector(350.0f, 150.0f, 5.0f);
    grenade.pev->owner = match.Bot().edict();
    grenade.pev->dmgtime = gpGlobals->time - 0.01f;
    TheGame().grenades.push_back(&grenade);
    const int kind = match.Thrown()[0].weaponId;
    CHECK(kind == WEAPON_HEGRENADE);
    BotBrainGrenades_OnEvent(EVENT_HE_GRENADE_EXPLODED, &match.Bot(), nullptr);
    // A second one nobody threw by these rules counts for none.
    BotBrainGrenades_OnEvent(EVENT_HE_GRENADE_EXPLODED, &match.Bot(), nullptr);
    match.Enemy().pev->origin = Vector(350.0f, -350.0f, 5.0f);
    match.Run(3.0f);
    match.Enemy().pev->origin = Vector(350.0f, 450.0f, 5.0f);
    match.Run(3.1f);
    CHECK(Logged("bot_brain: grenade burst room entry explosive T at 2"));
    CHECK(Logged("bot_brain: grenade landed room entry explosive T at 2"));
    CHECK(Logged(" speed 0 off-plan "));
    CHECK(Logged("from -450 200 36 to 350 150 5 enemy 609 least 300 later 300 mates 0 self 0\n"));

    match.Bot().m_alive = false;
    match.Run(0.1f);
    CHECK(Logged("bot_brain: grenade life room T lived 12."));
    CHECK(Logged(" money 700 bought 0 2 1 carried 1 2 1 threw 1 0 0 asked "));
    CHECK(Logged("entry/presence:"));
}

// Bots buy in the freeze time: the log has the money from before it was spent.
void TestLogOfMoney() {
    Match match;
    FakeSetCVar(LogSetting, 1.0f);
    match.NextRound();
    TheGame().rules.m_freeze = true;
    match.Bot().m_iAccount = 700;
    match.Bot().m_canBuy = true;
    match.Run(4.0f);
    CHECK(match.Bot().m_iAccount == 0);
    TheGame().rules.m_freeze = false;
    match.Run(1.0f);
    match.Bot().m_alive = false;
    match.Run(0.1f);
    CHECK(Logged(" money 700 bought 0 2 1 carried 0 2 1 "));
}

void TestLogOfFlash() {
    // The flash bursts behind a wall, which the enemy's place is behind too.
    Match walled({ { 0.0f, 0.0f, 40.0f, 400.0f, 220.0f } });
    FakeSetCVar(LogSetting, 1.0f);
    walled.Bot().Give(WEAPON_FLASHBANG, 1);
    walled.Run(4.0f);
    CHECK(walled.Thrown().size() == 1);
    const Vector burst(100.0f, 200.0f, 20.0f);
    walled.Mate().pev->origin = Vector(400.0f, 200.0f, 36.0f);
    walled.Mate().pev->v_angle = Vector(0.0f, 180.0f, 0.0f);
    // The game passes the place where an entity should be.
    BotBrainGrenades_OnEvent(EVENT_FLASHBANG_GRENADE_EXPLODED, &walled.Bot(),
        reinterpret_cast<CBaseEntity *>(const_cast<Vector *>(&burst)));
    walled.Enemy().m_alive = false;
    TheGame().rules.m_fRoundStartTime = gpGlobals->time;
    walled.Run(0.1f);
    CHECK(Logged(" to 100 200 20 enemy 738 least 738 later -1 mates 1 self 0\n"));
}

void TestLogOfGivenUp() {
    Match match;
    FakeSetCVar(LogSetting, 1.0f);
    match.Bot().Give(WEAPON_HEGRENADE, 1);
    match.Run(1.0f, [&match](float time) { match.Bot().m_enemyVisible = time > 0.8f; });
    CHECK(Logged("bot_brain: grenade given-up room entry explosive T at 20.8 after 0.8 pin 1 reason enemy\n"));
    match.Bot().m_enemyVisible = false;
    match.NextRound();
    match.Run(21.0f);
    // It dies with the next one in hand.
    Match dying;
    FakeSetCVar(LogSetting, 1.0f);
    dying.Bot().Give(WEAPON_HEGRENADE, 1);
    dying.Run(0.5f);
    dying.Bot().m_alive = false;
    dying.Run(0.1f);
    dying.Run(1.0f);
    CHECK(Logged("reason died\n"));
    const std::vector<std::string> &told = TheGame().lines;
    CHECK(std::count_if(told.begin(), told.end(),
              [](const std::string &line) { return line.find("given-up") != std::string::npos; }) == 1);
    // The log changes nothing: only the settings do away with its plan.
    CHECK(BotBrainGrenades_Throwing(&dying.Bot()));
    FakeSetCVar(PresenceSetting, 1.0f);
    dying.Run(0.1f);
    CHECK(!BotBrainGrenades_Throwing(&dying.Bot()));

    // Nobody asks the bomb's carrier.
    Match carrier;
    FakeSetCVar(LogSetting, 1.0f);
    carrier.Bot().Give(WEAPON_HEGRENADE, 1);
    carrier.Bot().m_carriesBomb = true;
    carrier.Run(2.0f);
    carrier.Bot().m_carriesBomb = false;
    CHECK(carrier.Thrown().empty());
    // What is open is told as the map ends.
    BotBrainGrenades_Reset();
    CHECK(Logged("asked 0 refused entry/bomb-carrier:4\n"));
}

} // namespace

int main() {
    BotBrainGrenades_RegisterCVars();
    TestSettingsOff();
    TestPresence();
    TestPresenceBySort();
    TestPeoplesPlaces();
    TestGivenUp();
    TestWaitsAfterGivingUp();
    TestThrowsOnTheRun();
    TestLeadPlansAhead();
    TestLeadDropsNarrowThrows();
    TestLeadKeepsThePinIn();
    TestLeadHidesFlashesFromTheThrower();
    TestLeadKeepsOffItsExplosives();
    TestLeadAimsFromWhereItIs();
    TestLeadTakesSteps();
    TestLeadOfDuckingBots();
    TestLeadOfStuckBots();
    TestLeadTriesTheTarget();
    TestLeadForgetsNarrowThrows();
    TestLeadDropsPlansNotBegun();
    TestRunChoosesTheWay();
    TestRunFollowsTheRoute();
    TestRunSetsOutMeanwhile();
    TestRunTurnsAtAWall();
    TestRunPlansAlongTheRoute();
    TestRunMindsEnemies();
    TestLog();
    TestLogOfMoney();
    TestLogOfFlash();
    TestLogOfGivenUp();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    std::printf("grenade rules: all checks passed\n");
    return 0;
}
