import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

try:
    import numpy as np

    import botbrain_detect as detect
    import botbrain_tells as tells
except ModuleNotFoundError as missing:
    if missing.name != 'numpy':
        raise
    raise unittest.SkipTest('numpy is not installed')

START = detect.GAME_START_SECONDS
# The bits of ActionAttack and ActionDuck in src/botbrain/features.h and the scales of features.cpp, written out: taken
# from the tool, a wrong one would agree with itself.
ATTACK = 1
DUCK = 8
ANGLE_SCALE = 180
PITCH_SCALE = 90
DISTANCE_SCALE = 1024


def rows(count):
    """A player running forward over open ground, after the game's start, with no enemy about."""
    made = np.zeros(count + 1, [(name, '<f4') for name in detect.PLAY_COLUMNS])
    made['time'][1:] = START + 1 + np.arange(count) * detect.PLAY_SPACING
    made['episode'][0] = -1
    for name, value in (('entity', 1), ('onGround', 1), ('speed', 250), ('velForward', 250), ('forward', 1)):
        made[name][1:] = value
    return made


class SwingTests(unittest.TestCase):
    def test_a_swing_answers_only_one_the_other_way(self):
        # 3 rows of 4 degrees each way, with a rest too short to end the exchange.
        turn = np.array([4] * 3 + [0] * 2 + [-4] * 3 + [-0.01] + [4] * 3) / detect.PLAY_SPACING
        self.assertEqual(tells.swings(turn, 5).tolist(), [5, 9])
        self.assertEqual(tells.swings(turn, 13).tolist(), [])
        self.assertEqual(tells.swings(np.abs(turn), 5).tolist(), [])

    def test_a_long_rest_ends_the_exchange(self):
        turn = np.array([4] * 3 + [0] * (tells.SWING_PAUSE + 1) + [-4] * 3) / detect.PLAY_SPACING
        self.assertEqual(tells.swings(turn, 5).tolist(), [])

    def test_a_burst_is_many_swings_within_a_second(self):
        self.assertEqual(tells.bursts(np.array([0, 5, 10, 15, 20]), 4).tolist(), [0])
        self.assertEqual(tells.bursts(np.array([0, 12, 24, 36]), 4).tolist(), [])
        self.assertEqual(tells.bursts(np.array([0, 5, 10, 15, 100, 105, 110, 115]), 4).tolist(), [0, 100])


class KeyTests(unittest.TestCase):
    def test_a_key_that_goes_back_at_once(self):
        keys = np.array([1] * 5 + [0] * 3 + [1] * 5 + [0] * 20 + [1] * 5 + [-1] * 2)
        # Let go for 3 rows, then pressed for only 5; the long rest is no return.
        self.assertEqual(tells.returns(keys, 11).tolist(), [8, 13])
        self.assertEqual(tells.returns(np.ones(9), 11).tolist(), [])

    def test_a_key_that_turns_into_its_opposite(self):
        keys = np.array([1] * 3 + [-1] * 3 + [0] * 4 + [1] * 3 + [0] * 9 + [-1] * 3 + [0] * 2 + [-1])
        self.assertEqual(tells.flips(keys, 7).tolist(), [3, 10])
        self.assertEqual(tells.flips(np.zeros(9), 7).tolist(), [])


class CountTests(unittest.TestCase):
    def test_a_steady_player_has_none(self):
        found = tells.count(rows(1000))
        for name in ('view bursts, moving', 'view back and forth', 'go-stop-go', 'forward to back', 'left-right-left',
                     'standing, no enemy', 'moving backwards', 'crouch presses, no enemy'):
            self.assertEqual(found[name], 0, name)
        self.assertEqual(found['speed, no enemy'], 250)
        self.assertIsNone(found['view bursts, standing'])
        for name in ('first sight, median', 'firing at first sight', 'first sight to first shot',
                     'aim off at first shot'):
            self.assertIsNone(found[name], name)
        self.assertIsNone(found['firing, over 1200 units'])

    def test_standing_goes_by_when_an_enemy_was_seen(self):
        made = rows(4000)
        made['enemyVisible'][1:1001] = 1
        made['enemyDistance'][1:1001] = 1300 / DISTANCE_SCALE
        made['buttons'][1:501] = ATTACK
        made['speed'][1:1001] = 0
        found = tells.count(made)
        self.assertEqual(found['standing, enemy in sight'], 100)
        self.assertEqual(found['standing, no enemy'], 0)
        self.assertEqual(found['firing, over 1200 units'], 50)
        # A single stretch of 5 s is too little to say anything.
        self.assertIsNone(found['standing, enemy just gone'])

    def test_sights_after_a_second_without_an_enemy(self):
        made = rows(4000)
        for index, first in enumerate(range(100, 700, 100)):
            made['enemyVisible'][first:first + 10] = 1
            # Seen again too soon to count.
            made['enemyVisible'][first + 15:first + 20] = 1
            made['enemyYaw'][first] = (-1) ** index * (0.5 if index < 3 else 0.05)
            made['enemyYaw'][first + 15] = 1
        found = tells.count(made)
        self.assertAlmostEqual(found['first sight, over 45 deg'], 50)
        self.assertAlmostEqual(found['first sight, median'], 0.275 * 180, 3)

    def test_the_first_shot_after_a_first_sight(self):
        made = rows(4000)
        made['enemyDistance'] = 1000 / DISTANCE_SCALE
        spacing = detect.PLAY_SPACING
        for index, first in enumerate(range(100, 1600, 100)):
            made['enemyVisible'][first:first + 60] = 1
            # The head is 3 deg to a side and 4 below at the shot's row, and nowhere near elsewhere.
            shot = first + 5 + index % 3
            made['enemyYaw'][first:first + 60] = 40 / ANGLE_SCALE
            made['enemyYaw'][shot:shot + 2] = 3 / ANGLE_SCALE
            made['enemyPitch'][shot:shot + 2] = 4 / PITCH_SCALE
            # A second burst is no first shot.
            made['buttons'][shot:shot + 3] = ATTACK
            made['buttons'][first + 30:first + 40] = ATTACK
        found = tells.count(made)
        self.assertAlmostEqual(found['first sight to first shot'], 6 * spacing, 3)
        self.assertAlmostEqual(found['aim off at first shot'], np.radians(5) * 1000, 3)
        # The same angle is twice as far beside a head twice as far away.
        made['enemyDistance'] *= 2
        self.assertAlmostEqual(tells.count(made)['aim off at first shot'], np.radians(5) * 2000, 3)
        self.assertEqual(found['firing at first sight'], 0)

    def test_a_trigger_held_at_first_sight_answers_nothing(self):
        made = rows(4000)
        for index, first in enumerate(range(100, 1100, 100)):
            made['enemyVisible'][first:first + 60] = 1
            made['buttons'][first + 10:first + 20] = ATTACK
            if index < 4:
                made['buttons'][first - 1:first + 3] = ATTACK
        found = tells.count(made)
        self.assertEqual(found['firing at first sight'], 40)
        self.assertAlmostEqual(found['first sight to first shot'], 10 * detect.PLAY_SPACING, 3)
        # The least that makes a median is five shots.
        made['buttons'][499] = ATTACK
        found = tells.count(made)
        self.assertEqual(found['firing at first sight'], 50)
        self.assertAlmostEqual(found['first sight to first shot'], 10 * detect.PLAY_SPACING, 3)
        made['buttons'][599] = ATTACK
        found = tells.count(made)
        self.assertIsNone(found['first sight to first shot'])
        self.assertIsNone(found['aim off at first shot'])

    def test_which_shots_answer_a_sight(self):
        run = rows(200)[1:]
        seen = np.zeros(200, bool)
        seen[50:60] = True
        seen[70:] = True
        within = round(2.0 / detect.PLAY_SPACING)
        for row, answers in ((50, True), (59, True), (60, False), (70, True), (50 + within, True),
                             (51 + within, False)):
            fire = np.zeros(200, bool)
            fire[row] = True
            # While he was out of sight the first shot was at nobody, whatever comes later.
            fire[150] = True
            found = tells.first_shot(run, 50, seen, fire)
            self.assertEqual(found is not None, answers, row)
            if answers:
                self.assertAlmostEqual(found[0], (row - 50) * detect.PLAY_SPACING, 3)

    def test_a_shot_is_aimed_halfway_to_the_next_row(self):
        run = rows(10)[1:]
        run['enemyDistance'] = 200 / DISTANCE_SCALE
        fire = np.arange(10) >= 4
        seen = np.ones(10, bool)
        for yaw, following, off in ((6, 2, 4), (3, -3, 0), (179, -179, 180)):
            run['enemyYaw'][4] = yaw / ANGLE_SCALE
            run['enemyYaw'][5] = following / ANGLE_SCALE
            self.assertAlmostEqual(tells.first_shot(run, 0, seen, fire)[1], np.radians(off) * 200, 3)
        # With the enemy gone by the next row, or no row after it, only the shot's own row tells.
        seen[5] = False
        self.assertAlmostEqual(tells.first_shot(run, 0, seen, fire)[1], np.radians(179) * 200, 3)
        self.assertAlmostEqual(tells.first_shot(run[:5], 0, seen[:5], fire[:5])[1], np.radians(179) * 200, 3)

    def test_a_shot_is_not_aimed_between_two_enemies(self):
        fire = np.arange(10) >= 4
        seen = np.ones(10, bool)
        # The next row's angle and distance and how far the view turned to it, and the angle the shot is aimed off by.
        for case, following, distance, turned, off in (('the view turned', -34, 1000, 40, 14),
                                                       ('another to the side', -34, 1000, 0, 6),
                                                       ('the view turned the other way', -34, 1000, -40, 6),
                                                       ('he came nearer', 2, 980, 4, 4),
                                                       ('another nearer', 2, 900, 4, 6)):
            run = rows(10)[1:]
            run['enemyDistance'] = 1000 / DISTANCE_SCALE
            run['enemyYaw'][4] = 6 / ANGLE_SCALE
            run['enemyYaw'][5] = following / ANGLE_SCALE
            run['enemyDistance'][5] = distance / DISTANCE_SCALE
            run['yawRate'][4] = turned / detect.PLAY_SPACING
            self.assertAlmostEqual(tells.first_shot(run, 0, seen, fire)[1], np.radians(off) * 1000, 2, case)

    def test_crouch_presses_without_an_enemy(self):
        made = rows(2800)
        # Held for long, it goes down once.
        for first in range(1000, 1100, 10):
            made['buttons'][first:first + 5] = DUCK
        made['buttons'][1200:1400] = DUCK + ATTACK
        found = tells.count(made)
        self.assertAlmostEqual(found['crouch presses, no enemy'], 11 / (2800 * detect.PLAY_SPACING / 60), 4)
        # Seen just before, only the last counts: 5 s are 116 rows.
        made['enemyVisible'][990:1000] = 1
        found = tells.count(made)
        self.assertAlmostEqual(found['crouch presses, no enemy'], 1 / ((2800 - 126) * detect.PLAY_SPACING / 60), 4)

    def test_looks_held(self):
        made = rows(3000)
        made['yawRate'][1:] = 30
        # 100 rows in a rest of 4.3 s, a tremor too slow to end it, and 500 in rests of 0.43 s.
        made['yawRate'][1001:1101] = 1
        for first in range(1200, 2200, 20):
            made['yawRate'][first:first + 10] = 0
        self.assertAlmostEqual(tells.count(made)['looks held over 2 s'], 100 * 100 / 600, 4)
        # Up and down is a turn too: it leaves rests of 1.7 and 2.5 s.
        made['pitchRate'][1041] = -30
        self.assertAlmostEqual(tells.count(made)['looks held over 2 s'], 100 * 59 / 599, 4)
        made['pitchRate'][1041] = 0
        # With an enemy in sight until just before it, its first half second and a row, 12 rows, do not count.
        made['enemyVisible'][991:1001] = 1
        self.assertAlmostEqual(tells.count(made)['looks held over 2 s'], 100 * 88 / 588, 4)
        # Nor does a rest count with an enemy about.
        made['enemyVisible'][1001:1101] = 1
        self.assertEqual(tells.count(made)['looks held over 2 s'], 0)

    def test_stretches(self):
        self.assertEqual(tells.stretches(np.array([1, 1, 0, 1, 0, 0, 1, 1, 1], bool)).tolist(), [2, 1, 3])
        self.assertEqual(tells.stretches(np.zeros(4, bool)).tolist(), [])

    def test_backwards_is_against_the_view(self):
        made = rows(1000)
        made['velForward'][1:251] = -250
        self.assertAlmostEqual(tells.count(made)['moving backwards'], 25)

    def test_summary(self):
        found = tells.summary([{'a': 1.0}, {'a': None}, {'a': 3.0}], 'a')
        self.assertEqual((found['mean'], found['recordings']), (2, 2))
        self.assertIsNone(tells.summary([{'a': None}], 'a'))


if __name__ == '__main__':
    unittest.main()
