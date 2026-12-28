"""A silent bot (bbot) says nothing a player hears or sees, and ignores a person's radio.

Reads ReGameDLL's sources as the build patches them."""
import io
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_zbot_build import function  # noqa: E402

SUBMODULE = ROOT / 'src/external/regamedll'
PATCH = ROOT / 'src/cstrike/regamedll/cse.patch'
FOLDERS = ('regamedll/dlls', 'regamedll/game_shared')

RADIO = 'void EXT_FUNC CBasePlayer::__API_HOOK(Radio)('
START_VOICE = 'void CCSBot::StartVoiceFeedback('
END_VOICE = 'void CCSBot::EndVoiceFeedback('


def without_comments(source):
    return re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.DOTALL)


def words(source):
    """The code with single spaces, so that line breaks do not matter."""
    return ' '.join(source.split())


def body(source, signature):
    return words(function(source, signature).split('{', 1)[1])


def patched_sources():
    """ReGameDLL's sources as the build patches them, without comments, by their names under regamedll/."""
    archive = subprocess.run(['git', '-C', str(SUBMODULE), 'archive', 'HEAD', *FOLDERS],
                             capture_output=True, check=True).stdout
    sources = {}
    with tempfile.TemporaryDirectory(prefix='cse-patched-game-') as directory:
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            tar.extractall(directory)
        included = ['--include=' + folder + '/*' for folder in FOLDERS]
        subprocess.run(['git', 'apply', '--ignore-space-change', '--whitespace=nowarn', *included, str(PATCH)],
                       cwd=directory, capture_output=True, check=True)
        for path in Path(directory).rglob('*'):
            if path.suffix in ('.cpp', '.h'):
                name = path.relative_to(Path(directory) / 'regamedll').as_posix()
                sources[name] = without_comments(path.read_text(encoding='latin-1'))
    return sources


def run_probe(test, *sources, include=ROOT):
    """Compiles C++ sources, given as text or as paths, and runs them; the test fails with what they print. Returns
    their output."""
    def run(*arguments):
        result = subprocess.run(arguments, text=True, capture_output=True)
        test.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    # Windows may keep a program for a moment after it ran.
    with tempfile.TemporaryDirectory(prefix='cse-bot-probe-', ignore_cleanup_errors=True) as directory:
        path = Path(directory)
        files = []
        for index, source in enumerate(sources):
            if isinstance(source, str):
                file = path / f'probe{index}.cpp'
                file.write_text(source, encoding='utf-8')
            else:
                file = source
            files.append(str(file))
        if sys.platform == 'win32':
            executable = path / 'probe.exe'
            run('cl', '/nologo', '/EHsc', '/std:c++17', '/I' + str(include), *files, '/Fe:' + str(executable),
                '/Fo:' + str(path) + '\\')
        else:
            executable = path / 'probe'
            run('c++', '-std=c++17', '-I', str(include), *files, '-o', str(executable))
        return run(str(executable))


# The players of a team as "Go go go" finds them, in their order: a person or ZBot (p), one that is dead (d) or has not
# joined yet (n), and a silent bot, alive (b) or dead (x).
GO_GO_GO = r'''
#define REGAMEDLL_FIXES

#include <cstdio>
#include <cstring>
#include <initializer_list>

enum { UNASSIGNED, TERRORIST, CT, SPECTATOR };
enum { JOINED, PICKINGTEAM };

struct CBasePlayer {
    void Radio(const char *) { spoke++; }
    bool IsAlive() const { return std::strchr("dx", kind) == nullptr; }
    void ResetMaxSpeed() { free++; }
    void SyncRoundTimer() {}

    char kind = 'n';
    int m_iTeam = UNASSIGNED;
    int m_iJoiningState = PICKINGTEAM;
    bool m_bCanShoot = false;
    int spoke = 0;
    int free = 0;
};

struct Globals {
    int maxClients;
};

Globals g_globals;
Globals *gpGlobals = &g_globals;
CBasePlayer *g_players;

CBasePlayer *UTIL_PlayerByIndex(int index) { return &g_players[index]; }
bool UTIL_IsValidPlayer(const CBasePlayer *player) { return player != nullptr; }
bool BotBrain_Silent(const CBasePlayer *player) { return std::strchr("bx", player->kind) != nullptr; }

void RoundBegins() {
    const char *CT_sentence = "";
    const char *T_sentence = "";
    LOOP
}

int main() {
    const char *const Teams[] = { TEAMS };
    for (const char *terrorists : Teams) {
        for (const char *others : Teams) {
            CBasePlayer players[33];
            int count = 0;
            for (const int team : { TERRORIST, CT }) {
                for (const char *kind = team == TERRORIST ? terrorists : others; *kind != 0; kind++) {
                    CBasePlayer &player = players[++count];
                    player.kind = *kind;
                    player.m_iTeam = team;
                    player.m_iJoiningState = *kind == 'n' ? PICKINGTEAM : JOINED;
                }
            }

            g_players = players;
            g_globals.maxClients = count;
            RoundBegins();
            std::printf("%s,%s,", terrorists, others);
            for (int index = 1; index <= count; index++) {
                std::printf("%d", players[index].spoke);
                if (players[index].free != (players[index].kind == 'n' ? 0 : 1)) {
                    return 1;
                }
            }

            std::printf("\n");
        }
    }

    return 0;
}
'''


@unittest.skipUnless((SUBMODULE / 'regamedll').is_dir(), 'needs the ReGameDLL submodule')
class BbotSilenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources = patched_sources()

    def lines_with(self, pattern, folders=''):
        """(file, line) of every line that matches, in files whose names begin with one of the folders."""
        return [(name, line.strip()) for name, source in sorted(self.sources.items()) if name.startswith(folders)
                for line in source.splitlines() if re.search(pattern, line)]

    def test_silent_bots_leave_radio_and_voice_first_thing(self):
        for name, signature in (('dlls/player.cpp', RADIO), ('dlls/bot/cs_bot_radio.cpp', START_VOICE),
                                ('dlls/bot/cs_bot_radio.cpp', END_VOICE)):
            with self.subTest(signature=signature):
                self.assertRegex(body(self.sources[name], signature),
                                 r'^if \(BotBrain_Silent\(this\)\) \{ return; \}')

    def test_bots_have_no_other_way_to_speak(self):
        bots = ('dlls/bot/', 'game_shared/bot/')
        radio = self.sources['dlls/bot/cs_bot_radio.cpp']
        voice = function(radio, START_VOICE) + function(radio, END_VOICE)
        self.assertEqual(voice.count('gmsgBotVoice'), 2)
        self.assertEqual(len(self.lines_with('gmsgBotVoice', bots)), 2)
        self.assertEqual(self.lines_with('gmsgSendAudio', bots), [])
        # The text of a radio message and the icon over the head.
        for word in ('HUD_PRINTRADIO', 'g_sModelIndexRadio'):
            with self.subTest(word=word):
                used = [line for name, line in self.lines_with(word) if name == 'dlls/player.cpp']
                self.assertTrue(used)
                self.assertEqual(function(self.sources['dlls/player.cpp'], RADIO).count(word), len(used))
                self.assertEqual(self.lines_with(word, bots), [])
        # Text chat. The mesh editor writes to the person who edits.
        self.assertEqual(self.lines_with(r'ClientCommand\(\s*"say|Host_Say|gmsgSayText|HUD_PRINTTALK', bots), [])
        self.assertEqual({name for name, _ in self.lines_with(r'UTIL_SayText', bots)}, {'game_shared/bot/nav_area.cpp'})

    def test_only_the_radio_and_the_game_itself_send_audio(self):
        senders = [name for name, line in self.lines_with(r'MESSAGE_BEGIN\(.*gmsgSendAudio')]
        self.assertEqual(senders, ['dlls/multiplay_gamerules.cpp', 'dlls/player.cpp'])
        self.assertIn('gmsgSendAudio', function(self.sources['dlls/player.cpp'], RADIO))
        self.assertIn('gmsgSendAudio', function(self.sources['dlls/multiplay_gamerules.cpp'], 'void Broadcast('))

    def test_silent_bots_store_no_radio_command(self):
        event = body(self.sources['dlls/bot/cs_bot_event.cpp'], 'void CCSBot::OnEvent(')
        branch = re.search(r'if \(([^{]*EVENT_START_RADIO_1[^{]*)\) \{', event)
        self.assertIsNotNone(branch)
        self.assertIn('!BotBrain_Silent(this) &&', branch.group(1))
        stored = [line for _, line in self.lines_with(r'm_lastRadioCommand\s*=[^=]') if 'EVENT_INVALID' not in line]
        self.assertEqual(stored, ['m_lastRadioCommand = event;'])
        self.assertGreater(event.index('m_lastRadioCommand = event;'), branch.end())

    def test_round_restart_ends_speech_before_the_type_changes(self):
        restart = body(self.sources['dlls/bot/cs_bot_manager.cpp'], 'void CCSBotManager::RestartRound()')
        # A person is no CCSBot.
        self.assertRegex(restart, r'for \(int i = 1; i <= gpGlobals->maxClients; i\+\+\) \{ '
                                  r'CBasePlayer \*pPlayer = UTIL_PlayerByIndex\(i\); '
                                  r'if \(UTIL_IsValidPlayer\(pPlayer\) && pPlayer->IsBot\(\)\) \{ '
                                  r'static_cast<CCSBot \*>\(pPlayer\)->EndVoiceFeedback\(NO_FORCE\); \} \}')
        self.assertLess(restart.index('EndVoiceFeedback(NO_FORCE)'), restart.index('BotBrain_RoundRestart()'))
        self.assertLess(restart.index('BotBrain_RoundRestart()'), restart.index('BotBrain_KickBots()'))

    def test_bot_chatter_does_not_cut_what_silent_bots_tell_each_other(self):
        verbosity = body(self.sources['dlls/bot/cs_bot_chatter.h'], 'BotChatterInterface::GetVerbosity() const')
        self.assertRegex(verbosity, r'^if \(BotBrain_Silent\(m_me\)\) \{ return NORMAL; \}')
        # Nothing else asks the setting.
        uses = [name for name, _ in self.lines_with(r'\bcv_bot_chatter\b(?!;| +=)')]
        self.assertEqual(uses, ['dlls/bot/cs_bot_chatter.h', 'dlls/bot/cs_bot_init.cpp'])

    def test_go_go_go_is_said_through_somebody_who_speaks(self):
        # Who says it, by place in the team; None: nobody, as far as the players hear it.
        expected = {
            # Without silent bots the game's own choice, though a dead person's radio stays silent.
            'p': 0, 'pp': 0, 'dp': 0, 'np': 1, 'ddp': 0, 'n': None,
            # With them the first that speaks, and after a silent one the first that lives.
            'b': None, 'bb': None, 'bp': 1, 'pb': 0, 'bbp': 2, 'bdp': 2, 'xdp': 2, 'bdd': None, 'xp': 1,
            'bnp': 2, 'dbp': 0, 'bdbp': 3,
        }
        loop = function(self.sources['dlls/multiplay_gamerules.cpp'],
                        'void EXT_FUNC CHalfLifeMultiplay::OnRoundFreezeEnd()')
        loop = loop[loop.index('bool bCTPlayed = false;'):loop.index('if (TheBots)')]
        loop = re.sub(r'if \(TheCareerTasks\)\s*\{[^}]*\}', '', loop)
        teams = ', '.join('"' + team + '"' for team in expected)
        output = run_probe(self, GO_GO_GO.replace('LOOP', loop).replace('TEAMS', teams))
        rows = [line.split(',') for line in output.splitlines()]
        self.assertEqual(len(rows), len(expected) ** 2)
        for terrorists, others, spoke in rows:
            with self.subTest(terrorists=terrorists, others=others):
                wanted = ['0'] * (len(terrorists) + len(others))
                for start, team in ((0, terrorists), (len(terrorists), others)):
                    if expected[team] is not None:
                        wanted[start + expected[team]] = '1'
                self.assertEqual(spoke, ''.join(wanted))

    def test_the_tutor_does_not_explain_what_nobody_heard(self):
        event = body(self.sources['game_shared/bot/bot_manager.cpp'], 'void CBotManager::__API_HOOK(OnEvent)(')
        self.assertRegex(event, r'const bool unheard = event > EVENT_START_RADIO_1 && event < EVENT_END_RADIO '
                                r'&& BotBrain_Silent\(static_cast<CBasePlayer \*>\(pEntity\)\);')
        self.assertIn('if (TheTutor && !unheard) { TheTutor->OnEvent(event, pEntity, pOther); }', event)


if __name__ == '__main__':
    unittest.main()
