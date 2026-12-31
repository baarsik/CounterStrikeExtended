"""Whom the adapter keeps a learned bot from hurting: compiles its rule for teammates in the way of an attack with a
small game around it."""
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
    'bool MateInLineOfFire(CCSBot *bot, Attack attack, const Vector &view) {',
    'bool HoldsGun(CCSBot *bot) {',
    'int WithoutShotsAtMates(BrainSlot &slot, CCSBot *bot, const Vector &view, int buttons) {')

PROBE = r'''
#include <array>
#include <cstddef>
#include <cstdio>

#include "botbrain/botbrain.h"
#include "@FIRE@"

using namespace cse::botbrain_fire;
constexpr int MAX_CLIENTS = 32, IN_ATTACK = 1, IN_ATTACK2 = 2048, TERRORIST = 1, CT = 2;
constexpr int WEAPON_C4 = 6, Knife = 29, Rifle = 28, Grenade = 4;
struct Vector { float x = 0.0f, y = 0.0f, z = 0.0f; };
Vector operator+(const Vector &a, const Vector &b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
bb_vec3 ToVec3(const Vector &vector) { return { vector.x, vector.y, vector.z }; }
struct entvars_t { Vector origin, mins { -16, -16, -36 }, maxs { 16, 16, 36 }, punchangle; };
struct CBasePlayer {
    bool IsAlive() const { return true; }
    entvars_t vars;
    entvars_t *pev = &vars;
    int m_iTeam = CT;
};
struct CBasePlayerWeapon { int m_iId = Rifle; };
struct CBot { enum { BOT_TEAMMATE, BOT_ENEMY }; };
struct CCSBot : CBasePlayer {
    int BotRelationship(CBasePlayer *player) const {
        return player->m_iTeam == m_iTeam ? CBot::BOT_TEAMMATE : CBot::BOT_ENEMY;
    }
    const CBasePlayerWeapon *GetActiveWeapon() const { return &weapon; }
    bool IsUsingKnife() const { return weapon.m_iId == Knife; }
    bool IsUsingGrenade() const { return weapon.m_iId == Grenade; }
    Vector GetGunPosition() const { return { 0.0f, 0.0f, 17.0f }; }
    CBasePlayerWeapon weapon;
};
struct Rules { bool IsFreeForAll() const { return all; } bool all = false; } g_rules;
Rules *CSGameRules() { return &g_rules; }
struct Globals { float time = 100.0f; int maxClients = 3; } g_globals;
Globals *gpGlobals = &g_globals;
CBasePlayer *g_players[3];
CBasePlayer *UTIL_PlayerByIndex(int index) { return g_players[index - 1]; }
bool UTIL_IsValidPlayer(CBasePlayer *player) { return player != nullptr; }
void UTIL_MakeVectorsPrivate(const Vector &, Vector &forward, Vector *, Vector *) { forward = { 1.0f, 0.0f, 0.0f }; }
struct BrainSlot { MateGuard mateGuard; };

@PIECES@

// The buttons left of both attacks with a teammate this far ahead, for one press and for one that began before he came.
void Row(const char *name, int weapon, float mateAt, float enemyAt = 0.0f, bool all = false) {
    CCSBot bot;
    bot.weapon.m_iId = weapon;
    CBasePlayer mate, enemy;
    mate.vars.origin.x = mateAt;
    enemy.vars.origin.x = enemyAt;
    enemy.m_iTeam = TERRORIST;
    g_rules.all = all;
    g_players[0] = &bot;
    g_players[1] = &mate;
    g_players[2] = enemyAt > 0.0f ? &enemy : nullptr;
    constexpr int Both = IN_ATTACK | IN_ATTACK2;
    BrainSlot fresh, runs;
    const int first = WithoutShotsAtMates(fresh, &bot, Vector(), Both);
    mate.vars.origin.y = 500.0f;
    WithoutShotsAtMates(runs, &bot, Vector(), Both);
    mate.vars.origin.y = 0.0f;
    g_globals.time += 0.01f;
    const int second = WithoutShotsAtMates(runs, &bot, Vector(), Both);
    std::printf("%s %d %d %d\n", name, (first & IN_ATTACK) != 0, (second & IN_ATTACK) != 0,
        (first & second & IN_ATTACK2) != 0);
}

int main() {
    Row("gun", Rifle, 60.0f);
    Row("gun-far", Rifle, 1000.0f);
    Row("knife", Knife, 60.0f);
    Row("knife-out-of-reach", Knife, 150.0f);
    Row("knife-enemy-first", Knife, 80.0f, 45.0f);
    Row("knife-free-for-all", Knife, 60.0f, 0.0f, true);
    Row("grenade", Grenade, 60.0f);
    Row("bomb", WEAPON_C4, 60.0f);
}
'''


class BotMatesTests(unittest.TestCase):
    def test_attacks_at_teammates(self):
        adapter = (GAME_SIDE / 'bot_brain_adapter.cpp').read_text(encoding='utf-8')
        pieces = '\n'.join(function(adapter, signature) for signature in PIECES)
        source = PROBE.replace('@PIECES@', pieces).replace('@FIRE@', (GAME_SIDE / 'bot_brain_fire.h').as_posix())
        output = run_probe(self, source, GAME_SIDE / 'bot_brain_fire.cpp', include=LIBRARY)
        rows = {name: values for name, *values in map(str.split, output.splitlines())}
        # A press that begins, one that runs as he comes, and the second button, which nobody holds back.
        free = ['1', '1', '1']
        self.assertEqual(rows, {
            # A burst goes on for a moment, a slash does not: it hits at once.
            'gun': ['0', '1', '1'], 'gun-far': free, 'knife': ['0', '0', '1'], 'knife-out-of-reach': free,
            'knife-enemy-first': free, 'knife-free-for-all': free, 'grenade': free, 'bomb': free})


if __name__ == '__main__':
    unittest.main()
