"""What the adapter does with a throw that a learned bot has begun when bot_brain is changed: compiles the piece that the
game asks in every frame with a small game around it."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import run_probe  # noqa: E402
from test_zbot_build import function  # noqa: E402

GAME_SIDE = ROOT / 'src/cstrike/regamedll'

PROBE = r'''
#include <array>
#include <cstddef>
#include <cstdio>

constexpr int BotBrainOff = 0, BotBrainPassThrough = 1, BotBrainLearned = 2;
struct CBot {
    int entindex() const { return 1; }
    bool IsAlive() const { return alive; }
    bool alive = true;
};
struct CCSBot : CBot {};
struct BrainSlot { const int *brain = nullptr; int mode = BotBrainLearned; };
const int g_brain = 0;
std::array<BrainSlot, 33> g_slots;
const int *g_world = &g_brain;
int g_mode = BotBrainLearned;
int g_dropped = 0;
int BrainMode() { return g_mode; }
void BotBrainNav_Frame() {}
void BotBrainGrenades_Frame() {}
void BotBrainGrenades_Drop(CCSBot *) { g_dropped++; }

@PIECE@

void Row(const char *name, int mode, bool alive) {
    CCSBot bot;
    bot.alive = alive;
    g_mode = mode;
    g_dropped = 0;
    const bool rate = BotBrain_SetsCommandRate(&bot);
    std::printf("%s %d %d\n", name, rate, g_dropped);
}

int main() {
    g_slots[1].brain = &g_brain;
    Row("learned", BotBrainLearned, true);
    Row("learned-dead", BotBrainLearned, false);
    Row("off", BotBrainOff, true);
    Row("off-dead", BotBrainOff, false);
    Row("pass-through", BotBrainPassThrough, true);
}
'''


class BotModeChangeTests(unittest.TestCase):
    def test_a_begun_throw_is_dropped(self):
        adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
        piece = function(adapter, 'bool BotBrain_SetsCommandRate(CBot *bot) {')
        rows = {name: values for name, *values in map(
            str.split, run_probe(self, PROBE.replace('@PIECE@', piece)).splitlines())}
        # Whether the bot sends commands as a player does, and how often its throw was given up.
        self.assertEqual(rows, {'learned': ['1', '0'], 'learned-dead': ['0', '0'], 'off': ['0', '1'],
                                'off-dead': ['0', '1'], 'pass-through': ['0', '1']})


if __name__ == '__main__':
    unittest.main()
