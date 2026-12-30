"""Who moves a learned bot while it throws a grenade: compiles the adapter's piece that carries out what the rules for
throws say, with the rules around it written down."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import run_probe, without_comments, words  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'
EXECUTE = 'void BotBrain_ExecuteCommand(CBot *bot, usercmd_t &cmd, byte &msec) {'
MOVE = 'uint32_t MoveForThrow('

PROBE = r'''
#include <cstdint>
#include <cstdio>

enum : uint32_t { BB_PART_MOVE = 2 };
enum class BotMover { Policy, Edge, WalkOn, Unstick, Throw };
enum class BotBrainGrenadeFeet { Own, Stand, Run };
struct BrainSlot {};
struct entvars_t { float maxspeed = 250.0f; };
struct CCSBot { entvars_t vars; entvars_t *pev = &vars; };
struct usercmd_t { float forwardmove = 100.0f; float sidemove = 50.0f; };

BotBrainGrenadeFeet g_feet;
bool g_pit;
BotBrainGrenadeFeet BotBrainGrenades_Feet(CCSBot *, float &yaw) { yaw = 30.0f; return g_feet; }
// The way and the speed, as they are.
void MoveToward(float yaw, float speed, usercmd_t &cmd) { cmd.forwardmove = speed; cmd.sidemove = yaw; }
uint32_t StepAroundTeammates(CCSBot *, usercmd_t &cmd) { cmd.sidemove += 1.0f; return 0; }
uint32_t KeepOffEdge(const BrainSlot &, CCSBot *, const usercmd_t &, usercmd_t &cmd) {
    if (!g_pit) {
        return 0;
    }

    cmd.forwardmove = -250.0f;
    return BB_PART_MOVE;
}

@MOVE@

void Row(const char *name, BotBrainGrenadeFeet feet, BotMover mover, bool pit = false) {
    static const char *const Movers[] = { "policy", "edge", "walk-on", "unstick", "throw" };
    CCSBot bot;
    usercmd_t cmd;
    g_feet = feet;
    g_pit = pit;
    const uint32_t parts = MoveForThrow(BrainSlot(), &bot, usercmd_t(), cmd, mover);
    std::printf("%s %s %.0f %.0f %u\n", name, Movers[static_cast<int>(mover)], cmd.forwardmove, cmd.sidemove, parts);
}

int main() {
    Row("own", BotBrainGrenadeFeet::Own, BotMover::Policy);
    Row("stand", BotBrainGrenadeFeet::Stand, BotMover::Policy);
    Row("run", BotBrainGrenadeFeet::Run, BotMover::Policy);
    Row("stuck", BotBrainGrenadeFeet::Run, BotMover::Unstick);
    Row("at-a-pit", BotBrainGrenadeFeet::Run, BotMover::Edge);
    Row("into-a-pit", BotBrainGrenadeFeet::Run, BotMover::Policy, true);
}
'''


class BotThrowFeetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')

    def test_who_moves_a_bot_that_throws(self):
        output = run_probe(self, PROBE.replace('@MOVE@', function(self.adapter, MOVE)))
        # The mover, the keys forward and aside, and the parts of the command replaced.
        self.assertEqual(output.splitlines(), [
            'own policy 100 50 0',
            'stand throw 0 0 2',
            'run throw 250 31 2',
            'stuck unstick 100 50 0',
            'at-a-pit edge 100 50 0',
            # As at any pit, no key then waits for another to be let go.
            'into-a-pit edge -250 31 2'])

    def test_only_a_bot_left_to_its_policy_sets_out_by_its_keys(self):
        execute = words(without_comments(function(self.adapter, EXECUTE)))
        self.assertIn('const bool wantsToMove = policyLeads && (policyForward != 0.0f || policySide != 0.0f);', execute)
        self.assertIn('if (policyLeads && !steered && !climbs) { overruled |= MoveForThrow(', execute)


if __name__ == '__main__':
    unittest.main()
