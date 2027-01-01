"""Check the tool that plays games of bots and reports on them, with a fake server and made-up games."""
import _thread
from contextlib import contextmanager, redirect_stderr, redirect_stdout
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_measure as measure  # noqa: E402
from test_botbrain_detect import SPACING, play_bytes, play_rows  # noqa: E402

np = measure.np
FAKE_SERVER = Path(__file__).resolve().parent / 'fake_hlds.py'
FEATURES_SOURCE = Path(__file__).resolve().parents[2] / 'src' / 'botbrain' / 'features.cpp'
STAMP = 'L 12/25/2026 - 20:08:31: '
# What a server tells of bbots at each bot_difficulty.
SKILLS = ('reaction 0.3 settle 0.3 preaim-cut 0.75', 'reaction 0.17 settle 0.2 preaim-cut 0.5',
          'reaction 0.08 settle 0.14 preaim-cut 0.25', 'reaction 0 settle 0.1 preaim-cut 0')
REFUSED = 'bbot_skill_easy: reaction must be a number from 0 to 1, not "5"; the built-in values apply'
ROWS = {row.key: row for row in measure.ROWS}
# Limits that a busy machine keeps, and those for fake servers that never do what is waited for.
PATIENT_SECONDS = 20.0
BRIEF_SECONDS = 0.1
# Which limits a fake server of each such mode runs into.
HANGING_MODES = {'silent': ('START_SECONDS', 'STOP_SECONDS'), 'stall': ('STALL_SECONDS',),
                 'stubborn': ('STOP_SECONDS',)}

# As servers write it; the numbers are those of test_counts_of_a_written_example.
EXAMPLE = '''Server IP address 127.0.0.1:27300
L 12/25/2026 - 20:08:31: "Perry<1><BOT><>" entered the game
L 12/25/2026 - 20:08:31: "Perry<1><BOT><TERRORIST>" killed "Allen<2><BOT><CT>" with "glock18"
L 12/25/2026 - 20:08:31: World triggered "Game_Commencing" (CT "0") (T "0")
L 12/25/2026 - 20:08:31: World triggered "Round_End"
L 12/25/2026 - 20:08:33: World triggered "Round_Start"
bot_brain: map de_dust2 crc 451b6da9 ways 77 graph 673d9294
L 12/25/2026 - 20:08:36: "Opie<6><BOT><TERRORIST>" killed "Ulric<5><BOT><CT>" with "glock18"
L 12/25/2026 - 20:08:37: "Allen<2><BOT><CT>" killed "Will<4><BOT><TERRORIST>" with "usp"
L 12/25/2026 - 20:08:37: "Allen<2><BOT><CT>" killed "Ulric<5><BOT><CT>" with "usp"
L 12/25/2026 - 20:08:37: "Will<4><BOT><TERRORIST>" triggered "Dropped_The_Bomb"
L 12/25/2026 - 20:08:38: "Will<4><BOT><TERRORIST>" committed suicide with "worldspawn" (world)
bot_brain: stuck de_dust2 (285 -346 0) standing 5.0 s to (463 -38 0) stay 16 cause rule-late place way sent lead
bot_brain: stuck de_dust2 (100 -346 0) pushing 6.0 s to (463 -38 0) stay 17 cause pushes place way sent lead
bot_brain: unstuck de_dust2 (285 -346 0) stay 16 after 7.5 s how moved by policy at (289 -312 0)
bot_brain: unstuck de_dust2 (285 -346 0) stay 15 after 99.0 s how moved by policy at (289 -312 0)
"mp_timeleft" is "59:12"
L 12/25/2026 - 20:09:06: "Wyatt<8><BOT><TERRORIST>" triggered "Planted_The_Bomb"
L 12/25/2026 - 20:09:13: "Allen<2><BOT><CT>" triggered "Defused_The_Bomb"
L 12/25/2026 - 20:09:13: Team "CT" triggered "Bomb_Defused" (CT "1") (T "0")
L 12/25/2026 - 20:09:13: World triggered "Round_End"
bot_brain: round de_dust2 1 bots 10 lived 300.0 s game 53.6 s frames 3547 longest 0.049 s decisions 9600 throws 3
L 12/25/2026 - 20:09:15: World triggered "Round_Start"
L 12/25/2026 - 20:09:16: "Wyatt<8><BOT><TERRORIST>" triggered "Planted_The_Bomb"
L 12/25/2026 - 20:09:30: Team "TERRORIST" triggered "Target_Bombed" (CT "1") (T "1")
L 12/25/2026 - 20:09:32: World triggered "Round_Start"
L 12/25/2026 - 20:09:40: Team "CT" triggered "Target_Saved" (CT "2") (T "1")
L 12/25/2026 - 20:09:42: World triggered "Round_Start"
L 12/25/2026 - 20:09:43: "Allen<2><BOT><CT>" triggered "Touched_A_Hostage"
L 12/25/2026 - 20:09:43: "Allen<2><BOT><CT>" triggered "Touched_A_Hostage"
L 12/25/2026 - 20:09:43: "Allen<2><BOT><CT>" triggered "Rescued_A_Hostage"
L 12/25/2026 - 20:09:44: "Allen<2><BOT><CT>" say "World triggered "Round_Start""
L 12/25/2026 - 20:09:50: Team "TERRORIST" triggered "Hostages_Not_Rescued" (CT "2") (T "2")
L 12/25/2026 - 20:09:50: World triggered "Round_Draw" (CT "2") (T "2")
bot_brain: round de_dust2 2 bots 9 lived 100.0 s game 53.6 s frames 3547 longest 0.049 s decisions 3100 throws 3
'''

# The first bots of a real game with bot_difficulty 1 and bot_difficulty_t 0: a terrorist joins with the CTs' level.
JOINING = '''L 12/26/2026 - 05:59:29: "Shawn<1><BOT><>" joined team "TERRORIST"
bot_brain: map de_dust2 crc 451b6da9 ways 77 graph 6f8b1049
bot_brain: skill de_dust2 1 team t reaction 0.17 settle 0.2 preaim-cut 0.5
L 12/26/2026 - 05:59:29: "Shawn<1><BOT><>" entered the game
bot_brain: skill de_dust2 1 team t reaction 0.3 settle 0.3 preaim-cut 0.75
L 12/26/2026 - 05:59:29: "Shawn<1><BOT><TERRORIST>" triggered "Spawned_With_The_Bomb"
L 12/26/2026 - 05:59:29: "Harold<2><BOT><>" joined team "CT"
bot_brain: skill de_dust2 2 team ct reaction 0.17 settle 0.2 preaim-cut 0.5
L 12/26/2026 - 05:59:29: "Harold<2><BOT><>" entered the game
L 12/26/2026 - 05:59:29: World triggered "Game_Commencing"
'''
PLAYED = ('bot_brain: round de_dust2 1 bots 10 lived 19.0 s game 3.0 s frames 222 longest 0.121 s decisions 601 '
          'throws 0 blinded 0 noway 0.0 s stays 0\n')
STARTED = 'L 12/26/2026 - 05:59:30: World triggered "Round_Start"\n'


def run_tool(*arguments):
    output, errors = io.StringIO(), io.StringIO()
    with redirect_stdout(output), redirect_stderr(errors):
        status = measure.main([str(argument) for argument in arguments])
    return status, output.getvalue(), errors.getvalue()


class LogTest(unittest.TestCase):
    def test_counts_of_a_written_example(self):
        # A kill before the first round, a teammate's, a suicide, chat and a stay that never began do not count.
        expected = {
            'rounds': 4, 'planted': 2, 'defused': 1, 'touched': 2, 'rescued': 1, 'out_of_time': 2, 'kills_ct': 1,
            'kills_t': 1, 'won_ct': 2, 'won_t': 2, 'lived': 400.0, 'decisions': 12700, 'stuck': 13.5, 'full': False,
            'decision_rate': 32.0, 'decision_rate_t': 32.0, 'by_side': False, 'lived_t': 0, 'decisions_t': 0,
            'bots': [10, 9], 'skills': {'ct': set(), 't': set()}, 'refused': [],
        }
        self.assertEqual(measure.read_log(EXAMPLE), expected)
        self.assertEqual(measure.read_log(EXAMPLE.replace('\n', '\r\n')), expected)

    def test_a_model_with_a_pace_of_its_own(self):
        settings = 'bot_brain: settings de_dust2 log 1 brain 2 model-version 2 model-t-version 0 decision-rate 25\n'
        counts = measure.read_log(settings + EXAMPLE)
        self.assertEqual((counts['decision_rate'], counts['decision_rate_t']), (25.0, 25.0))
        counts = measure.read_log(settings.replace('rate 25', 'rate 25 decision-rate-t 32') + EXAMPLE)
        self.assertEqual((counts['decision_rate'], counts['decision_rate_t']), (25.0, 32.0))

    def test_each_side_by_the_pace_of_its_model(self):
        settings = 'bot_brain: settings de_dust2 log 1 decision-rate {} decision-rate-t {}\n'
        line = ('bot_brain: round de_dust2 1 bots 10 lived 100.0 s game 9.0 s frames 9 longest 0.049 s decisions {} '
                'lived-t 40.0 s decisions-t {} throws 0\n')

        def check(rates, by_cts, by_terrorists):
            measure.check_speed(measure.read_log(settings.format(*rates)
                                                 + line.format(by_cts + by_terrorists, by_terrorists)))

        # 60 s at 24.9 a second and 40 s at 31.9.
        check((25, 32), 1494, 1276)
        check((32, 25), 1914, 996)
        for rates, by_cts, by_terrorists, why in (
                ((25, 32), 1494, 1100, '27.5 decisions a second by the terrorists'),
                ((25, 32), 1350, 1276, '22.5 decisions a second by the CTs'),
                ((32, 25), 1494, 1276, '24.9 decisions a second by the CTs')):
            with self.assertRaisesRegex(ValueError, why):
                check(rates, by_cts, by_terrorists)
        # An older log tells one rate and no sides.
        old = 'bot_brain: settings de_dust2 log 1 decision-rate 25\n' + PLAYED
        measure.check_speed(measure.read_log(old.replace('decisions 601', 'decisions 470')))
        with self.assertRaisesRegex(ValueError, '22.1 decisions a second$'):
            measure.check_speed(measure.read_log(old.replace('decisions 601', 'decisions 420')))

    def test_values_of_a_written_example(self):
        values = measure.log_values(measure.read_log(EXAMPLE), {'cpu_seconds': 6.0, 'game_seconds': 120.0})
        shares = {key: number / units for key, (number, units) in values.items()}
        self.assertEqual(shares, {
            'planted': 0.5, 'defused': 0.5, 'out_of_time': 0.5, 'touched': 0.5, 'rescued': 0.25,
            # 13.5 s in 400 s, which are 6.67 minutes.
            'stuck': 13.5 / (400.0 / 60.0), 'kills_ct': 0.25, 'kills_t': 0.25, 'won_ct': 0.5, 'won_t': 0.5,
            'cpu': 0.05,
        })

    def test_a_full_log_is_told(self):
        self.assertTrue(measure.read_log(EXAMPLE + 'bot_brain: log full\n')['full'])

    def skills(self, *parts):
        """What CTs and terrorists play with by a log of these parts."""
        text = ''.join(parts)
        skills = measure.read_log(text)['skills']
        self.assertEqual(measure.read_log(text.replace('\n', '\r\n'))['skills'], skills)
        return skills['ct'], skills['t']

    @staticmethod
    def told(number, side, skill):
        return f'bot_brain: skill de_dust2 {number} team {side} {skill}\n'

    def test_what_bbots_play_with_is_what_they_have_as_a_round_is_played(self):
        self.assertEqual(self.skills(JOINING, PLAYED, STARTED), ({SKILLS[1]}, {SKILLS[0]}))
        # A server may put its time before each line.
        self.assertEqual(self.skills(JOINING.replace('bot_brain: ', STAMP + 'bot_brain: '), PLAYED, STARTED),
                         ({SKILLS[1]}, {SKILLS[0]}))
        self.assertEqual(self.skills(JOINING), (set(), set()))

    def test_a_level_changed_in_mid_game_counts_too(self):
        # As the bots spawn, and only then does the line of the round before come.
        change = self.told(1, 't', SKILLS[3])
        self.assertEqual(self.skills(JOINING, PLAYED, STARTED, change, PLAYED, STARTED),
                         ({SKILLS[1]}, {SKILLS[0], SKILLS[3]}))
        # Another side is no other bot: it has not both.
        moved = self.told(1, 'ct', SKILLS[1])
        self.assertEqual(self.skills(JOINING, moved, PLAYED), ({SKILLS[1]}, set()))

    def test_bots_that_leave(self):
        left = STAMP + '"Shawn<1><BOT><TERRORIST>" disconnected\n'
        joined = JOINING.replace('Shawn<1>', 'Opie<11>')
        # Another takes his number, and has another level than he.
        other = joined.replace(SKILLS[0], SKILLS[3])
        self.assertEqual(self.skills(JOINING, left, other, PLAYED), ({SKILLS[1]}, {SKILLS[3]}))
        self.assertEqual(self.skills(JOINING, PLAYED, left, other, PLAYED), ({SKILLS[1]}, {SKILLS[0], SKILLS[3]}))
        # He joins in the middle of a round, so without a level of his own yet, and leaves before the next. The
        # server counts those who join, not his place.
        third = (f'{self.told(3, "t", SKILLS[1])}{STAMP}"Opie<11><BOT><>" entered the game\n')
        gone = left.replace('Shawn<1>', 'Opie<11>')
        self.assertEqual(self.skills(JOINING, PLAYED, third, gone, PLAYED), ({SKILLS[1]}, {SKILLS[0]}))
        self.assertEqual(self.skills(JOINING, PLAYED, third, PLAYED, gone), ({SKILLS[1]}, {SKILLS[0], SKILLS[1]}))
        # A bot whose joining told no skill takes nobody's with it.
        silent = self.told(1, 't', SKILLS[3]) + STAMP + 'World triggered "Round_End"\n' + STAMP
        self.assertEqual(self.skills(JOINING, silent, '"Opie<11><BOT><>" entered the game\n', gone, PLAYED),
                         ({SKILLS[1]}, {SKILLS[3]}))

    def test_refused_skills_are_read(self):
        text = '\n'.join([REFUSED, STAMP + REFUSED, STAMP + f'"A<1><BOT><CT>" say "{REFUSED}"', EXAMPLE])
        for each in (text, text.replace('\n', '\r\n')):
            self.assertEqual(measure.read_log(each)['refused'], [REFUSED, REFUSED])


@unittest.skipIf(np is None, 'numpy is not installed')
class PlayRecordTest(unittest.TestCase):
    """What play records tell, on rows of one bot in one life, SPACING apart."""

    def rows(self, seconds):
        rows = play_rows(round(seconds / SPACING))
        rows['entity'] = 1
        rows['time'] = 50.0 + np.arange(len(rows)) * SPACING
        return rows

    def value(self, key, *lives):
        for episode, rows in enumerate(lives):
            rows['episode'] = episode
            rows['time'] += 100.0 * episode
        # Its first 10 s do not count.
        start = self.rows(12.0)
        start['time'] -= 50.0
        start = start[start['time'] < 10.0]
        start['yawRate'], start['episode'], start['speed'] = 1000.0, 99, 1000.0
        return measure.play_values(np.concatenate([start, *lives]))[key]

    def test_standing_is_below_20_units(self):
        rows = self.rows(43.0)
        rows['speed'] = 250.0
        rows['speed'][:250] = 19.9
        rows['speed'][250:300] = 20.0
        standing, count = self.value('standing', rows)
        self.assertEqual((standing, count), (250, 1000))

    def test_distance_a_living_minute(self):
        rows = self.rows(43.0)
        rows['speed'][:500] = 200.0
        distance, minutes = self.value('walked', rows)
        self.assertAlmostEqual(distance, 200.0 * 21.5, places=3)
        self.assertAlmostEqual(minutes, 43.0 / 60.0)

    def turned(self, *turns):
        """A row for each of the (degrees a second, rows) in turns, after and before some that hold still."""
        rates = np.concatenate([np.zeros(30), *[np.full(count, rate) for rate, count in turns], np.zeros(30)])
        rows = self.rows(len(rates) * SPACING)
        rows['yawRate'] = rates
        return rows

    def test_spins(self):
        # 23 rows last 0.989 s.
        for name, expected, turns in (
                ('just enough', 1, [(365.0, 23)]),
                ('to the other side', 1, [(-365.0, 23)]),
                ('too little', 0, [(360.0, 23)]),
                ('too slow', 0, [(355.0, 200)]),
                ('there and back', 0, [(700.0, 11), (-700.0, 11)]),
                ('with a short stop', 1, [(700.0, 6), (0.0, 5), (700.0, 6)]),
                ('with a turn back between', 0, [(700.0, 6), (-1.0, 1), (700.0, 6)]),
                ('with a long stop', 0, [(700.0, 6), (0.0, 20), (700.0, 6)]),
                ('two in a row', 2, [(365.0, 46)]),
                ('two ways', 2, [(365.0, 23), (-365.0, 23)]),
                ('two at once', 2, [(800.0, 23)])):
            with self.subTest(name):
                self.assertEqual(self.value('spins', self.turned(*turns))[0], expected)

    def test_spins_a_bot_hour(self):
        rows = self.turned((365.0, 23))
        self.assertAlmostEqual(self.value('spins', rows)[1], len(rows) * SPACING / 3600.0)

    def test_a_spin_does_not_span_two_lives(self):
        first, second = self.turned((700.0, 8)), self.turned((700.0, 8))
        self.assertEqual(self.value('spins', first[:38], second[30:])[0], 0)

    def sight(self, unseen, seen, attack, then=()):
        """Rows without an enemy, with one in view and an attack that many rows after first sight, and so on."""
        view = np.concatenate([np.full(count, on) for on, count in ((0, unseen), (1, seen), *then)])
        rows = self.rows(len(view) * SPACING)
        rows['enemyInView'] = view
        if attack is not None:
            rows['buttons'][unseen + attack] = 1
        return rows

    def test_first_sight_to_first_shot(self):
        # 12 rows last 0.516 s, 11 only 0.473 s.
        for name, expected, rows in (
                ('after a while', 10 * SPACING, self.sight(12, 20, 10)),
                ('at once', 0.0, self.sight(12, 20, 0)),
                ('too short without an enemy', None, self.sight(11, 20, 10)),
                ('no shot', None, self.sight(12, 20, None)),
                ('shot after he is gone', None, self.sight(12, 5, 10, [(0, 20)])),
                ('shot when he is back too soon', None, self.sight(12, 5, 12, [(0, 5), (1, 20)])),
                ('shot at his return', 2 * SPACING, self.sight(12, 5, 22, [(0, 15), (1, 20)])),
                ('in view from the start', None, self.sight(0, 20, 10))):
            with self.subTest(name):
                seconds, count = self.value('first_shot', rows)
                self.assertEqual(count, expected is not None)
                self.assertAlmostEqual(seconds, expected or 0.0, places=4)

    def test_other_buttons_are_no_shot(self):
        rows = self.sight(12, 20, 10)
        rows['buttons'][14] = 2 + 4 + 8
        self.assertAlmostEqual(self.value('first_shot', rows)[0], 10 * SPACING, places=4)

    def test_first_shot_is_the_median(self):
        lives = [self.sight(12, 40, attack) for attack in (2, 4, 30)]
        self.assertAlmostEqual(self.value('first_shot', *lives)[0], 4 * SPACING, places=4)

    def test_enemies_lost_before_a_shot(self):
        shot, late = self.sight(12, 20, 10), self.sight(12, 40, 20)
        soon, later = self.sight(12, 5, None), self.sight(12, 20, None)
        shot_later = self.sight(12, 5, 10, [(0, 20)])
        for name, expected, lives in (
                ('none lost', 15 * SPACING, (shot, late)),
                ('one lost sooner', 10 * SPACING, (shot, soon)),
                ('one lost later', 10 * SPACING + 0.5 * (1.0 - 10 * SPACING), (shot, later)),
                ('shot after he is gone', 10 * SPACING, (shot, shot_later)),
                ('none shot at', 1.0, (soon,)),
                ('at once', 0.0, (self.sight(12, 20, 0),)),
                ('no more than a second', 1.0, (self.sight(12, 60, 50),)),
                ('no first sight', None, (self.sight(11, 20, 10), self.sight(0, 20, 10)))):
            with self.subTest(name):
                seconds, count = self.value('shot_or_lost', *[rows.copy() for rows in lives])
                self.assertEqual(count, expected is not None)
                self.assertAlmostEqual(seconds, expected or 0.0, places=4)
        # Five rows with him in view say that no shot came for four times their spacing.
        (seconds, ended), = measure.first_shots(self.sight(12, 5, None, [(0, 20)]))
        self.assertAlmostEqual(seconds, 4 * SPACING, places=4)
        self.assertFalse(ended)
        # The other row leaves them out.
        self.assertAlmostEqual(self.value('first_shot', shot, later)[0], 10 * SPACING, places=4)

    def turn(self, yaws, pitches=None, distances=1000.0, unseen=12, after=20):
        """Rows without an enemy, then with one so far off the crosshair, who stands still, and then without again.

        distances is one for all rows or one for each.
        """
        yaws = np.asarray(yaws, np.float64)
        rows = self.rows((unseen + len(yaws) + after) * SPACING)
        seen = slice(unseen, unseen + len(yaws))
        rows['enemyVisible'][seen] = rows['enemyInView'][seen] = 1.0
        rows['enemyYaw'][seen] = yaws / 180.0
        rows['enemyPitch'][seen] = 0.0 if pitches is None else np.asarray(pitches) / 90.0
        rows['enemyDistance'][seen] = np.asarray(distances) / 1024.0
        # What the view turns brings him that much nearer to the crosshair.
        rows['yawRate'][unseen:unseen + len(yaws) - 1] = -np.diff(yaws) / SPACING
        return rows

    def assert_aimed(self, seconds, rate, *lives):
        """The time to within 2 degrees and the turn rate, None where no turn counts."""
        for key, expected in (('aimed', seconds), ('turn_rate', rate)):
            number, units = self.value(key, *lives)
            self.assertEqual(units > 0.0, expected is not None, key)
            if expected is not None:
                self.assertAlmostEqual(number / units, expected, places=2 if key == 'aimed' else 0, msg=key)

    def test_turn_onto_an_enemy(self):
        # From 10 to 0 degrees in a row: within 2 after 0.8 of it.
        self.assert_aimed(2.8 * SPACING, 8.0 / (0.8 * SPACING), self.turn([30, 20, 10, 0, 0]))
        self.assert_aimed(2.8 * SPACING, 8.0 / (0.8 * SPACING), self.turn([-30, -20, -10, 0, 0]))
        # At 10 degrees after 1.5 rows, at 2 after 4.5.
        self.assert_aimed(4.5 * SPACING, 8.0 / (3.0 * SPACING), self.turn([25, 15, 5, 4, 3, 1, 1]))

    def test_up_and_down_counts_as_much(self):
        self.assert_aimed(2.8 * SPACING, 8.0 / (0.8 * SPACING), self.turn([0] * 5, [30, 20, 10, 0, 0]))
        # 2.1 degrees off, 1.5 each way, until the last row.
        rows = self.turn([24, 1.5, 1.5, 0], [18, 1.5, 1.5, 0])
        self.assertGreater(self.value('aimed', rows)[0], 2.0 * SPACING)

    def test_a_view_that_swings_past_him_between_rows_was_on_him(self):
        # At 10 degrees after 1 2/3 rows, at 2 after 2 1/3.
        self.assert_aimed(7.0 / 3.0 * SPACING, 8.0 / (2.0 / 3.0 * SPACING), self.turn([30, 18, 6, -6, -14, -14]))
        # Past both between the same two rows.
        self.assert_aimed(28.0 / 60.0 * SPACING, 8.0 / (8.0 / 60.0 * SPACING), self.turn([30, -30, -30]))
        # A degree below him, so within 2 when sqrt(3) to his side.
        below = self.turn([30, 12, -12, -12], [1, 1, 1, 1])
        self.assertAlmostEqual(self.value('aimed', below)[0], (1.0 + (12.0 - math.sqrt(3.0)) / 24.0) * SPACING,
                               places=4)
        # Three degrees below him.
        self.assert_aimed(1.0, 8.0, self.turn([30, 12, -12, -12], [3, 3, 3, 3]))

    def test_a_view_that_passes_him_behind_its_back_was_not_on_him(self):
        self.assert_aimed(1.0, None, self.turn([44, 100, 170, -170, -100, -44, -30]))

    def test_a_view_that_comes_round_behind_its_back_reaches_him(self):
        # The shorter way from 179 to -5 is 176 degrees through 180, the last 5 of them within 10 of him.
        for side in (1.0, -1.0):
            rows = self.turn(side * np.array([40.0, 90.0, 179.0, -5.0, 0.0, 0.0]))
            self.assert_aimed(3.6 * SPACING, 8.0 / ((3.6 - 2.0 - 171.0 / 176.0) * SPACING), rows)

    def test_a_view_is_not_on_him_once_he_is_lost(self):
        # The policy goes on knowing where he is.
        rows = self.turn([30, 18, 6, -6, -14, -14])
        rows['enemyVisible'][15:] = rows['enemyInView'][15:] = 0.0
        self.assertAlmostEqual(self.value('aimed', rows)[0], 1.0)

    def test_reaction_delays_the_aim_and_leaves_the_turn_rate(self):
        self.assert_aimed(12.8 * SPACING, 8.0 / (0.8 * SPACING), self.turn([30] * 10 + [30, 20, 10, 0, 0]))

    def test_a_slow_approach_lowers_the_turn_rate(self):
        self.assert_aimed(5.5 * SPACING, 8.0 / (3.5 * SPACING), self.turn([30, 20, 10, 8, 6, 4, 0, 0]))

    def test_only_turns_from_10_to_45_degrees_count(self):
        for start, counts in ((9.9, False), (10.1, True), (44.9, True), (45.1, False)):
            with self.subTest(start):
                self.assertEqual(self.value('aimed', self.turn([start, 0, 0]))[1], int(counts))
        # As with the first shot, only after half a second without one.
        self.assert_aimed(None, None, self.turn([30, 20, 10, 0, 0], unseen=11))
        self.assert_aimed(None, None, self.turn([30, 20, 10, 0, 0], unseen=0))

    def test_a_turn_never_ended_counts_for_a_second(self):
        self.assert_aimed(1.0, None, self.turn([30] * 40))
        self.assert_aimed(1.0, 8.0, self.turn([30, 10] + [5] * 40))

    def test_an_enemy_out_of_sight_ends_the_turn(self):
        rows = self.turn([30, 20, 10, 5, 0, 0])
        quick = self.turn([30, 20, 10, 0, 0])
        for name, row in (('before', 14), ('at once', 13)):
            with self.subTest(name):
                lost = rows.copy()
                lost['enemyVisible'][row:] = lost['enemyInView'][row:] = 0.0
                # It says nothing of how long he takes that has not begun by then.
                self.assert_aimed(2.8 * SPACING, 8.0 / (0.8 * SPACING), quick.copy(), lost)
        # The policy still knows where he is: that is not on him.
        self.assertGreater(self.value('aimed', lost)[0], 0.99)

    def test_an_enemy_in_sight_beside_the_view_is_still_followed(self):
        rows = self.turn([44, 60, 30, 10, 0, 0])
        rows['enemyInView'][13] = 0.0
        self.assert_aimed(3.8 * SPACING, 8.0 / (0.8 * SPACING), rows)

    def test_another_enemy_is_not_the_first(self):
        # The next one stands where the bot looks as the first dies.
        near = self.turn([30, 30, 0, 0, 0], distances=[1000, 1000, 1000, 1000, 1000])
        near['yawRate'] = 0.0
        # The view does turn by as much, but he is not as far away.
        far = self.turn([30, 20, 0, 0, 0], distances=[1000, 1000, 1500, 1500, 1500])
        for name, rows in (('to the side', near), ('further away', far)):
            with self.subTest(name):
                self.assertAlmostEqual(self.value('aimed', rows)[0], 1.0)

    def test_an_enemy_who_runs_is_the_same(self):
        # At 640 units a second, he and the bot each at 320, a row brings him 27.5 units further.
        side = math.degrees(640.0 * SPACING / 1000.0)
        rows = self.turn([30, 20, 10, 0, 0])
        rows['yawRate'][12:16] += side / SPACING
        self.assertAlmostEqual(self.value('aimed', rows)[0], 2.8 * SPACING, places=3)
        rows = self.turn([30, 20, 10, 0, 0], distances=1000.0 + 640.0 * SPACING * np.arange(5))
        self.assertAlmostEqual(self.value('aimed', rows)[0], 2.8 * SPACING, places=3)

    def test_losing_enemies_early_does_not_make_a_slow_bot_fast(self):
        slow = [30] * 6 + [20, 10, 8, 6, 4, 0, 0]
        fast = [30, 20, 10, 5, 0, 0]
        whole = [self.turn(angles) for angles in (slow, slow, fast)]
        # Half of the slow turns more, all lost before they end.
        lost = [self.turn(slow[:count]) for count in (2, 4, 7, 9, 11)]
        for key, sign in (('aimed', 1.0), ('turn_rate', -1.0)):
            with self.subTest(key):
                number, units = self.value(key, *[rows.copy() for rows in whole])
                censored, censored_units = self.value(key, *[rows.copy() for rows in whole + lost])
                self.assertGreaterEqual(sign * censored / censored_units, sign * number / units - 1e-6)

    def test_scales_are_those_of_the_features(self):
        source = FEATURES_SOURCE.read_text(encoding='utf-8')
        for name, value in (('AimYawScale', measure.YAW_SCALE), ('AimPitchScale', measure.PITCH_SCALE),
                            ('DistanceScale', measure.DISTANCE_SCALE)):
            found = re.search(rf'constexpr float {name} = ([\d.]+)f;', source)
            self.assertEqual(float(found[1]), value, name)


class MeanSecondsTest(unittest.TestCase):
    def test_without_losses_it_is_the_mean(self):
        self.assertAlmostEqual(measure.mean_seconds([(0.2, True), (0.4, True), (0.6, True)]), 0.4)
        self.assertAlmostEqual(measure.mean_seconds([(0.6, True), (0.2, True), (0.2, True)]), 1.0 / 3.0)

    def test_longer_ones_count_for_a_second(self):
        self.assertAlmostEqual(measure.mean_seconds([(0.5, True), (3.0, True)]), 0.75)
        self.assertAlmostEqual(measure.mean_seconds([(0.5, True), (3.0, False)]), 0.75)
        self.assertAlmostEqual(measure.mean_seconds([(1.0, True)]), 1.0)

    def test_one_lost_counts_as_long_as_it_was_followed(self):
        # Of four one ends at 0.2, one is lost at 0.3, and of the two left one ends at 0.4 and one at 0.8:
        # all until 0.2, 3/4 until 0.4, 3/8 until 0.8.
        turns = [(0.2, True), (0.3, False), (0.4, True), (0.8, True)]
        self.assertAlmostEqual(measure.mean_seconds(turns), 0.2 + 0.75 * 0.2 + 0.375 * 0.4)

    def test_one_lost_as_another_ends_was_followed_until_then(self):
        self.assertAlmostEqual(measure.mean_seconds([(0.4, False), (0.4, True)]), 0.4 + 0.5 * 0.6)

    def test_the_last_ones_lost_count_as_slow(self):
        self.assertAlmostEqual(measure.mean_seconds([(0.2, True), (0.4, False)]), 0.2 + 0.5 * 0.8)
        self.assertAlmostEqual(measure.mean_seconds([(0.1, False)]), 1.0)


class SpreadTest(unittest.TestCase):
    def test_one_map_as_navtool_counts(self):
        # Three games with 1, 2 and 6 of 10 each: 0.3, off by -2, -1 and 3.
        value, error = measure.ratio([[(1, 10), (2, 10), (6, 10)]])
        self.assertAlmostEqual(value, 0.3)
        self.assertAlmostEqual(error, 2.0 * math.sqrt(14.0 * 3.0 / 2.0) / 30.0)

    def test_games_count_by_their_units(self):
        value, error = measure.ratio([[(1, 10), (2, 20), (3, 30)]])
        self.assertAlmostEqual(value, 0.1)
        self.assertAlmostEqual(error, 0.0)

    def test_scores_have_the_error_of_a_mean(self):
        value, error = measure.ratio([[(0.6, 1), (0.7, 1), (0.8, 1)]])
        self.assertAlmostEqual(value, 0.7)
        # A deviation of 0.1 over the root of three games, twice.
        self.assertAlmostEqual(error, 2.0 * 0.1 / math.sqrt(3.0))

    def test_too_few_games_have_no_error(self):
        self.assertEqual(measure.ratio([[(1, 10), (3, 10)]]), (0.2, None))
        self.assertIsNone(measure.ratio([[(0, 0), (0, 0)]]))

    def test_mean_over_maps(self):
        value, error = measure.mean_of([measure.Measure(0.2, 0.03), measure.Measure(0.6, 0.04)])
        self.assertAlmostEqual(value, 0.4)
        self.assertAlmostEqual(error, 0.025)
        self.assertIsNone(measure.mean_of([measure.Measure(0.2, 0.03), measure.Measure(0.6, None)]).error)

    def test_pooled_maps_count_as_one_set_without_their_difference(self):
        # Every game of a map is alike, so nothing varies between games.
        value, error = measure.ratio([[(1, 10)] * 3, [(6, 20)] * 3])
        self.assertAlmostEqual(value, 21.0 / 90.0)
        self.assertAlmostEqual(error, 0.0)
        _, error = measure.ratio([[(1, 10), (2, 10), (3, 10)], [(4, 10), (5, 10), (6, 10)]])
        self.assertAlmostEqual(error, 2.0 * math.sqrt((2.0 + 2.0) * 1.5) / 60.0)


class VerdictTest(unittest.TestCase):
    def check(self, key, new, old, expected, errors=(0.03, 0.04), zbot=False):
        """The two errors make a spread of 0.05."""
        with self.subTest(key=key, new=new, old=old, zbot=zbot):
            pair = [measure.Measure(value, error) for value, error in zip((new, old), errors)]
            self.assertEqual(measure.verdict(ROWS[key], *pair, zbot), expected)

    def test_detector_has_limits(self):
        self.check('movement', 0.72, 0.70, 'ok')
        self.check('movement', 0.50, 0.70, 'ok')
        self.check('movement', 0.74, 0.70, 'unclear')
        self.check('movement', 0.76, 0.70, 'worse')
        self.check('movement', 0.721, 0.70, 'worse', (0.0, 0.01))
        for key in ('turning', 'everything'):
            self.check(key, 0.73, 0.70, 'ok')
            self.check(key, 0.731, 0.70, 'worse', (0.0, 0.01))
            self.check(key, 0.74, 0.70, 'unclear')

    def test_less_is_worse(self):
        for key in ('planted', 'defused', 'touched', 'rescued'):
            self.check(key, 0.75, 0.80, 'ok')
            self.check(key, 0.74, 0.80, 'worse')
            self.check(key, 0.95, 0.80, 'ok')

    def test_more_is_worse(self):
        for key in ('out_of_time', 'stuck', 'cpu'):
            self.check(key, 0.85, 0.80, 'ok')
            self.check(key, 0.86, 0.80, 'worse')
            self.check(key, 0.50, 0.80, 'ok')

    def test_a_fall_below_half_is_worse_inside_the_spread(self):
        for key in ('defused', 'rescued'):
            self.check(key, 0.039, 0.08, 'worse')
            self.check(key, 0.04, 0.08, 'ok')
        self.check('planted', 0.039, 0.08, 'ok')

    def test_touches_need_a_small_spread(self):
        self.check('touched', 0.15, 0.15, 'ok')
        self.check('touched', 0.14, 0.14, 'unclear')
        self.check('touched', 0.08, 0.14, 'worse')
        self.check('rescued', 0.14, 0.14, 'ok')

    def test_without_a_limit_a_change_is_unclear(self):
        for key in ('kills_ct', 'kills_t', 'won_ct', 'won_t', 'standing', 'walked', 'spins', 'first_shot',
                    'shot_or_lost', 'aimed', 'turn_rate'):
            self.check(key, 0.85, 0.80, 'ok')
            self.check(key, 0.86, 0.80, 'unclear')
            self.check(key, 0.74, 0.80, 'unclear')

    def test_too_few_games_are_unclear(self):
        self.check('movement', 0.5, 0.7, 'unclear', (None, 0.04))
        self.check('planted', 0.1, 0.8, 'unclear', (0.03, None))

    def test_zbot_may_change_neither_way(self):
        for key in ('planted', 'defused', 'kills_ct', 'kills_t', 'won_ct', 'won_t'):
            self.check(key, 0.75, 0.80, 'ok', zbot=True)
            self.check(key, 0.85, 0.80, 'ok', zbot=True)
            self.check(key, 0.74, 0.80, 'worse', zbot=True)
            self.check(key, 0.86, 0.80, 'worse', zbot=True)


@unittest.skipIf(np is None, 'numpy is not installed')
class ReportTest(unittest.TestCase):
    SECONDS = 1200.0

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.games = self.folder / 'games'
        self.old = self.folder / 'old'
        self.lock = self.folder / 'locks' / 'analysis.lock'
        self.people = self.folder / 'people.json'
        self.write_people('a' * 64)
        # The movement score of each game by its folder and name; the others are 0.1 and 0.2 above.
        self.scores = {}
        self.seeds = []
        self.watched_seeds = []
        for name, value in (('ANALYSIS_LOCK', self.lock), ('LOCK_POLL_SECONDS', 0.02)):
            patch = mock.patch.object(measure, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def write_people(self, digest, maps=('de_dust2', 'de_nuke'), watched=()):
        """People that nothing is read of, as score_game is replaced."""
        document = {'version': 1, 'digest': digest, 'maps': {name: {'pro': [], 'public': []} for name in maps}}
        for name in watched:
            document['maps'][name]['watched'] = []
        self.people.write_text(json.dumps(document))

    def add(self, folder, name, planted=10, seconds=SECONDS, rate=31.9, learned=True, recorded=SECONDS, share=1.0,
            minutes=20.0, record=True, commit='1' * 40, settings=(), cpu=120.0, score=None, bots=2, told=None,
            missing=(), files=(), kills=(3, 2), skills=None, console=(), timescale=4.0):
        """A game of 40 rounds, each won by CTs, with so many kills by them and by terrorists.

        Its log tells of rounds with the numbers of bots in told, and its record lacks the entities in missing. skills
        are those that CTs and terrorists show, for bbots as their settings have it, and console begins the log.
        """
        folder.mkdir(exist_ok=True)
        map_name = name.rpartition('-')[0]
        lines = list(console)
        settings = dict(settings)
        if skills is None and settings.get('bot_type') == 'bbot':
            skills = [[SKILLS[int(settings[key])] if settings.get(key) in ('0', '1', '2', '3') else SKILLS[-1]]
                      for key in ('bot_difficulty', 'bot_difficulty_t' if 'bot_difficulty_t' in settings
                                  else 'bot_difficulty')]
        shown = [(side, skill) for side, of_side in zip(('ct', 't'), skills or ()) for skill in of_side]
        lines += [f'bot_brain: skill {map_name} {number} team {side} {skill}'
                  for number, (side, skill) in enumerate(shown, 1)]
        for index in range(40):
            lines.append(STAMP + 'World triggered "Round_Start"')
            lines += [STAMP + '"A<1><BOT><CT>" killed "B<2><BOT><TERRORIST>" with "usp"'] * kills[0]
            lines += [STAMP + '"B<2><BOT><TERRORIST>" killed "A<1><BOT><CT>" with "ak47"'] * kills[1]
            if index < planted:
                lines.append(STAMP + '"B<2><BOT><TERRORIST>" triggered "Planted_The_Bomb"')
            lines.append(STAMP + 'Team "CT" triggered "CTs_Win" (CT "1") (T "0")')
        if learned:
            told = told or [bots]
            lived = bots * self.SECONDS / len(told)
            lines += [f'bot_brain: round {map_name} {number} bots {count} lived {lived:.1f} s game 1.0 s frames 3 '
                      f'longest 0.049 s decisions {round(rate * lived)} throws 0'
                      for number, count in enumerate(told, 1)]
        (folder / f'{name}.log').write_text('\n'.join(lines) + '\n')
        if record:
            rows = play_rows((bots, round(recorded / SPACING)))
            rows['time'] = np.arange(rows.shape[1]) * SPACING
            rows['entity'] = np.arange(1, bots + 1)[:, np.newaxis]
            rows = rows.T.reshape(-1)
            rows = rows[~np.isin(rows['entity'], missing)]
            rows = rows[:round(share * len(rows))] if share < 1.0 else rows
            (folder / f'{name}.bbplay').write_bytes(play_bytes(rows, map_name.encode()))
        (folder / f'{name}.json').write_text(json.dumps({
            'version': 1, 'map': map_name, 'minutes': minutes, 'timescale': timescale, 'commit': commit,
            'engine_commit': 'abc', 'settings': {'bot_quota': str(bots), **dict(settings)},
            'files': {'dlls/mp.dylib': 'f' * 64, **dict(files)}, 'cpu_seconds': cpu, 'game_seconds': seconds}))
        if score is not None:
            self.scores[(folder / f'{name}.bbplay').stat().st_ino] = score

    def add_set(self, folder, map_name, scores, **options):
        for number, score in enumerate(scores):
            self.add(folder, f'{map_name}-{number}', score=score, **options)

    def report(self, *arguments, people=True):
        """Runs the tool with scores in place of the detector's networks."""
        def score_games(people, paths, log=None, warn=None):
            self.assertTrue(self.lock.is_dir())
            self.seeds.append([Path(path).stem for path in paths])
            games = [{'play': path, 'map': Path(path).stem.rpartition('-')[0], 'movement': score,
                      'turning': score + 0.1, 'everything': score + 0.2}
                     for path in paths for score in [self.scores.get(Path(path).stat().st_ino, 0.6)]
                     if score != 'bad']
            left = [{'play': path, 'why': 'too short a game to score'} for path in paths
                    if self.scores.get(Path(path).stat().st_ino) == 'bad']
            return {'games': games, 'left_out': left}

        def score_watched(people, paths, log=None, warn=None):
            """0.2 below the others; a game that both are to refuse was too short for either."""
            result = score_games(people, paths)
            self.seeds.pop()
            self.watched_seeds.append([Path(path).stem for path in paths])
            for game in result['games']:
                game.update({name: game[name] - 0.2 for name in ('movement', 'turning', 'everything')})
            return result

        with mock.patch.object(measure.detect, 'score_games', side_effect=score_games), \
                mock.patch.object(measure.spectator, 'score_games', side_effect=score_watched):
            return run_tool('report', *arguments, *(('--people', self.people) if people else ()))

    def row(self, text, label, section=0):
        """The words after a label in the table's section."""
        lines = text.split('\n\n')[section].split('\n')
        return next(line for line in lines if line.startswith(label))[len(label):].split()

    def test_every_row(self):
        self.add_set(self.games, 'de_dust2', (0.6, 0.7, 0.8))
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        for label, value in (('told by movement', '0.700'), ('told by turning', '0.800'),
                             ('told by everything', '0.900'), ('bombs planted a round', '0.250'),
                             ('bombs defused a plant', '0.000'), ('rounds out of time', '0.0%'),
                             ('hostages touched a round', '-'), ('hostages rescued a round', '-'),
                             ('seconds stuck a bot-minute', '0.00'), ('kills by CTs a round', '3.00'),
                             ('kills by terrorists a round', '2.00'), ('rounds won by CTs', '100.0%'),
                             ('rounds won by terrorists', '0.0%'), ('server CPU, ms a game second', '100.0'),
                             ('time standing', '100.0%'), ('units walked a living minute', '0'),
                             ('spins a bot-hour', '0.00'), ('first sight to first shot, s', '-'),
                             ('first shot, lost ones too, s', '-'),
                             ('first sight to within 2 deg, s', '-'), ('turn onto an enemy, deg/s', '-')):
            self.assertEqual(self.row(text, label)[0], value, label)
        # Twice a deviation of 0.1 over the root of three.
        self.assertEqual(self.row(text, 'told by movement')[:3], ['0.700', '+-', '0.115'])

    def test_mean_counts_every_map_alike(self):
        self.add_set(self.games, 'de_dust2', (0.6, 0.6, 0.6), planted=10)
        self.add_set(self.games, 'de_nuke', (0.8, 0.8, 0.8, 0.8), planted=30)
        _, text, _ = self.report(self.games)
        self.assertEqual(text.split('\n')[0].split(), ['mean', 'de_dust2', 'de_nuke'])
        self.assertEqual(self.row(text, 'games'), ['7', '3', '4'])
        self.assertEqual(self.row(text, 'told by movement')[::3], ['0.700', '0.600', '0.800'])
        self.assertEqual(self.row(text, 'bombs planted a round')[::3], ['0.500', '0.250', '0.750'])

    def test_order_of_maps(self):
        names = ['cs_italy', 'de_aztec', 'de_dust2', 'as_oilrig']
        self.assertEqual(measure.map_order(names), ['de_dust2', 'de_aztec', 'as_oilrig', 'cs_italy'])

    def test_hostage_maps_count_for_hostages_alone(self):
        self.add_set(self.games, 'de_dust2', (0.6,), planted=10)
        self.add_set(self.games, 'cs_italy', (None,), cpu=240.0)
        _, text, _ = self.report(self.games)
        self.assertEqual(self.row(text, 'server CPU, ms a game second')[::3], ['100.0', '100.0', '200.0'])
        self.assertEqual(self.row(text, 'hostages touched a round'), ['0.000', '+-', '?', '-', '0.000', '+-', '?'])
        self.assertEqual(self.row(text, 'bombs planted a round'), ['0.250', '+-', '?', '0.250', '+-', '?', '-'])

    def test_games_that_do_not_count_are_named(self):
        self.add(self.games, 'de_dust2-0')
        self.add(self.games, 'de_dust2-1', rate=29.9)
        self.add(self.games, 'de_dust2-2', learned=False)
        self.add(self.games, 'de_dust2-3', seconds=1199.0)
        self.add(self.games, 'de_dust2-4', record=False)
        self.add(self.games, 'de_dust2-5', share=0.0)
        self.add(self.games, 'de_dust2-6', recorded=1100.0)
        # Every row of one bot only, as if half the writes had failed.
        self.add(self.games, 'de_dust2-7')
        path = self.games / 'de_dust2-7.bbplay'
        data = path.read_bytes()
        rows = np.frombuffer(data[128:], play_rows(0).dtype)
        path.write_bytes(data[:128] + rows[rows['entity'] == 1].tobytes())
        self.add(self.games, 'de_dust2-8')
        shutil.copy(self.games / 'de_dust2-0.bbplay', self.games / 'de_nuke-0.bbplay')
        self.add(self.games, 'de_nuke-0', record=False)
        (self.games / 'de_dust2-8.log').unlink()
        (self.games / 'de_dust2-9.part').mkdir()
        self.add(self.games, 'de_dust2-10')
        (self.games / 'de_dust2-10.json').write_text('{"version": 1')
        self.add(self.games, 'de_dust2-11')
        with (self.games / 'de_dust2-11.log').open('a') as log:
            log.write('bot_brain: log full\n')
        status, text, errors = self.report(self.games)
        self.assertEqual(status, 0)
        for name, why in (('de_dust2-1', '29.9 decisions'), ('de_dust2-2', 'no learned bots'),
                          ('de_dust2-3', 'shorter than asked: 1199 of 1200'), ('de_dust2-4', 'no play record'),
                          ('de_dust2-5', 'empty'), ('de_dust2-6', 'from 0 to 1100 s of 1200'),
                          ('de_dust2-7', 'holds 1200 s of the 2400'), ('de_dust2-8', 'No such file'),
                          ('de_nuke-0', 'is of de_dust2'), ('de_dust2-9', 'not finished'),
                          ('de_dust2-10', 'damaged'), ('de_dust2-11', 'full')):
            self.assertRegex(text, f'left out: {name}: .*{why}')
            self.assertRegex(errors, f'{name}: left out: .*{why}')
        self.assertEqual(self.row(text, 'games'), ['1', '1'])
        self.assertNotIn('de_dust2-0:', text)

    def test_games_short_of_bots_do_not_count(self):
        # Nine of ten bots leave more of the record than the least share.
        self.add(self.games, 'de_dust2-0', bots=10, missing=(10,))
        self.add(self.games, 'de_dust2-1', told=[2, 2, 1, 2])
        self.add(self.games, 'de_dust2-2', told=[1])
        self.add(self.games, 'de_dust2-3', settings={'bot_quota': '3'})
        # Bots still join in the first round.
        self.add(self.games, 'de_dust2-4', told=[1, 2, 2])
        self.add(self.games, 'de_dust2-5', bots=10)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        for name, why in (('de_dust2-0', 'the play record holds 9 of 10 bots'), ('de_dust2-1', '1 of 2 bots played'),
                          ('de_dust2-2', '1 of 2 bots played'), ('de_dust2-3', '2 of 3 bots played')):
            self.assertRegex(text, f'left out: {name}: .*{why}')
        self.assertEqual(self.row(text, 'games'), ['2', '2'])

    def test_bbots_must_have_played_as_asked(self):
        bbot = {'bot_type': 'bbot', 'bot_difficulty': '0'}
        self.add(self.games, 'de_dust2-0', settings=bbot)
        self.add(self.games, 'de_dust2-1', settings=bbot, skills=[[], []])
        self.add(self.games, 'de_dust2-2', settings=bbot, skills=[SKILLS[:1], []])
        self.add(self.games, 'de_dust2-3', settings=bbot, skills=[[], SKILLS[:1]])
        self.add(self.games, 'de_dust2-4', settings=bbot, console=[REFUSED])
        # As the game takes it.
        self.add(self.games, 'de_dust2-5', settings={**bbot, 'bot_type': 'BBOT'}, skills=[[], []])
        # What a real server tells of learned bots that ZBot drives.
        driven = 'reaction 0 settle 0 preaim-cut 0'
        self.add(self.games, 'de_dust2-6', settings=bbot, skills=[[driven], [driven]])
        self.add(self.games, 'de_dust2-7', settings=bbot, skills=[SKILLS[:1], [SKILLS[0], driven]])
        self.add(self.games, 'de_dust2-8', settings={**bbot, 'bot_difficulty': '3'})
        status, text, errors = self.report(self.games)
        self.assertEqual(status, 0, errors)
        self.assertEqual(self.row(text, 'games'), ['2', '2'])
        for number, why in ((1, 'no skill of its CTs and terrorists: they were no bbots'),
                            (2, 'no skill of its terrorists: they were no bbots'),
                            (3, 'no skill of its CTs: they were no bbots'), (4, REFUSED),
                            (5, 'no skill of its CTs and terrorists: they were no bbots'),
                            (6, 'settle 0 of its CTs and terrorists: they were no bbots'),
                            (7, 'settle 0 of its terrorists: they were no bbots')):
            self.assertRegex(text, f'left out: de_dust2-{number}: .*' + re.escape(why) + r'\n')

    def test_other_bots_need_no_skill(self):
        for number, settings in enumerate(({}, {'bot_type': 'zbot'}, {'bot_difficulty': '0'})):
            self.add(self.games, f'de_dust2-{number}', settings=settings)
        _, text, _ = self.report(self.games)
        self.assertEqual(self.row(text, 'games'), ['3', '3'])

    def test_no_game_that_counts_is_an_error(self):
        self.add(self.games, 'de_dust2-0', rate=20.0)
        status, _, errors = self.report(self.games)
        self.assertEqual(status, 1)
        self.assertIn('no game that counts', errors)
        self.assertFalse((self.games / 'report.json').exists())
        self.assertFalse(self.lock.exists())

    def test_a_map_without_people_gets_the_other_rows(self):
        self.add_set(self.games, 'de_dust2', (0.6,), planted=10)
        self.add_set(self.games, 'de_train', (None,), planted=20)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        self.assertEqual(self.row(text, 'told by movement'), ['0.600', '+-', '?', '0.600', '+-', '?', '-'])
        self.assertEqual(self.row(text, 'bombs planted a round')[::3], ['0.375', '0.250', '0.500'])
        self.assertIn('no detector score: de_train: no people', text)
        self.assertRegex(text, r'rows .* cover de_dust2; people: a{64}')
        self.assertEqual(self.seeds, [['de_dust2-0']])

    def test_a_map_with_spectators_recordings_gets_their_rows(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.games, 'de_dust2', (0.7, 0.8, 0.9), timescale=1.0)
        self.add_set(self.games, 'de_nuke', (0.7, 0.8, 0.9), timescale=1.0)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        for name, value in (('movement', '0.600'), ('turning', '0.700'), ('everything', '0.800')):
            # The map without has none, and does not count for the mean.
            self.assertEqual(self.row(text, f'watched by {name}'), [value, '+-', '0.115', value, '+-', '0.115', '-'])
        self.assertEqual(self.row(text, 'told by movement')[::3], ['0.800', '0.800', '0.800'])
        self.assertEqual(self.watched_seeds, [['de_dust2-0', 'de_dust2-1', 'de_dust2-2']])
        self.assertRegex(text, r"watched by turning: the people's angles hold the kick .* the bots' do not.* 0\.52")
        self.assertNotIn('timescale', text)

    def test_a_list_without_spectators_recordings_changes_nothing(self):
        self.add_set(self.games, 'de_dust2', (0.7, 0.8, 0.9))
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        self.assertNotIn('watched', text)
        self.assertEqual(self.watched_seeds, [])
        self.assertNotIn('watched', (self.games / 'report.json').read_text())
        self.assertEqual(set(json.loads((self.games / 'report.json').read_text())),
                         {'version', 'zbot', 'people', 'detector', 'games', 'left_out', 'unscored'})
        self.add_set(self.old, 'de_dust2', (0.7, 0.8, 0.9))
        self.assertNotIn('watched', self.compare()[1])

    def test_warns_of_spectators_rows_at_another_timescale(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.games, 'de_dust2', (0.7, 0.8), timescale=1.0)
        self.add(self.games, 'de_dust2-2', score=0.9, timescale=4.0)
        self.add(self.games, 'de_nuke-0', timescale=2.0)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        # They are scored all the same.
        self.assertEqual(self.row(text, 'watched by movement')[0], '0.600')
        self.assertRegex(text, r'warning: the rows "watched by" .*timescale 4, people play at 1: .*scored alike')
        self.assertNotIn('timescale 2', text)

    def test_against_does_not_judge_spectators_rows(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.old, 'de_dust2', (0.60, 0.61, 0.62), timescale=1.0)
        self.add_set(self.games, 'de_dust2', (0.70, 0.71, 0.72), timescale=1.0)
        status, text, _ = self.compare()
        self.assertEqual(status, 0)
        self.assertEqual(self.row(text, 'told by movement')[-1], 'worse')
        for section in (0, 1):
            self.assertEqual(self.row(text, 'watched by movement', section),
                             ['0.510', '+-', '0.012', '0.410', '+-', '0.012', '+0.100', '+-', '0.016'])
        self.assertEqual(text.count('watched by turning: '), 1)

    def test_against_games_at_another_timescale_warns_too(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.old, 'de_dust2', (0.6, 0.6, 0.6), timescale=4.0)
        self.add_set(self.games, 'de_dust2', (0.6, 0.6, 0.6), timescale=1.0)
        _, text, _ = self.compare()
        self.assertRegex(text, r'\nagainst: warning: the rows "watched by" .*timescale 4')
        self.assertNotRegex(text, r'\nwarning: the rows "watched by"')

    def test_spectators_rows_of_only_one_set_get_no_verdict(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.old, 'de_dust2', (0.6, 0.6, 0.6), timescale=1.0)
        self.add_set(self.games, 'de_dust2', (0.7, 0.7, 0.7), timescale=1.0)
        self.report(self.old)
        # As if none of them could be scored so.
        path = self.old / 'report.json'
        report = json.loads(path.read_text())
        for game in report['games']:
            for name in ('movement', 'turning', 'everything'):
                del game['values'][f'watched_{name}']
        path.write_text(json.dumps(report))
        status, text, _ = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 0)
        self.assertEqual(self.row(text, 'watched by movement'), ['0.500', '+-', '0.000', '-'])

    def test_a_game_refused_as_a_spectator_sees_it_is_named(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.games, 'de_dust2', (0.6, 'bad'), timescale=1.0)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        self.assertIn('no detector score: de_dust2-1: too short', text)
        self.assertRegex(text, 'no detector score: de_dust2-1: as a spectator sees it: too short')

    def test_warns_of_another_version_for_spectators_rows(self):
        self.write_people('a' * 64, watched=('de_dust2',))
        self.add_set(self.old, 'de_dust2', (0.6,), timescale=1.0)
        self.add_set(self.games, 'de_dust2', (0.6,), timescale=1.0)
        self.assertNotIn('different versions', self.compare()[1])
        path = self.old / 'report.json'
        report = json.loads(path.read_text())
        for key, tool in (('detector', measure.detect), ('spectator', measure.spectator)):
            self.assertEqual(report[key], hashlib.sha256(Path(tool.__file__).read_bytes()).hexdigest())
        path.write_text(json.dumps(dict(json.loads(path.read_text()), spectator='0' * 64)))
        self.assertIn('different versions of botbrain_spectator.py',
                      self.report(self.games, '--against', self.old)[1])

    def test_a_game_the_detector_refuses_keeps_its_other_rows(self):
        self.add_set(self.games, 'de_dust2', (0.6, 'bad'), planted=10)
        status, text, _ = self.report(self.games)
        self.assertEqual(status, 0)
        self.assertEqual(self.row(text, 'games'), ['2', '2'])
        self.assertIn('no detector score: de_dust2-1: too short', text)

    def test_games_are_scored_in_order_of_number(self):
        self.add_set(self.games, 'de_dust2', [0.6] * 11)
        self.report(self.games)
        self.assertEqual(self.seeds[0], [f'de_dust2-{number}' for number in range(11)])

    def test_changes_no_game(self):
        self.add_set(self.games, 'de_dust2', (0.6, 0.6))
        self.add(self.games, 'de_dust2-2', rate=20.0)
        before = {path.name: path.read_bytes() for path in self.games.iterdir()}
        self.report(self.games)
        after = {path.name: path.read_bytes() for path in self.games.iterdir()}
        report = json.loads(after.pop('report.json'))
        self.assertEqual(after, before)
        self.assertEqual(report['people'], 'a' * 64)
        self.assertEqual([game['name'] for game in report['games']], ['de_dust2-0', 'de_dust2-1'])

    def test_waits_for_the_analysis_lock(self):
        self.add(self.games, 'de_dust2-0')
        self.lock.mkdir(parents=True)
        waits = []

        def wait(seconds):
            waits.append(seconds)
            if len(waits) == 3:
                self.lock.rmdir()

        with mock.patch.object(measure.time, 'sleep', wait):
            status, _, errors = self.report(self.games)
        self.assertEqual(status, 0)
        self.assertEqual(waits, [measure.LOCK_POLL_SECONDS] * 3)
        self.assertIn('waiting for another analysis', errors)
        self.assertFalse(self.lock.exists())

    def compare(self, *arguments):
        self.assertEqual(self.report(self.old)[0], 0)
        return self.report(self.games, '--against', self.old, *arguments)

    def test_against(self):
        self.add_set(self.old, 'de_dust2', (0.60, 0.61, 0.62), planted=20)
        self.add_set(self.games, 'de_dust2', (0.70, 0.71, 0.72), planted=20)
        status, text, _ = self.compare()
        self.assertEqual(status, 0)
        # Each has an error of 0.0115.
        self.assertEqual(self.row(text, 'told by movement'),
                         ['0.710', '+-', '0.012', '0.610', '+-', '0.012', '+0.100', '+-', '0.016', 'worse'])
        self.assertEqual(self.row(text, '  on de_dust2')[-1], 'worse')
        self.assertEqual(self.row(text, 'bombs planted a round')[-1], 'ok')
        self.assertEqual(self.row(text, 'told by movement', 1)[-3:], ['+0.100', '+-', '0.016'])

    def test_against_compares_the_maps_both_have(self):
        self.add_set(self.old, 'de_dust2', (0.60, 0.60, 0.60), planted=20)
        self.add_set(self.old, 'de_nuke', (0.90, 0.90, 0.90), planted=40)
        self.add_set(self.games, 'de_dust2', (0.60, 0.60, 0.60), planted=20)
        self.add_set(self.games, 'de_train', (None, None, None), planted=0)
        status, text, _ = self.compare()
        self.assertEqual(status, 0)
        self.assertEqual(self.row(text, 'told by movement')[:4:3], ['0.600', '0.600'])
        self.assertEqual(self.row(text, 'bombs planted a round')[:4:3], ['0.500', '0.500'])
        self.assertIn('only these have de_train', text)
        self.assertIn('only those against them have de_nuke', text)
        self.assertIn('cover de_dust2;', text)

    def test_against_other_people_is_refused(self):
        self.add_set(self.old, 'de_dust2', (0.6,))
        self.add_set(self.games, 'de_dust2', (0.6,))
        self.report(self.old)
        self.write_people('b' * 64)
        self.seeds.clear()
        status, _, errors = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 1)
        self.assertIn('other people', errors)
        # Before it scores anything.
        self.assertEqual(self.seeds, [])

    def test_against_needs_a_report_of_all_its_games(self):
        self.add_set(self.games, 'de_dust2', (0.6,))
        self.add_set(self.old, 'de_dust2', (0.6,))
        status, _, errors = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 1)
        self.assertIn('report on it first', errors)
        self.report(self.old)
        self.add(self.old, 'de_dust2-1')
        status, _, errors = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 1)
        self.assertIn('other games by now', errors)

    def test_against_a_report_of_an_older_version_is_refused(self):
        # It lacks rows that were added since.
        self.add_set(self.games, 'de_dust2', (0.6,))
        self.add_set(self.old, 'de_dust2', (0.6,))
        self.report(self.old)
        path = self.old / 'report.json'
        path.write_text(json.dumps({**json.loads(path.read_text()), 'version': 1}))
        status, _, errors = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 1)
        self.assertIn('version 1, this tool reads 2: report on it again', errors)

    def test_against_a_report_from_before_a_run_went_on(self):
        self.add_set(self.games, 'de_dust2', (0.6,))
        self.add_set(self.old, 'de_dust2', (0.6,))
        self.add(self.old, 'de_dust2-1', rate=20.0)
        (self.old / 'de_dust2-2.part').mkdir()
        # A game that does not count, and one that has not ended, leave the report whole.
        status, _, errors = self.compare()
        self.assertEqual(status, 0, errors)
        (self.old / 'de_dust2-2.part').rmdir()
        self.add(self.old, 'de_dust2-2')
        status, _, errors = self.report(self.games, '--against', self.old)
        self.assertEqual(status, 1)
        self.assertIn('other games by now', errors)

    def test_no_map_in_common_is_an_error(self):
        self.add_set(self.old, 'de_nuke', (0.6,))
        self.add_set(self.games, 'de_dust2', (0.6,))
        status, _, errors = self.compare()
        self.assertEqual(status, 1)
        self.assertIn('no map in common', errors)

    def test_tells_other_setups(self):
        self.add(self.old, 'de_dust2-0', settings={'bot_skill': '10'})
        self.add(self.games, 'de_dust2-0', commit='2' * 40, settings={'bot_skill': '8'})
        self.add(self.games, 'de_dust2-1', commit='2' * 40, settings={'bot_skill': '9'})
        _, text, _ = self.compare()
        self.assertIn('warning: games of one set differ: bot_skill 8 and 9', text)
        self.assertIn('the sets differ: bot_skill 8 and 9 against 10', text)
        self.assertIn(f'the sets differ: commit {"2" * 40} against {"1" * 40}', text)
        self.assertNotIn('differ: minutes', text)

    def test_names_a_setting_that_only_one_set_has(self):
        self.add(self.old, 'de_dust2-0', settings={'bot_skill': '10'})
        self.add(self.games, 'de_dust2-0', settings={'bot_difficulty': '3'})
        _, text, _ = self.compare()
        self.assertEqual([line for line in text.split('\n') if line.startswith('the sets differ')],
                         ['the sets differ: bot_difficulty 3 against not set',
                          'the sets differ: bot_skill not set against 10'])

    def test_a_checksum_that_one_set_lacks_is_no_difference(self):
        first, second = {'game_init.cfg': 'a' * 64}, {'game_init.cfg': 'b' * 64}
        for these, those, differs in ((first, {}, False), ({}, first, False), (first, second, True)):
            with self.subTest(these=these, those=those):
                self.add(self.games, 'de_dust2-0', files=these)
                self.add(self.old, 'de_dust2-0', files=those)
                status, text, errors = self.compare()
                self.assertEqual(status, 0, errors)
                self.assertEqual('game_init.cfg' in text, differs)
        self.assertIn(f'the sets differ: game_init.cfg {"a" * 12} against {"b" * 12}', text)

    def test_a_checksum_that_some_games_of_a_set_lack_is_no_difference(self):
        self.add(self.games, 'de_dust2-0')
        for number, checksum, differs in ((1, 'a', False), (2, 'b', True)):
            self.add(self.games, f'de_dust2-{number}', files={'BotProfile.db': checksum * 64})
            _, text, _ = self.report(self.games)
            self.assertEqual('games of one set differ: BotProfile.db' in text, differs)

    def test_needs_people_or_zbot(self):
        self.add(self.games, 'de_dust2-0')
        for arguments, people in (((), False), (('--zbot',), True)):
            status, _, errors = self.report(self.games, *arguments, people=people)
            self.assertEqual(status, 1)
            self.assertIn('either --people or --zbot', errors)

    def test_zbot(self):
        for folder in (self.old, self.games):
            for number in range(3):
                self.add(folder, f'de_dust2-{number}', learned=False, record=False, planted=10 if folder == self.old
                         else 11)
        self.add(self.games, 'de_dust2-3', learned=False, record=False, seconds=1199.0)
        status, text, _ = self.report(self.old, '--zbot', people=False)
        self.assertEqual(status, 0)
        labels = [line[:32].strip() for line in text.split('\n\n')[0].split('\n')]
        self.assertEqual(labels, ['', 'games', 'bombs planted a round', 'bombs defused a plant', 'kills by CTs a round',
                                  'kills by terrorists a round', 'rounds won by CTs', 'rounds won by terrorists'])
        self.assertEqual(self.row(text, 'games'), ['3', '3'])
        status, text, _ = self.report(self.games, '--zbot', '--against', self.old, people=False)
        self.assertEqual(status, 0)
        self.assertRegex(text, 'left out: de_dust2-3: shorter')
        # More plants are no more welcome than fewer.
        self.assertEqual(self.row(text, 'bombs planted a round')[-1], 'worse')
        self.assertEqual(self.row(text, 'kills by CTs a round')[-1], 'ok')
        # A report of learned bots is no measure for it.
        self.add(self.old, 'de_dust2-0')
        self.add(self.old, 'de_dust2-1')
        self.add(self.old, 'de_dust2-2')
        self.report(self.old)
        status, _, errors = self.report(self.games, '--zbot', '--against', self.old, people=False)
        self.assertEqual(status, 1)
        self.assertIn('without --zbot', errors)

    def add_levels(self, folder, map_name, kills, level=1, level_t=0, options=(), **settings):
        """Games of bbots, CTs of one level and terrorists of another; kills are those of each game's add."""
        for number, each in enumerate(kills):
            self.add(folder, f'{map_name}-{number}', kills=each, **dict(options), settings={
                'bot_type': 'bbot', 'bot_difficulty': str(level), 'bot_difficulty_t': str(level_t), **settings})

    def refused_share(self):
        status, text, errors = run_tool('share', self.old, self.games)
        self.assertEqual((status, text), (1, ''))
        return errors

    def test_share_of_two_levels_that_change_sides(self):
        # CTs have the better side: the lower level kills 1 of 5 as terrorists and 3 of 5 as CTs.
        self.add_levels(self.old, 'de_dust2', [(4, 1)] * 3)
        # A later commit of the checkout that the tool is in is no other setup.
        self.add_levels(self.games, 'de_dust2', [(3, 2)] * 3, level=0, level_t=1,
                        options={'commit': '2' * 40})
        for folders in ((self.old, self.games), (self.games, self.old)):
            status, text, errors = run_tool('share', *folders)
            self.assertEqual(status, 0, errors)
            self.assertIn('bot_difficulty 0 against 1', text)
            self.assertEqual(self.row(text, 'games'), ['6', '6'])
            self.assertEqual(self.row(text, 'kills of level 0'), ['40.0%', '+-', '0.0'] * 2)
            self.assertEqual(self.row(text, '  as terrorists'), ['20.0%', '+-', '0.0'] * 2)
            self.assertEqual(self.row(text, '  as CTs'), ['60.0%', '+-', '0.0'] * 2)

    def test_share_is_of_all_kills_with_a_range_from_the_spread_between_games(self):
        # 40 rounds each: 40, 80 and 120 of 200 kills as terrorists, 80 of 160 in every game as CTs.
        self.add_levels(self.old, 'de_dust2', [(4, 1), (3, 2), (2, 3)])
        self.add_levels(self.games, 'de_dust2', [(2, 2)] * 3, level=0, level_t=1)
        _, text, _ = run_tool('share', self.old, self.games)
        # Not the mean of both runs' shares, 45 %. The three differ by 40 kills from one to the next.
        self.assertEqual(self.row(text, 'kills of level 0')[:3],
                         [f'{100.0 * 480 / 1080:.1f}%', '+-', f'{100.0 * 2.0 * math.sqrt(3 * 40.0 ** 2) / 1080:.1f}'])

    def test_share_takes_as_many_games_of_each_side(self):
        self.add_levels(self.old, 'de_dust2', [(4, 1)] * 5)
        self.add_levels(self.games, 'de_dust2', [(3, 2)] * 3, level=0, level_t=1)
        # One that does not count, and a map that only one run has.
        self.add(self.old, 'de_dust2-0', rate=20.0, settings={
            'bot_type': 'bbot', 'bot_difficulty': '1', 'bot_difficulty_t': '0'})
        self.add_levels(self.old, 'de_nuke', [(1, 1)])
        status, text, errors = run_tool('share', self.old, self.games)
        self.assertEqual(status, 0, errors)
        self.assertEqual(self.row(text, 'games'), ['6', '6'])
        self.assertEqual(self.row(text, 'kills of level 0')[0], '40.0%')
        self.assertRegex(text, 'left out: old/de_dust2-0: .*20.0 decisions')
        self.assertIn('not counted: old/de_dust2-4', text)
        self.assertIn('not counted: old/de_nuke-0', text)

    def test_share_needs_two_runs_that_differ_in_the_sides_alone(self):
        self.add_levels(self.old, 'de_dust2', [(4, 1)])
        for name, options, why in (
                ('the same sides', {}, 'did not change sides'),
                ('other levels', {'level': 0, 'level_t': 2}, 'did not change sides'),
                ('one level', {'level': 1, 'level_t': 1}, 'did not change sides'),
                ('another skill', {'level': 0, 'level_t': 1, 'bbot_skill_easy': 'reaction 0.4'}, 'bbot_skill_easy'),
                ('no level for terrorists', {'level': 0, 'level_t': ''}, 'bot_difficulty_t'),
                ('no whole number', {'level': '0.5', 'level_t': 1}, 'bot_difficulty '),
                ('ZBot', {'level': 0, 'level_t': 1, 'bot_type': 'zbot'}, 'bot_type bbot')):
            with self.subTest(name):
                shutil.rmtree(self.games, ignore_errors=True)
                self.add_levels(self.games, 'de_dust2', [(3, 2)], **options)
                status, text, errors = run_tool('share', self.old, self.games)
                self.assertEqual((status, text), (1, ''))
                self.assertIn(why, errors)
        shutil.rmtree(self.games)
        self.add_levels(self.games, 'de_dust2', [(3, 2)], level=1, level_t=1)
        status, _, errors = run_tool('share', self.games, self.games)
        self.assertEqual(status, 1)
        self.assertIn('one level alone', errors)
        self.add(self.games, 'de_dust2-0', files={'dlls/mp.dylib': 'e' * 64}, settings={
            'bot_type': 'bbot', 'bot_difficulty': '0', 'bot_difficulty_t': '1'})
        status, _, errors = run_tool('share', self.old, self.games)
        self.assertEqual(status, 1)
        self.assertIn('dlls/mp.dylib', errors)

    def test_share_leaves_out_games_not_played_as_asked(self):
        self.add_levels(self.old, 'de_dust2', [(4, 1)] * 3)
        self.add_levels(self.games, 'de_dust2', [(3, 2)] * 3, level=0, level_t=1)
        levels = {'bot_type': 'bbot', 'bot_difficulty': '1', 'bot_difficulty_t': '0'}
        self.add(self.old, 'de_dust2-0', settings=levels, console=[REFUSED])
        self.add(self.old, 'de_dust2-1', settings=levels, skills=[SKILLS[1:2], []])
        status, text, errors = run_tool('share', self.old, self.games)
        self.assertEqual(status, 0, errors)
        self.assertEqual(self.row(text, 'games'), ['2', '2'])
        self.assertIn(f'left out: old/de_dust2-0: a skill was refused: {REFUSED}\n', text)
        self.assertRegex(text, 'left out: old/de_dust2-1: .*no skill of its terrorists')

    def test_share_counts_no_skill_of_a_bot_that_only_joins(self):
        joining = {'console': JOINING.splitlines(), 'skills': [[], []]}
        self.add_levels(self.old, 'de_dust2', [(4, 1)] * 3, options=joining)
        self.add_levels(self.games, 'de_dust2', [(3, 2)] * 3, level=0, level_t=1)
        status, text, errors = run_tool('share', self.old, self.games)
        self.assertEqual(status, 0, errors)
        self.assertEqual(self.row(text, 'kills of level 0')[0], '40.0%')

    def test_share_needs_levels_that_played_differently(self):
        # A game module that does not know bot_difficulty_t gives both sides the level of bot_difficulty.
        self.add_levels(self.old, 'de_dust2', [(4, 1)], options={'skills': [SKILLS[1:2]] * 2})
        self.add_levels(self.games, 'de_dust2', [(3, 2)], level=0, level_t=1, options={'skills': [SKILLS[:1]] * 2})
        self.assertIn('both levels played with ' + SKILLS[1], self.refused_share())
        # With vary the two sides of one game never show the same, as each bot is another.
        bots = [f'reaction 0.{number} settle 0.3 preaim-cut 0.75' for number in range(1, 5)]
        self.add_levels(self.old, 'de_dust2', [(4, 1)], options={'skills': [bots[:2], bots[2:]]})
        self.add_levels(self.games, 'de_dust2', [(3, 2)], level=0, level_t=1,
                        options={'skills': [bots[1:3], [bots[0], bots[3]]]})
        self.assertIn('both levels played with ' + bots[1], self.refused_share())

    def test_share_compares_every_game(self):
        def files(map_name):
            return {f'maps/{map_name}.bsp': map_name[-1] * 64, 'game_init.cfg': 'b' * 64, 'BotProfile.db': 'c' * 64}

        def change(folder, change_game):
            for each, level in ((self.old, 1), (self.games, 0)):
                shutil.rmtree(each, ignore_errors=True)
                for map_name, count in (('de_dust2', 3), ('de_nuke', 1)):
                    self.add_levels(each, map_name, [(3, 2)] * count, level=level, level_t=1 - level,
                                    options={'files': files(map_name)}, bbot_skill_easy='reaction 0.3')
            path = folder / 'de_dust2-1.json'
            game = json.loads(path.read_text())
            change_game(game)
            path.write_text(json.dumps(game))

        # Games from before the tool looked at these files lack them. A map's files are in its own games alone.
        for name in measure.LATER_FILES:
            with self.subTest(name + ' unknown'):
                change(self.old, lambda game: game['files'].pop(name))
                status, _, errors = run_tool('share', self.old, self.games)
                self.assertEqual(status, 0, errors)
        for name, change_game in (
                ('bbot_skill_easy', lambda game: game['settings'].pop('bbot_skill_easy')),
                ('dlls/mp.dylib', lambda game: game['files'].pop('dlls/mp.dylib')),
                ('mp_roundtime', lambda game: game['settings'].update(mp_roundtime='3')),
                ('minutes', lambda game: game.update(minutes=19.0)),
                ('maps/de_dust2.bsp', lambda game: game['files'].update({'maps/de_dust2.bsp': 'e' * 64})),
                ('maps/de_dust2.bsp', lambda game: game['files'].pop('maps/de_dust2.bsp')),
                ('maps/de_dust2.txt', lambda game: game['files'].update({'maps/de_dust2.txt': 'e' * 64})),
                ('BotProfile.db', lambda game: game['files'].update({'BotProfile.db': 'e' * 64}))):
            for folder in (self.old, self.games):
                with self.subTest(name, folder=folder.name):
                    change(folder, change_game)
                    self.assertIn(name, self.refused_share())

    def test_share_needs_a_map_that_both_have(self):
        self.add_levels(self.old, 'de_dust2', [(4, 1)])
        self.add_levels(self.games, 'de_nuke', [(3, 2)], level=0, level_t=1)
        status, _, errors = run_tool('share', self.old, self.games)
        self.assertEqual(status, 1)
        self.assertIn('no map in common', errors)


@unittest.skipIf(os.name == 'nt', 'dedicated servers are run on macOS and Linux')
class RunTest(unittest.TestCase):
    """Games on fake servers that play a minute in a tenth of a second."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        # With a blank, as folders of people have them.
        self.server = Path(folder.name).resolve() / 'a server'
        self.out = Path(folder.name).resolve() / 'the games'
        for name in ('dlls', 'botbrain', 'maps'):
            (self.server / 'cstrike' / name).mkdir(parents=True)
        map_files = [f'maps/{map_name}.{kind}' for kind in ('bsp', 'nav') for map_name in ('de_dust2', 'cs_italy')]
        for name in ('dlls/mp.dylib', 'botbrain/policy.bbmodel', 'game_init.cfg', 'BotProfile.db', 'server.cfg',
                     *map_files):
            (self.server / 'cstrike' / name).write_text(name)
        for name in ('swds.dylib', 'libSDL3.so.0', 'readme.txt'):
            (self.server / name).write_text(name)
        hlds = self.server / 'hlds'
        hlds.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{FAKE_SERVER}" "$@"\n')
        hlds.chmod(0o755)
        self.ports = self.free_ports(4)
        constants = {'START_GAP_SECONDS': 0.05, 'START_SECONDS': PATIENT_SECONDS, 'STALL_SECONDS': PATIENT_SECONDS,
                     'POLL_SECONDS': 0.02, 'STOP_SECONDS': PATIENT_SECONDS, 'PORTS': self.ports}
        for name, value in constants.items():
            patch = mock.patch.object(measure, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        patch = mock.patch.dict(os.environ, FAKE_HLDS_SPEED='600')
        patch.start()
        self.addCleanup(patch.stop)

    @staticmethod
    def free_ports(count):
        sockets = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(count)]
        for each in sockets:
            each.bind(('', 0))
        ports = [each.getsockname()[1] for each in sockets]
        for each in sockets:
            each.close()
        return ports

    def play(self, *arguments, mode='', failures=None):
        environment = {'FAKE_HLDS_MODE': mode}
        if failures is not None:
            environment['FAKE_HLDS_FAILURES'] = str(failures)
        with mock.patch.dict(os.environ, environment), self.limits(mode, failures):
            return run_tool('run', '--server', self.server, '--out', self.out, '--maps', 'de_dust2', '--games', 1,
                            '--minutes', 1, *arguments)

    @contextmanager
    def limits(self, mode, failures):
        """Brief limits while a server that hangs runs, one at a time, so that all others have patient ones."""
        names = HANGING_MODES.get(mode, ())
        start = measure.Server.__init__

        def set_limits(seconds):
            for name in names:
                setattr(measure, name, seconds)

        def start_noted(server, *arguments):
            before = len(self.starts())
            start(server, *arguments)
            # Only once it runs, however long that takes: it counts the starts to know whether to fail.
            self.wait_for(lambda: len(self.starts()) > before)
            set_limits(BRIEF_SECONDS if failures is None or before < failures else PATIENT_SECONDS)

        if not names:
            yield
            return
        try:
            with mock.patch.object(measure.Server, '__init__', start_noted):
                yield
        finally:
            set_limits(PATIENT_SECONDS)

    @staticmethod
    def wait_for(condition):
        deadline = time.monotonic() + PATIENT_SECONDS
        while not condition() and time.monotonic() < deadline:
            time.sleep(0.01)

    def starts(self):
        """The time, process, port and map of each server that was started."""
        path = self.server / 'starts.txt'
        lines = path.read_text().splitlines() if path.exists() else []
        return [(float(when), int(pid), int(port), name) for when, pid, port, name in map(str.split, lines)]

    def assert_all_ended(self):
        for _, pid, _, _ in self.starts():
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)

    def names(self):
        return sorted(path.name for path in self.out.iterdir() if path.name != '.lock')

    def test_plays_every_game(self):
        status, _, errors = self.play('--maps', 'de_dust2', 'cs_italy', '--games', 3, '--set', 'mp_roundtime=3',
                                      'bot_skill=a b')
        self.assertEqual(status, 0, errors)
        self.assertEqual(self.names(), sorted(f'{name}-{number}.{kind}' for name in ('de_dust2', 'cs_italy')
                                              for number in range(3) for kind in ('log', 'bbplay', 'json')))
        game = json.loads((self.out / 'cs_italy-2.json').read_text())
        self.assertEqual((game['map'], game['minutes'], game['timescale']), ('cs_italy', 1.0, 4.0))
        self.assertGreaterEqual(game['game_seconds'], 60.0)
        # The server's clock, not what is left of its time limit.
        self.assertLess(game['game_seconds'], 1000.0)
        self.assertGreater(game['cpu_seconds'], 0.0)
        self.assertLess(game['cpu_seconds'], 5.0)
        self.assertEqual(game['engine_commit'], '0123456789')
        self.assertRegex(game['commit'] or '0' * 40, r'^[0-9a-f]{40}\+?$')
        self.assertEqual(set(game['files']), {'hlds', 'swds.dylib', 'libSDL3.so.0', 'dlls/mp.dylib',
                                              'botbrain/policy.bbmodel', 'maps/cs_italy.bsp', 'maps/cs_italy.nav',
                                              'game_init.cfg', 'BotProfile.db'})
        self.assertEqual((game['settings']['mp_roundtime'], game['settings']['bot_skill']), ('3', 'a b'))
        self.assertEqual(game['settings']['bot_quota'], '10')
        # No config is left behind, and no server.
        self.assertEqual(list((self.server / 'cstrike').glob('measure-*.cfg')), [])
        self.assert_all_ended()

    @unittest.skipIf(np is None, 'numpy is not installed')
    def test_its_games_count(self):
        self.play('--games', 2)
        people = self.out.parent / 'people.json'
        people.write_text(json.dumps({'version': 1, 'digest': 'a' * 64, 'maps': {}}))
        with mock.patch.object(measure, 'ANALYSIS_LOCK', self.out.parent / 'analysis.lock'):
            status, text, _ = run_tool('report', self.out, '--people', people)
        self.assertEqual(status, 0)
        self.assertNotIn('left out', text)
        self.assertRegex(text, r'games +2 +2\n')

    def test_servers_run_side_by_side_and_start_apart(self):
        began, started, configs = [], [], []
        start = measure.Server.__init__
        play_all = measure.Run.play_all

        def note_begin(run):
            began.append(time.monotonic())
            play_all(run)

        def note(server, folder, port, config, *arguments):
            started.append(time.monotonic())
            configs.append((config, f'measure-{port}-{os.getpid()}.cfg'))
            start(server, folder, port, config, *arguments)

        # Each game lasts longer than all the starts take, so every port gets one.
        with mock.patch.object(measure, 'START_GAP_SECONDS', 0.1), \
                mock.patch.object(measure.Run, 'play_all', note_begin), \
                mock.patch.object(measure.Server, '__init__', note), \
                mock.patch.dict(os.environ, FAKE_HLDS_SPEED='60'):
            status, _, errors = self.play('--games', 4)
        self.assertEqual(status, 0, errors)
        self.assertEqual(sorted(port for _, _, port, _ in self.starts()), sorted(self.ports))
        # Not from one start to the next: a busy machine may begin one late and the next in time.
        for index, when in enumerate(sorted(started)):
            self.assertGreaterEqual(when - began[0], index * 0.1)
        # A run that waits for a port must not change or remove the config of the one that has it.
        for config, expected in configs:
            self.assertEqual(config, expected)

    def test_goes_on_where_it_stopped(self):
        self.play('--games', 2)
        kept = (self.out / 'de_dust2-0.json').stat().st_mtime_ns
        # As a run that was killed leaves them.
        (self.out / 'de_dust2-1.json').unlink()
        (self.out / 'de_dust2-1.part').mkdir()
        (self.out / 'de_dust2-1.part' / 'de_dust2-1.bbplay').write_text('half')
        status, _, errors = self.play('--games', 3)
        self.assertEqual(status, 0, errors)
        self.assertEqual((self.out / 'de_dust2-0.json').stat().st_mtime_ns, kept)
        self.assertEqual(len(self.starts()), 4)
        self.assertEqual(self.names(), sorted(f'de_dust2-{number}.{kind}' for number in range(3)
                                              for kind in ('log', 'bbplay', 'json')))
        self.assertGreater((self.out / 'de_dust2-1.bbplay').stat().st_size, 1000)

    def test_keeps_setups_apart(self):
        self.play()
        for arguments, what in ((('--minutes', 2), 'minutes'), (('--set', 'bot_quota=8'), 'settings'),
                                (('--timescale', 2), 'timescale')):
            status, _, errors = self.play('--games', 2, *arguments)
            self.assertEqual(status, 1)
            self.assertRegex(errors, f'another setup: de_dust2-0 differs in {what}')
        # A changed file and an added one.
        for name in ('cstrike/botbrain/policy.bbmodel', 'cstrike/game_init.cfg', 'cstrike/BotProfile.db', 'swds.dylib',
                     'tier0.dylib'):
            path = self.server / name
            before = path.read_text() if path.exists() else None
            path.write_text('another')
            status, _, errors = self.play('--games', 2)
            self.assertEqual(status, 1, name)
            self.assertRegex(errors, f'another setup: de_dust2-0 differs in \\S*{path.name}\n')
            if before is None:
                path.unlink()
            else:
                path.write_text(before)
        self.assertEqual(len(self.starts()), 1)

    def test_goes_on_with_games_that_lack_a_later_checksum(self):
        self.play()
        path = self.out / 'de_dust2-0.json'
        game = json.loads(path.read_text())
        for name in measure.LATER_FILES:
            del game['files'][name]
        path.write_text(json.dumps(game))
        status, _, errors = self.play('--games', 2)
        self.assertEqual(status, 0, errors)
        second = json.loads((self.out / 'de_dust2-1.json').read_text())
        self.assertLess(set(measure.LATER_FILES), set(second['files']))
        # Not the other way about: a file that the second game had and the server folder lacks is gone.
        (self.server / 'cstrike' / 'BotProfile.db').unlink()
        status, _, errors = self.play('--games', 3)
        self.assertEqual(status, 1)
        self.assertRegex(errors, 'another setup: de_dust2-1 differs in BotProfile.db\n')
        # A game that lacks any other file is of another setup.
        del game['files']['dlls/mp.dylib']
        path.write_text(json.dumps(game))
        status, _, errors = self.play('--games', 3)
        self.assertEqual(status, 1)
        self.assertRegex(errors, 'another setup: de_dust2-0 differs in dlls/mp.dylib\n')

    def test_a_server_folder_that_changes_ends_the_run(self):
        start = measure.Server.__init__
        for name in ('cstrike/dlls/mp.dylib', 'swds.dylib'):
            def change(server, *arguments):
                start(server, *arguments)
                (self.server / name).write_text('a new build')

            with self.subTest(name), mock.patch.object(measure.Server, '__init__', change):
                shutil.rmtree(self.out, ignore_errors=True)
                (self.server / 'starts.txt').unlink(missing_ok=True)
                status, _, errors = self.play('--games', 3, '--ports', self.ports[0])
                self.assertEqual(status, 1)
                self.assertRegex(errors, 'de_dust2-1: .*changed since the run began')
                self.assertEqual(len(self.starts()), 1)
                self.assertIn('de_dust2-0.json', self.names())

    def play_without(self, port, *arguments):
        """Plays while another program takes a port once the run has begun."""
        asked = []

        def port_is_free(each):
            asked.append(each)
            return each != port or asked.count(port) == 1

        with mock.patch.object(measure, 'port_is_free', port_is_free):
            return self.play(*arguments)

    def test_a_port_taken_ends_only_its_own_games(self):
        lost, kept = self.ports[:2]
        status, _, errors = self.play_without(lost, '--games', 4, '--ports', lost, kept)
        self.assertEqual(status, 1)
        self.assertRegex(errors, f'error: every game is finished, but port {lost} was taken')
        self.assertEqual([port for _, _, port, _ in self.starts()], [kept] * 4)
        self.assertEqual(self.names(), sorted(f'de_dust2-{number}.{kind}' for number in range(4)
                                              for kind in ('log', 'bbplay', 'json')))

    def test_tells_of_games_left_when_every_port_is_taken(self):
        lost = self.ports[0]
        status, _, errors = self.play_without(lost, '--games', 2, '--ports', lost)
        self.assertEqual(status, 1)
        self.assertRegex(errors, f'error: 0 games failed and 2 were not begun, and port {lost} was taken')
        self.assertEqual(self.starts(), [])

    def test_a_port_that_servers_never_get_is_taken(self):
        status, _, errors = self.play('--games', 2, '--ports', self.ports[0], mode='port')
        self.assertEqual(status, 1)
        self.assertRegex(errors, f'2 were not begun, and port {self.ports[0]} was taken')
        self.assertEqual(len(self.starts()), 4)

    def test_tries_again_when_a_server_does_not_start(self):
        for mode in ('silent', 'exit', 'port'):
            with self.subTest(mode):
                shutil.rmtree(self.out, ignore_errors=True)
                (self.server / 'starts.txt').unlink(missing_ok=True)
                status, _, errors = self.play(mode=mode, failures=3)
                self.assertEqual(status, 0, errors)
                self.assertEqual(len(self.starts()), 4)
                self.assertIn('try 3 of 4', errors)
                self.assert_all_ended()

    def test_gives_up_after_four_tries(self):
        status, _, errors = self.play('--games', 3, '--ports', self.ports[0], mode='exit')
        self.assertEqual(status, 1)
        self.assertEqual(len(self.starts()), 4)
        self.assertIn('ended with status 3', errors)
        self.assertRegex(errors, r'1 games failed \(de_dust2-0\) and 2 were not begun')
        self.assertEqual(self.names(), ['de_dust2-0.part'])

    def test_a_broken_game_costs_no_other(self):
        for mode, why in (('crash', 'status 4'), ('stall', 'stood still')):
            with self.subTest(mode):
                shutil.rmtree(self.out, ignore_errors=True)
                (self.server / 'starts.txt').unlink(missing_ok=True)
                status, _, errors = self.play('--games', 2, '--ports', self.ports[0], mode=mode, failures=1)
                self.assertEqual(status, 1)
                self.assertRegex(errors, f'de_dust2-0: .*{why}')
                self.assertIn('de_dust2-1.json', self.names())
                self.assertNotIn('de_dust2-0.json', self.names())
                self.assert_all_ended()

    def test_kills_a_server_that_does_not_stop(self):
        begin = time.monotonic()
        status, _, _ = self.play(mode='stubborn')
        self.assertEqual(status, 0)
        # Else it ends by itself after 30 s.
        self.assertLess(time.monotonic() - begin, 15.0)
        self.assert_all_ended()

    def test_stops_a_server_that_ends_by_itself_meanwhile(self):
        config = self.server / 'cstrike/test.cfg'
        config.write_text('')
        with mock.patch.dict(os.environ, FAKE_HLDS_MODE='exit'):
            server = measure.Server(self.server, self.ports[0], config.name, 'de_dust2', 4.0, self.server / 'log')
        deadline = time.monotonic() + 10.0
        state = ''
        # Ended, and nobody has asked for its status yet.
        while not state.startswith('Z') and time.monotonic() < deadline:
            state = subprocess.run(['ps', '-o', 'stat=', '-p', str(server.process.pid)], capture_output=True,
                                   text=True, check=False).stdout.strip()
        self.assertTrue(state.startswith('Z'), state)
        # As if it had ended just after the last look.
        with mock.patch.object(server, 'exits_within', return_value=False):
            server.stop()
        self.assertEqual(server.process.returncode, 3)
        self.assertGreater(server.cpu_seconds, 0.0)

    def test_an_interrupted_run_stops_its_servers(self):
        # A shell starts background programs with it ignored.
        self.addCleanup(signal.signal, signal.SIGINT, signal.signal(signal.SIGINT, signal.default_int_handler))
        interrupted = []
        returned = threading.Event()

        def interrupt():
            self.wait_for(lambda: returned.is_set() or len(self.starts()) == len(self.ports))
            # A run that ended by itself must not have the interrupt reach what follows it.
            if not returned.is_set():
                interrupted.append(time.monotonic())
                # As Ctrl+C does, which only the main thread learns of.
                _thread.interrupt_main()

        interrupter = threading.Thread(target=interrupt)
        interrupter.start()
        self.addCleanup(interrupter.join)
        try:
            with mock.patch.dict(os.environ, FAKE_HLDS_SPEED='1'):
                status, _, errors = self.play('--games', 5)
        finally:
            returned.set()
        self.assertTrue(interrupted, errors)
        self.assertEqual(status, 1)
        self.assertIn('stopped', errors)
        self.assertNotIn('stood still', errors)
        self.assertLess(time.monotonic() - interrupted[0], 15.0)
        self.assertEqual(len(self.starts()), len(self.ports))
        self.assert_all_ended()
        self.assertFalse(list(self.out.glob('*.json')))

    def test_refuses_ports(self):
        with mock.patch.object(measure, 'PORTS', range(27300, 27304)):
            for ports, why in (((27300, 27301, 27302, 27303, 27304), 'at most 4 servers'),
                               ((27299,), 'port 27299 is outside 27300-27303'),
                               ((27304,), 'port 27304 is outside 27300-27303'),
                               ((27300, 27300), 'twice')):
                status, _, errors = self.play('--ports', *ports)
                self.assertEqual(status, 1)
                self.assertIn(why, errors)
        self.assertEqual(self.starts(), [])
        self.assertFalse(self.out.exists())

    def test_refuses_a_busy_port(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as other:
            other.bind(('127.0.0.1', self.ports[2]))
            status, _, errors = self.play()
        self.assertEqual(status, 1)
        self.assertIn(f'port {self.ports[2]} is busy', errors)
        self.assertEqual(self.starts(), [])

    def test_refuses_a_second_run_in_a_folder(self):
        self.out.mkdir()
        with measure.folder_lock(self.out):
            status, _, errors = self.play()
        self.assertEqual(status, 1)
        self.assertIn('another run', errors)

    def test_refuses_settings_and_folders(self):
        for arguments, why in ((('--set', 'bot_quota'), 'not cvar=value'),
                               (('--set', 'a=1"; quit'), 'not cvar=value'),
                               (('--set', 'bot_brain_play=x'), 'the tool itself sets bot_brain_play'),
                               (('--maps', 'de_nuke'), r'de_nuke.bsp is missing'),
                               (('--games', 0), 'above 0')):
            status, _, errors = self.play(*arguments)
            self.assertEqual(status, 1)
            self.assertRegex(errors, why)
        self.assertEqual(self.starts(), [])


if __name__ == '__main__':
    unittest.main()
