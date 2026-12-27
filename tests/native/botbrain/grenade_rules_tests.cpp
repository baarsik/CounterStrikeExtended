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
        for (const char *setting : { PresenceSetting, PlacesSetting, LogSetting }) {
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

    void NextRound() {
        TheGame().rules.m_fRoundStartTime = gpGlobals->time;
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
                BotBrainGrenades_Update(&m_bot, m_world, m_team, false);
                usercmd_t cmd;
                cmd.viewangles = m_bot.pev->v_angle;
                BotBrainGrenades_Command(&m_bot, m_bot.pev->v_angle, CommandSeconds, false, cmd);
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
    std::vector<Landing> m_landings;
};

// Whether a throw heads for place, by its view alone.
bool HeadsFor(const Landing &thrown, const Vector &place) {
    constexpr float Degrees = 12.0f;
    return std::fabs(NormalizeAngle(thrown.view.y - UTIL_VecToYaw(place - thrown.eye))) < Degrees;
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
    hidden.Bot().m_enemy = &hidden.Enemy();
    hidden.Bot().m_enemyPlace = Vector(250.0f, 200.0f, 36.0f);
    hidden.Bot().m_sawEnemyAt = gpGlobals->time - 1.0f;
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

// A throw broken off by an enemy in sight is none: with a table on it comes later.
void TestGivenUp() {
    for (const bool table : { false, true }) {
        Match match;
        FakeSetCVar(PresenceSetting, table ? 1.0f : 0.0f);
        match.LoadPresence(1.0f);
        match.Bot().Give(WEAPON_HEGRENADE, 1);
        match.Run(12.0f, [&match](float time) {
            match.Bot().m_enemyVisible = time > 0.8f && time < 1.5f;
            if (match.Bot().m_enemyVisible) {
                match.Bot().m_sawEnemyAt = gpGlobals->time;
            }
        });
        CHECK(match.Thrown().size() == (table ? 1u : 0u));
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
