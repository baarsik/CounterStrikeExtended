"""When the game tells a bbot that somebody hurt it, and when a bbot that is held forgets its last life.

Compiles these pieces of the adapter with players and a library that write down what they are told, and reads in
ReGameDLL's sources, as the build patches them, what they go by."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import SUBMODULE, body, patched_sources, run_probe, words  # noqa: E402
from test_zbot_build import function  # noqa: E402

ADAPTER = ROOT / 'src/cstrike/regamedll/bot_brain_adapter.cpp'

GAME = r'''
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

enum { UNASSIGNED, TERRORIST, CT };
enum { BotBrainOff, BotBrainPassThrough, BotBrainLearned };
enum {
    EVENT_PLAYER_DIED,
    EVENT_PLAYER_TOOK_DAMAGE,
    EVENT_PLAYER_SPAWNED,
    EVENT_ROUND_START,
    EVENT_TERRORISTS_WIN,
    EVENT_CTS_WIN,
    EVENT_BOMB_EXPLODED,
};

struct edict_t {};
struct entvars_t { edict_t *dmg_inflictor = nullptr; };

struct CBaseEntity {
    virtual ~CBaseEntity() = default;
    virtual bool IsPlayer() const { return false; }
    edict_t *edict() { return &own; }

    edict_t own;
    entvars_t vars;
    entvars_t *pev = &vars;
};

struct CBasePlayer : CBaseEntity {
    bool IsPlayer() const override { return true; }
    bool IsBot() const { return bot; }
    bool IsAlive() const { return alive; }
    int entindex() const { return index; }

    int index = 0;
    int m_iTeam = UNASSIGNED;
    int m_lastDamageAmount = 20;
    bool bot = false;
    bool alive = true;
};

struct CBot : CBasePlayer {
    unsigned int GetID() const { return id; }

    unsigned int id = 0;
};

struct bb_bot { int hurtBy = 0; int hurts = 0; int forgotten = 0; };
struct BrainSlot { bb_bot *brain = nullptr; unsigned int botId = 0; int mode = BotBrainOff; };
struct Globals { int maxClients = 0; } g_globals;

std::array<BrainSlot, 33> g_slots;
Globals *gpGlobals = &g_globals;
void *g_recorder = nullptr;
void *g_world = nullptr;
float g_liveSince = -1.0f;
int g_failures = 0;

void bb_bot_hurt(bb_bot *bot, int entity) { bot->hurtBy = entity; bot->hurts++; }
void bb_bot_forget(bb_bot *bot) { bot->forgotten++; }
void BotBrainNav_NewRound(void *) {}
void BotBrainNav_Died(CBasePlayer *) {}
void BotBrainGrenades_OnEvent(int, CBaseEntity *, CBaseEntity *) {}
void KeepSkill(CBot *) {}
void Reward(CBasePlayer *, float) {}
CBasePlayer *UTIL_PlayerByIndex(int) { return nullptr; }
bool UTIL_IsValidPlayer(CBasePlayer *) { return false; }

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::printf("test:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)
'''

HELD = r'''
bool g_held = true;
int g_stood = 0;

bool HeldBySettings() { return g_held; }
void StandStill(BrainSlot &, CBot *, int &) { g_stood++; }

void Command(CBot *bot, BrainSlot &slot) {
    bb_bot *brain = slot.brain;
    int cmd = 0;
    @HELD@
}
'''

TESTS = r'''
constexpr int VictimIndex = 3;
constexpr int AttackerIndex = 7;

// A bbot and an enemy, a person, who shoots it: the attacker is the inflictor.
struct Scene {
    Scene() {
        victim.index = VictimIndex;
        victim.m_iTeam = CT;
        victim.bot = true;
        victim.id = 41;
        attacker.index = AttackerIndex;
        attacker.m_iTeam = TERRORIST;
        victim.pev->dmg_inflictor = attacker.edict();
        slot = BrainSlot { &brain, victim.id, BotBrainLearned };
    }

    // How often the library is told of the attacker for this event.
    int Told(int event = EVENT_PLAYER_TOOK_DAMAGE) {
        brain = bb_bot {};
        BotBrain_OnEvent(event, &victim, other);
        CHECK(brain.hurts == 0 || brain.hurtBy == AttackerIndex);
        return brain.hurts;
    }

    CBot victim;
    CBasePlayer attacker;
    CBaseEntity *other = &attacker;
    bb_bot brain;
    BrainSlot &slot = g_slots[VictimIndex];
};

int main() {
    // With and without a recorder.
    Scene shot;
    CHECK(shot.Told() == 1);
    int recorder = 0;
    g_recorder = &recorder;
    CHECK(shot.Told() == 1);
    g_recorder = nullptr;
    CHECK(shot.Told(EVENT_PLAYER_DIED) == 0);
    CHECK(shot.Told(EVENT_BOMB_EXPLODED) == 0);

    // The event names who threw the grenade or planted the bomb; the inflictor is the thing.
    Scene blast;
    CBaseEntity grenade;
    blast.victim.pev->dmg_inflictor = grenade.edict();
    CHECK(blast.Told() == 0);

    // Nobody, what is no player, itself and a teammate.
    Scene fall;
    fall.other = nullptr;
    CHECK(fall.Told() == 0);
    fall.other = &grenade;
    fall.victim.pev->dmg_inflictor = grenade.edict();
    CHECK(fall.Told() == 0);
    fall.other = &fall.victim;
    fall.victim.pev->dmg_inflictor = fall.victim.edict();
    CHECK(fall.Told() == 0);
    Scene mate;
    mate.attacker.m_iTeam = CT;
    CHECK(mate.Told() == 0);

    // The dead, on either side.
    Scene dead;
    dead.victim.alive = false;
    CHECK(dead.Told() == 0);
    dead.victim.alive = true;
    dead.attacker.alive = false;
    CHECK(dead.Told() == 0);

    // A person, a ZBot, and a bot whose slot still has the brain of the one before it.
    Scene person;
    person.victim.bot = false;
    CHECK(person.Told() == 0);
    Scene zbot;
    zbot.slot.mode = BotBrainOff;
    CHECK(zbot.Told() == 0);
    Scene newcomer;
    newcomer.victim.id++;
    CHECK(newcomer.Told() == 0);

    // A bbot that is held stands still, and one that is dead forgets its life.
    Scene held;
    held.brain = bb_bot {};
    Command(&held.victim, held.slot);
    CHECK(g_stood == 1 && held.brain.forgotten == 0);
    held.victim.alive = false;
    Command(&held.victim, held.slot);
    CHECK(g_stood == 2 && held.brain.forgotten == 1);
    g_held = false;
    Command(&held.victim, held.slot);
    CHECK(g_stood == 2 && held.brain.forgotten == 1);
    return g_failures == 0 ? 0 : 1;
}
'''


class BbotHurtTests(unittest.TestCase):
    def test_who_is_told_of_whom(self):
        source = ADAPTER.read_text(encoding='utf-8')
        begin = source.index('CBasePlayer *PlayerOf(')
        players = source[begin:source.index('// Credits reward to the decision', begin)]
        command = function(source, 'void BotBrain_ExecuteCommand(')
        held = HELD.replace('@HELD@', function(command, 'if (HeldBySettings())'))
        run_probe(self, GAME + players + function(source, 'void BotBrain_OnEvent(') + held + '\n#line 1 "test"\n' + TESTS)


@unittest.skipUnless((SUBMODULE / 'regamedll').is_dir(), 'needs the ReGameDLL submodule')
class PatchedGameTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources = patched_sources()

    def test_the_inflictor_is_known_when_the_bots_are_told(self):
        monster = body(self.sources['dlls/basemonster.cpp'], 'BOOL CBaseMonster::TakeDamage(')
        self.assertIn('pev->dmg_inflictor = ENT(pevInflictor);', monster)
        player = words(self.sources['dlls/player.cpp'])
        told = 'TheBots->OnEvent(EVENT_PLAYER_TOOK_DAMAGE, this, pAttack);'
        taken = 'bTookDamage = CBaseMonster::TakeDamage(pevInflictor, pevAttacker, int(flDamage), bitsDamageType);'
        self.assertEqual(player.count(told), 2)
        self.assertEqual(player.count(taken + ' if (bTookDamage) { if (TheBots) { ' + told), 2)

    def test_a_grenade_and_the_bomb_are_their_own_inflictors(self):
        grenade = words(self.sources['dlls/ggrenade.cpp'])
        self.assertEqual(grenade.count('RadiusDamage('), grenade.count('RadiusDamage(pev, pevOwner,'))
        self.assertGreaterEqual(grenade.count('RadiusDamage(pev, pevOwner,'), 2)


if __name__ == '__main__':
    unittest.main()
