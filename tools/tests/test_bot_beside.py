"""What a recorded learned bot pays for being in a teammate's way: compiles the adapter's pieces that find out with a
small game around them, and reads which of its rules leave a bot to the policy."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import run_probe, without_comments, words  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'
LIBRARY = ROOT / 'src/botbrain/include'
EXECUTE = 'void BotBrain_ExecuteCommand(CBot *bot, usercmd_t &cmd, byte &msec) {'
CHARGE = 'void ChargeForBeside(CCSBot *bot, BotMover mover, bool policyLeads, float seconds) {'
FREE = ('uint32_t FreeBot(BrainSlot &slot, CCSBot *bot, const usercmd_t &zbot, usercmd_t &cmd, '
        'BotMover &mover) {')

PROBE = r'''
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "@BESIDE@"

using cse::botbrain_watch::BotMover;

struct Vector {
    Vector(float x = 0.0f, float y = 0.0f, float z = 0.0f) : x(x), y(y), z(z) {}
    Vector operator+(const Vector &other) const { return Vector(x + other.x, y + other.y, z + other.z); }
    Vector operator-(const Vector &other) const { return Vector(x - other.x, y - other.y, z - other.z); }
    Vector operator*(float scale) const { return Vector(x * scale, y * scale, z * scale); }
    float Length() const { return std::sqrt(x * x + y * y + z * z); }
    float Length2D() const { return std::hypot(x, y); }

    float x, y, z;
};
struct Vector2D { float x, y; };
Vector2D WayOf(float yaw) { return { std::cos(yaw * 0.0174532925f), std::sin(yaw * 0.0174532925f) }; }

constexpr int FL_DUCKING = 1;
enum { human_hull = 1, head_hull = 3 };
enum IGNORE_MONSTERS { ignore_monsters = 1 };
struct entvars_t { Vector origin, velocity; int flags = 0; };
struct CBasePlayer {
    bool IsAlive() const { return alive; }
    int edict() const { return 0; }

    entvars_t vars;
    entvars_t *pev = &vars;
    bool alive = true;
    int m_iTeam = 1;
};
struct CCSBot : CBasePlayer {
    float GetTimeSinceLastSawEnemy() const { return sinceEnemy; }
    float sinceEnemy = 60.0f;
};
struct TraceResult { float flFraction = 1.0f; int fStartSolid = 0; Vector vecEndPos; };

// East of x = 0 a corridor leaves a body's middle 20 units to each side, west of it 500.
int g_traces = 0;
void UTIL_TraceHull(const Vector &start, const Vector &end, IGNORE_MONSTERS, int, int, TraceResult *trace) {
    constexpr int Steps = 1000;
    g_traces++;
    for (int step = 0; step <= Steps; step++) {
        const float fraction = static_cast<float>(step) / Steps;
        const Vector place = start + (end - start) * fraction;
        if (std::fabs(place.y) > (place.x > 0.0f ? 20.0f : 500.0f)) {
            break;
        }

        trace->flFraction = fraction;
        trace->vecEndPos = place;
    }
}

struct Rules { bool IsFreezePeriod() const { return freeze; } bool freeze = false; } g_rules;
Rules *CSGameRules() { return &g_rules; }
struct Globals { float time = 100.0f; int maxClients = 4; } g_globals;
Globals *gpGlobals = &g_globals;
struct cvar_t { float value; };
cvar_t cv_bot_brain_place_costs { 1.0f };
cvar_t cv_bot_brain_beside_cost { 0.2f };
constexpr int PlaceCostTeammate = 1;
constexpr int PlaceCostReturn = 2;
int g_recording = 0;
int *g_recorder = &g_recording;
float g_liveSince = 0.0f;

CCSBot g_bot;
std::array<CBasePlayer, 3> g_others;
CBasePlayer *UTIL_PlayerByIndex(int index) {
    return index == 1 ? &g_bot : &g_others[static_cast<std::size_t>(index) - 2];
}
bool UTIL_IsValidPlayer(CBasePlayer *player) { return player != nullptr; }
float g_paid = 0.0f;
void Reward(CBasePlayer *, float reward) { g_paid -= reward; }

@PIECES@

// The price a second with others at these places, the rest dead.
float Paid(float x, std::initializer_list<float> others, BotMover mover = BotMover::Policy, bool leads = true,
    float seconds = 1.0f) {
    g_bot.vars.origin = Vector(x);
    std::size_t index = 0;
    for (CBasePlayer &other : g_others) {
        other.alive = index < others.size();
        other.vars.origin = other.alive ? Vector(others.begin()[index]) : Vector(x);
        index++;
    }

    g_paid = 0.0f;
    g_traces = 0;
    ChargeForBeside(&g_bot, mover, leads, seconds);
    return g_paid;
}

void Row(const char *name, float paid) { std::printf("%s %.3f\n", name, paid); }

int main() {
    Row("corridor", Paid(300.0f, { 340.0f }));
    Row("step-back", Paid(300.0f, { 395.0f }));
    Row("open", Paid(-300.0f, { -340.0f }));
    Row("open-step-back", Paid(-300.0f, { -395.0f }));
    // One of the two in the corridor's mouth, whichever.
    Row("mate-in-it", Paid(-20.0f, { 75.0f }));
    Row("bot-in-it", Paid(75.0f, { -20.0f }));
    // The dearest teammate is paid for, once.
    Row("two", Paid(300.0f, { 395.0f, 340.0f, 260.0f }));
    Row("alone", Paid(300.0f, {}));
    Row("far", Paid(300.0f, { 500.0f }));
    std::printf("traces %d\n", g_traces);
    Row("unstick", Paid(300.0f, { 340.0f }, BotMover::Unstick));
    Row("unstick-errand", Paid(300.0f, { 340.0f }, BotMover::Unstick, false));
    Row("route", Paid(300.0f, { 340.0f }, BotMover::Route));
    Row("half-a-second", Paid(300.0f, { 340.0f }, BotMover::Policy, true, 0.5f));
    g_bot.sinceEnemy = 0.0f;
    Row("fight", Paid(300.0f, { 340.0f }));
    g_bot.sinceEnemy = 60.0f;
    g_liveSince = g_globals.time - 3.0f;
    Row("round-start", Paid(300.0f, { 340.0f }));
    g_liveSince = 0.0f;
    g_others[0].vars.velocity = Vector(250.0f);
    Row("mate-runs", Paid(300.0f, { 340.0f }));
    g_bot.vars.velocity = Vector(250.0f);
    Row("both-run", Paid(300.0f, { 340.0f }));
    g_bot.vars.velocity = Vector();
    g_others[0].vars.velocity = Vector();
    g_others[0].m_iTeam = 2;
    Row("enemy", Paid(300.0f, { 340.0f }));
    g_others[0].m_iTeam = 1;
    g_rules.freeze = true;
    Row("freeze", Paid(300.0f, { 340.0f }));
    g_rules.freeze = false;
    cv_bot_brain_place_costs.value = 2.0f;
    Row("returns-only", Paid(300.0f, { 340.0f }));
    cv_bot_brain_place_costs.value = 0.0f;
    Row("off", Paid(300.0f, { 340.0f }));
    std::printf("traces-off %d\n", g_traces);
    cv_bot_brain_place_costs.value = 3.0f;
    Row("both", Paid(300.0f, { 340.0f }));
    g_recorder = nullptr;
    Row("not-recorded", Paid(300.0f, { 340.0f }));
}
'''


class BotBesideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
        cls.execute = words(without_comments(function(cls.adapter, EXECUTE)))

    def test_what_a_bot_pays(self):
        pieces = '\n'.join(function(self.adapter, signature) for signature in (
            'int PlaceCosts() {', 'bool AtOpening(CBasePlayer *player) {', CHARGE))
        # The movers' header names one of the library's.
        source = PROBE.replace('@PIECES@', pieces).replace('@BESIDE@', (GAME_SIDE / 'bot_brain_beside.h').as_posix())
        output = run_probe(self, source, GAME_SIDE / 'bot_brain_beside.cpp', include=LIBRARY)
        paid = {name: float(value) for name, value in map(str.split, output.splitlines())}
        self.assertEqual(paid, {
            'corridor': 0.2, 'step-back': 0.1, 'open': 0.1, 'open-step-back': 0.0, 'mate-in-it': 0.1,
            'bot-in-it': 0.1, 'two': 0.2, 'alone': 0.0, 'far': 0.0, 'traces': 0.0, 'unstick': 0.2,
            'unstick-errand': 0.0, 'route': 0.0, 'half-a-second': 0.1, 'fight': 0.0, 'round-start': 0.0,
            'mate-runs': 0.2, 'both-run': 0.0, 'enemy': 0.0, 'freeze': 0.0, 'returns-only': 0.0, 'off': 0.0,
            'traces-off': 0.0, 'both': 0.2, 'not-recorded': 0.0})

    def test_only_the_policys_own_branch_leaves_a_bot_to_it(self):
        self.assertEqual(self.execute.count('policyLeads = true;'), 1)
        self.assertIn('bool policyLeads = false;', self.execute)
        self.assertIn('ChargeForBeside(csBot, mover, policyLeads,', self.execute)
        self.assertIn('policyLeads, static_cast<float>(msec) / MillisecondsPerSecond);', self.execute)
        self.assertIn('if (cv_bot_brain_sidestep.value != 0.0f) {', self.execute)
        # Which rule frees a bot goes with its model.
        self.assertNotIn('FreeBlockedBot(', self.execute)
        self.assertNotIn('FreeStuckBot(', self.execute)
        self.assertIn('PlaysAsDrawn(slot) ? FreeStuckBot(', words(without_comments(function(self.adapter, FREE))))
        # Bots are freed when blocked in three branches; two of them run to the bomb and on an errand.
        branches = self.execute.split('FreeBot(')
        self.assertEqual(len(branches), 4)
        for mover, before in zip(('mover = BotMover::Fetch;', 'mover = BotMover::Errand;'), branches):
            self.assertIn(mover, before)
            self.assertNotIn('policyLeads = true;', before)
        self.assertIn('else { const float seconds', branches[2])
        self.assertIn('policyLeads = true;', branches[2])

    def test_defaults_charge_nothing_and_leave_stepping_aside_to_the_policy(self):
        for name, default in (('Sidestep', '0'), ('PlaceCosts', '0'), ('BesideCost', '0.15')):
            self.assertIn(f'char g_botBrain{name}CVarDefault[] = "{default}"', self.adapter)
        self.assertIn('CVAR_REGISTER(&cv_bot_brain_beside_cost);', self.adapter)


if __name__ == '__main__':
    unittest.main()
