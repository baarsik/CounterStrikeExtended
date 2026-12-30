"""What ZBot does under a bbot with an enemy it has already and the bbot no longer notices.

Compiles pieces of ReGameDLL as the build patches it, a knife fight and what it does with a
grenade in hand, with a bot that writes down what it is told to do."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_bbot_silence import SUBMODULE, patched_sources  # noqa: E402
from test_zbot_build import function  # noqa: E402

# The condition on which ZBot throws away the grenade it holds as its safe time ends.
TOSS = re.compile(r'if \(IsEndOfSafeTime\(\) && IsUsingGrenade\(\).*?(?=\n\s*\{)', re.S)

PROBE = r'''
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

struct Vector {
    float x;
    Vector operator-(const Vector &other) const { return { x - other.x }; }
    bool IsLengthGreaterThan(float length) const { return std::fabs(x) > length; }
};
struct entvars_t { Vector origin; };
struct CBasePlayer { entvars_t *pev; };
struct { const Vector *GetNearestNavArea(const Vector *pos) { return pos; } } TheNavAreaGrid;
enum RouteType { FASTEST_ROUTE };
enum { NO_SPEED_CHANGE };
bool g_overlooked;
bool g_kept;
std::string g_told;

void Tell(const char *what, float where) {
    char text[64];
    std::snprintf(text, sizeof(text), "%s %g;", what, where);
    g_told += text;
}

struct Timer {
    bool IsElapsed() const { return true; }
    void Start(float) {}
} m_repathTimer;

struct CCSBot {
    enum { PROGRESSING, END_OF_PATH };
    enum TaskType { MOVE_TO_LAST_KNOWN_ENEMY_POSITION };
    float unseen;
    bool hasPath;
    Vector lastKnown { 200 };

    bool IsUsingKnife() const { return true; }
    bool IsUsingGrenade() const { return true; }
    bool IsPlayerFacingMe(CBasePlayer *) const { return false; }
    bool HasPath() const { return hasPath; }
    // Where the enemy was when the last path was set.
    Vector GetPathEndpoint() const { return { 200 }; }
    float GetTimeSinceLastSawEnemy() const { return unseen; }
    const Vector &GetLastKnownEnemyPosition() const { return lastKnown; }
    void StandUp() {}
    void Walk() {}
    void ForceRun(float) {}
    void Hurry(float) {}
    void DestroyPath() {}
    void FireWeaponAtEnemy() {}
    int UpdatePathMovement(int) { return PROGRESSING; }
    bool ComputePath(const Vector *, const Vector *goal, RouteType) { Tell("path", goal->x); return true; }
    void SetTask(TaskType, CBasePlayer *enemy) { Tell("lost", enemy->pev->origin.x); }
    void MoveTo(const Vector *pos) { Tell("move", pos->x); }
    void ThrowGrenade(const Vector *pos) { Tell("throw", pos->x); }

    bool m_isWaitingToTossGrenade = false;
    bool IsEndOfSafeTime() const { return true; }
    bool IsWellPastSafe() const { return false; }
    bool IsUsingHEGrenade() const { return false; }

    void Recognized(CBasePlayer *threat);
    void EndSafeTime();
};

bool BotBrain_Overlooks(CCSBot *, CBasePlayer *) { return g_overlooked; }
bool BotBrainGrenades_KeepsFromZBot(CCSBot *) { return g_kept; }

void KnifeFight(CCSBot *me, CBasePlayer *pEnemy) {
    bool m_crouchAndHold = false;
    (void)m_crouchAndHold;
    @KNIFE@
    Tell("on", 0);
}

void CCSBot::Recognized(CBasePlayer *threat) {
    @GRENADE@
}

// With a flash in hand.
void CCSBot::EndSafeTime() {
    @TOSS@
    {
        Tell("toss", 0);
    }
}

// overlooked, seconds unseen, whether it has a path, whether the grenade is out for a planned throw
int main(int, char **argv) {
    entvars_t place { { 500 } };
    CBasePlayer enemy { &place };
    g_overlooked = std::atoi(argv[2]) != 0;
    g_kept = std::atoi(argv[5]) != 0;
    CCSBot bot { static_cast<float>(std::atof(argv[3])), std::atoi(argv[4]) != 0 };
    if (std::strcmp(argv[1], "knife") == 0) {
        KnifeFight(&bot, &enemy);
    } else if (std::strcmp(argv[1], "toss") == 0) {
        bot.EndSafeTime();
    } else {
        bot.Recognized(&enemy);
    }

    std::puts(g_told.c_str());
}
'''


@unittest.skipUnless((SUBMODULE / 'regamedll').is_dir(), 'needs the ReGameDLL submodule')
class BbotSightTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix='cse-bbot-sight-')
        cls.addClassCleanup(cls.directory.cleanup)
        folder = Path(cls.directory.name)
        sources = patched_sources()
        attack = sources['dlls/bot/states/cs_bot_attack.cpp']
        update = sources['dlls/bot/cs_bot_update.cpp']
        fight = function(attack, 'void AttackState::OnUpdate(CCSBot *me)')
        threat = function(update, 'if (threat)')
        source = PROBE.replace('@KNIFE@', function(fight, 'if (me->IsUsingKnife())'))
        source = source.replace('@GRENADE@', function(threat, 'if (IsUsingGrenade())'))
        source = source.replace('@TOSS@', TOSS.search(update).group())
        (folder / 'probe.cpp').write_text(source)
        if sys.platform == 'win32':
            cls.probe = folder / 'probe.exe'
            command = ['cl', '/nologo', '/EHsc', '/std:c++17', str(folder / 'probe.cpp'), '/Fe:' + str(cls.probe),
                       '/Fo:' + str(folder / 'probe.obj')]
        else:
            cls.probe = folder / 'probe'
            command = ['c++', '-std=c++17', str(folder / 'probe.cpp'), '-o', str(cls.probe)]
        built = subprocess.run(command, text=True, capture_output=True)
        if built.returncode != 0:
            raise AssertionError(built.stdout + built.stderr)

    def told(self, piece, overlooked, unseen=0.0, path=True, kept=False):
        """What the bot is told, with the enemy at 500 and last seen, and the path's end, at 200."""
        arguments = [str(self.probe), piece, str(int(overlooked)), str(unseen), str(int(path)), str(int(kept))]
        return subprocess.run(arguments, text=True, capture_output=True, check=True).stdout.strip()

    def test_a_knife_follows_whom_the_bot_does_not_overlook(self):
        # ZBot, and a bbot without a reaction, never overlook: they go on for as long as ever.
        for unseen in (0.0, 0.4, 0.6, 30.0):
            for path in (False, True):
                with self.subTest(unseen=unseen, path=path):
                    self.assertEqual(self.told('knife', False, unseen, path), 'path 500;')

    def test_a_knife_does_not_follow_whom_the_bot_overlooks(self):
        for path in (False, True):
            with self.subTest(path=path):
                self.assertEqual(self.told('knife', True, 0.0, path), '')
                self.assertEqual(self.told('knife', True, 0.45, path), '')

    def test_a_knife_fight_ends_where_the_enemy_was_last_seen(self):
        for unseen in (0.55, 5.0):
            for path in (False, True):
                with self.subTest(unseen=unseen, path=path):
                    self.assertEqual(self.told('knife', True, unseen, path), 'lost 500;move 200;')

    def test_no_grenade_flies_at_whom_the_bot_overlooks(self):
        self.assertEqual(self.told('grenade', False), 'throw 500;')
        self.assertEqual(self.told('grenade', True), '')

    def test_zbot_leaves_the_grenade_of_a_planned_throw(self):
        self.assertEqual(self.told('grenade', False, kept=True), '')
        self.assertEqual(self.told('toss', False), 'toss 0;')
        self.assertEqual(self.told('toss', False, kept=True), '')


if __name__ == '__main__':
    unittest.main()
