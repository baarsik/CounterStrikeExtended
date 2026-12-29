"""How long bots' commands last: a learned bot's together as long as the time they cover, ZBot's as the game says.
Compiles the piece of the adapter that sees to it with a small game around it, and reads ReGameDLL's sources as the
build patches them."""
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import SUBMODULE, body, patched_sources, run_probe, without_comments, words  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'
# What only reads a command's msec.
READS = ('static_cast<float>(msec)', 'ToBrainCommand(cmd, msec)', 'CommandRuns(brain, snapshot, cmd, msec)')
EXECUTE = 'void BotBrain_ExecuteCommand(CBot *bot, usercmd_t &cmd, byte &msec) {'

PROBE = r'''
#include <array>
#include <cmath>
#include <cstdio>

#include "bot_brain_clock.h"

using byte = unsigned char;
using cse::botbrain_clock::CarryMsec;

constexpr int BotBrainPassThrough = 1;
constexpr int BotBrainLearned = 2;
constexpr float MaxTravelSpeed = 2000.0f;
constexpr float TeleportMargin = 64.0f;
constexpr int FL_FROZEN = 1 << 12;

struct Vector {
    Vector operator-(const Vector &other) const { return { x - other.x }; }
    float Length() const { return std::fabs(x); }

    float x = 0.0f;
};
struct entvars_t { Vector origin; int flags = 0; };
struct CBot {
    bool IsAlive() const { return alive; }

    entvars_t vars;
    entvars_t *pev = &vars;
    bool alive = true;
};
struct Globals { float time = 100.0f; } g_globals;
Globals *gpGlobals = &g_globals;
struct bb_player_state { Vector view_angles; };
struct bb_route_result {};
struct BotBrainNavCommand {};
enum class BombRole { None };

struct BrainSlot {
    double msecCarry = 0.0;
    bool hasView = false;
    Vector view;
    bool hasPosition = false;
    Vector position;
    float positionTime = 0.0f;
    bool blocked = false, stalled = false, zbotMoves = false, hasGoal = false, waitsForTeam = false;
    bool led = false, leadMissed = false, ledInVain = false, routeMoves = false;
    float pathEndDistance = 0.0f, plantTime = 0.0f;
    int ledRegion = 0, helps = 0;
    int *route = nullptr;
    bb_route_result routeResult;
    BotBrainNavCommand lastCommand;
    BombRole bombRole = BombRole::None;
};

void ForgetView(BrainSlot &) {}
void ForgetErrand(BrainSlot &) {}
void bb_bot_forget(int) {}
void bb_route_set_destination(int *, void *) {}
Vector ToVec3(const Vector &vector) { return vector; }

@MOVED@

BrainSlot slot;
CBot g_bot;

// A command that comes seconds after the last, and the msec it runs with.
int Command(int mode, float seconds, bool given = true) {
    CBot *bot = &g_bot;
    std::array<bb_player_state, 1> players;
    constexpr int self = 0;
    constexpr int brain = 0;
    gpGlobals->time += seconds;
    byte msec = given ? static_cast<byte>(static_cast<int>(seconds * 1000)) : 0;
    @LEARNED@
    (void)players;
    return msec;
}

// Binary fractions, so that sums are exact: 15.625 ms.
constexpr float Step = 1.0f / 64.0f;

void Row(const char *name, int first, int second) {
    std::printf("%s %d %d\n", name, first, second);
}

// A learned bot with 0.625 ms to come: its next command gets one more.
void Begin() {
    slot = BrainSlot {};
    g_bot = CBot {};
    g_bot.pev = &g_bot.vars;
    slot.hasPosition = true;
    slot.positionTime = gpGlobals->time;
    Command(BotBrainLearned, Step);
}

int main() {
    Begin();
    int first = Command(BotBrainLearned, Step);
    Row("learned", first, Command(BotBrainLearned, Step));

    Begin();
    slot.msecCarry = 0.0;
    first = Command(BotBrainPassThrough, Step);
    Row("zbot", first, Command(BotBrainPassThrough, Step));
    std::printf("kept %d 0\n", slot.msecCarry != 0.0);

    Begin();
    g_bot.pev->origin.x = 1000.0f;
    first = Command(BotBrainLearned, Step);
    Row("teleport", first, Command(BotBrainLearned, Step));

    Begin();
    g_bot.alive = false;
    first = Command(BotBrainLearned, Step);
    g_bot.alive = true;
    Row("death", first, Command(BotBrainLearned, Step));

    Begin();
    g_bot.pev->flags = FL_FROZEN;
    // Less than a millisecond, which alone does not tell that the bot is frozen.
    first = Command(BotBrainLearned, 1.0f / 1024.0f, false);
    g_bot.pev->flags = 0;
    Row("frozen", first, Command(BotBrainLearned, Step));

    Begin();
    gpGlobals->time = 1.0f;
    first = Command(BotBrainLearned, Step);
    Row("new-map", first, Command(BotBrainLearned, Step));
}
'''


class BotClockTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
        cls.execute = function(cls.adapter, EXECUTE)

    def test_only_learned_bots_carry_what_is_lost(self):
        learned = 'const bool learned = mode == BotBrainLearned;'
        start = self.execute.index(learned)
        piece = learned + function(self.execute[start + len(learned):], '\n    if (learned) {')
        source = PROBE.replace('@MOVED@', function(self.adapter, 'bool WasMoved(')).replace('@LEARNED@', piece)
        output = run_probe(self, source, GAME_SIDE / 'bot_brain_clock.cpp', include=GAME_SIDE)
        rows = {name: (int(first), int(second)) for name, first, second in map(str.split, output.splitlines())}
        self.assertEqual(rows, {
            'learned': (16, 15), 'zbot': (15, 15), 'kept': (0, 0), 'teleport': (15, 16), 'death': (15, 15),
            'frozen': (0, 15), 'new-map': (15, 15)})

    def test_nothing_else_changes_the_time_of_a_command(self):
        self.assertEqual(self.adapter.count('CarryMsec('), 1)
        code = without_comments(self.execute).split('{', 1)[1]
        for read in READS:
            code = code.replace(read, '')
        writes = [words(part) for part in re.split('[;{}]', code) if re.search(r'\bmsec(Carry)?\b', part)]
        self.assertEqual(writes, [
            'slot.msecCarry = 0.0', 'slot.msecCarry = 0.0', 'msec = CarryMsec(elapsed, msec, slot.msecCarry)',
            'const byte zbotMsec = msec', 'ApplyBrainCommand(command, cmd, msec)', 'msec = zbotMsec'])

    def test_a_bot_held_by_the_settings_starts_again(self):
        self.assertIn('slot.msecCarry = 0.0;', function(self.adapter, 'void StandStill('))

    @unittest.skipUnless((SUBMODULE / 'regamedll').is_dir(), 'needs the ReGameDLL submodule')
    def test_the_game_counts_as_it_did(self):
        patched = patched_sources()['game_shared/bot/bot.cpp']
        original = (SUBMODULE / 'regamedll/game_shared/bot/bot.cpp').read_text(encoding='latin-1')
        throttled = 'byte CBot::ThrottledMsec() const'
        self.assertEqual(body(patched, throttled), body(without_comments(original), throttled))
        execute = body(patched, 'void CBot::ExecuteCommand()')
        self.assertEqual(execute.count('adjustedMSec = '), 2)
        self.assertIn('adjustedMSec = ThrottledMsec();', execute)


if __name__ == '__main__':
    unittest.main()
