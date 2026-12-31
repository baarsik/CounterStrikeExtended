"""Which learned bots the adapter frees from a door that carries them to and fro, those that play as their network
draws too: compiles its pieces that do so with a small game around them."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import run_probe  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'
LIBRARY = ROOT / 'src/botbrain/include'
PIECES = (
    'cse::botbrain_blocked::Moment MomentOf(const BrainSlot &slot, CBot *bot, const usercmd_t &cmd) {',
    'void PressMoveKeys(CBot *bot, const cse::botbrain_blocked::MoveKeys &keys, usercmd_t &cmd) {',
    'uint32_t FreeStuckBot(BrainSlot &slot, CCSBot *bot, usercmd_t &cmd, BotMover &mover) {',
    'uint32_t FreeCarriedBot(BrainSlot &slot, CCSBot *bot, usercmd_t &cmd, BotMover &mover) {',
    'uint32_t FreeBot(BrainSlot &slot, CCSBot *bot, const usercmd_t &zbot, usercmd_t &cmd, BotMover &mover) {')

PROBE = r'''
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>

#include "botbrain/botbrain.h"
#include "@BLOCKED@"

constexpr int FALSE = 0;
struct Vector { float x = 0.0f, y = 0.0f, z = 0.0f; };
bb_vec3 ToVec3(const Vector &vector) { return { vector.x, vector.y, vector.z }; }
struct entvars_t { Vector origin; float maxspeed = 221.0f; };
struct CBot {
    int IsOnLadder() const { return ladder; }

    entvars_t vars;
    entvars_t *pev = &vars;
    int ladder = 0;
};
struct CCSBot : CBot {
    bool IsAttacking() const { return attacks; }
    bool attacks = false;
};
struct usercmd_t { Vector viewangles; float forwardmove = 0.0f, sidemove = 0.0f; };
struct Rules { bool IsFreezePeriod() const { return freeze; } bool freeze = false; } g_rules;
Rules *CSGameRules() { return &g_rules; }
struct Globals { float time = 100.0f; } g_globals;
Globals *gpGlobals = &g_globals;
enum class BotMover { Policy, WalkOn, Unstick };
enum class StallRule { None, Blocked };
enum class StallReset { None, TookOver };
struct Stall {
    StallRule rule = StallRule::None;
    StallReset reset = StallReset::None;
    float since = 0.0f, limit = 0.0f, resetAt = 0.0f;
};
uint32_t bb_bot_decision_basis(const bb_bot *) { return 0; }
struct BrainSlot {
    bb_bot *brain = nullptr;
    Stall stall;
    cse::botbrain_blocked::BlockTest blockTest;
    cse::botbrain_blocked::BlockTest carryTest { cse::botbrain_blocked::Frees::Carried };
    bb_route_result routeResult {};
    bool blocked = false, zbotMoves = false, routeMoves = false, steers = false, throws = false, drawn = false;
};
BrainSlot *g_slot = nullptr;
bool RouteTakesMove(const BrainSlot &slot) { return slot.steers; }
bool PlaysAsDrawn(const BrainSlot &slot) { return slot.drawn; }
bool BotBrainGrenades_Throwing(CCSBot *) { return g_slot->throws; }

// The rule for blocked bots, which has its route move this one: along a way 8 degrees off its view.
bool g_led = false;
constexpr float WayYaw = 8.0f;
float g_way = WayYaw;
void MoveAlongWay(usercmd_t &cmd) {
    constexpr float RadiansPerDegree = 0.0174532925f;
    cmd.forwardmove = 221.0f * std::cos(g_way * RadiansPerDegree);
    cmd.sidemove = -221.0f * std::sin(g_way * RadiansPerDegree);
}

uint32_t FreeBlockedBot(BrainSlot &slot, CBot *, const usercmd_t &, usercmd_t &cmd, BotMover &mover) {
    if (!g_led) {
        return 0;
    }

    slot.zbotMoves = true;
    slot.routeMoves = true;
    MoveAlongWay(cmd);
    mover = BotMover::WalkOn;
    return BB_PART_MOVE;
}

@PIECES@

// Tells when a bot that is carried, or runs into a wall, first gets other keys within ten seconds, and how it goes on.
template <typename Change>
void Row(const char *name, Change change, bool carried = true) {
    constexpr float Step = 0.01f;
    constexpr float Period = 0.8f;
    constexpr float Range = 40.0f;
    BrainSlot slot;
    slot.routeResult.flags = BB_ROUTE_PATH;
    slot.routeResult.path_yaw = WayYaw;
    CCSBot bot;
    g_slot = &slot;
    g_led = false;
    g_rules.freeze = false;
    g_globals.time = 100.0f;
    change(slot, bot);
    float freed = -1.0f;
    bool sideways = false, unlike = false;
    for (float seconds = 0.0f; seconds < 10.0f; seconds += Step) {
        const float part = std::fmod(seconds, Period) / Period;
        bot.vars.origin.y = carried ? Range * (part < 0.5f ? 2.0f * part : 2.0f - 2.0f * part) : 0.0f;
        g_globals.time += Step;
        // Its way turns with where the door takes it, past its view too.
        g_way = WayYaw - 12.0f * bot.vars.origin.y / Range;
        usercmd_t cmd;
        cmd.forwardmove = 221.0f;
        // One that plays as its network draws is led to a bomb or a hostage before the rule looks at it.
        if (slot.drawn && g_led) {
            MoveAlongWay(cmd);
        }

        BotMover mover = BotMover::Policy;
        const uint32_t parts = FreeBot(slot, &bot, cmd, cmd, mover);
        if (mover == BotMover::Unstick) {
            freed = freed < 0.0f ? seconds : freed;
            sideways = sideways || std::fabs(cmd.forwardmove) < 1.0f;
            const float speed = std::hypot(cmd.forwardmove, cmd.sidemove);
            unlike = unlike || (parts & BB_PART_MOVE) == 0 || slot.zbotMoves || slot.routeMoves || speed > 221.1f;
        }
    }

    std::printf("%s %d %d %d\n", name, freed >= 0.0f && freed < 2.6f, sideways, unlike);
}

int main() {
    Row("carried", [](BrainSlot &, CCSBot &) {});
    Row("led-by-its-route", [](BrainSlot &, CCSBot &) { g_led = true; });
    Row("wall", [](BrainSlot &, CCSBot &) {}, false);
    Row("drawn", [](BrainSlot &slot, CCSBot &) { slot.drawn = true; });
    Row("drawn-led", [](BrainSlot &slot, CCSBot &) { slot.drawn = g_led = true; });
    Row("fights", [](BrainSlot &, CCSBot &bot) { bot.attacks = true; });
    Row("climbs", [](BrainSlot &, CCSBot &bot) { bot.ladder = 1; });
    Row("throws", [](BrainSlot &slot, CCSBot &) { slot.throws = true; });
    Row("route-steers", [](BrainSlot &slot, CCSBot &) { slot.steers = true; });
    Row("freeze", [](BrainSlot &, CCSBot &) { g_rules.freeze = true; });
}
'''


class BotCarriedTests(unittest.TestCase):
    def test_who_is_freed(self):
        adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
        pieces = '\n'.join(function(adapter, signature) for signature in PIECES)
        source = PROBE.replace('@PIECES@', pieces).replace('@BLOCKED@', (GAME_SIDE / 'bot_brain_blocked.h').as_posix())
        output = run_probe(self, source, GAME_SIDE / 'bot_brain_blocked.cpp', include=LIBRARY)
        rows = {name: values for name, *values in map(str.split, output.splitlines())}
        # Freed soon, also to a side, and nothing of the command is unlike what it should be.
        freed, left = ['1', '1', '0'], ['0', '0', '0']
        self.assertEqual(rows, {
            'carried': freed, 'led-by-its-route': freed, 'wall': left, 'drawn': freed, 'drawn-led': freed,
            'fights': left, 'climbs': left,
            'throws': left, 'route-steers': left, 'freeze': left})


if __name__ == '__main__':
    unittest.main()
