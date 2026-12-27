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
                     'standing, no enemy', 'moving backwards'):
            self.assertEqual(found[name], 0, name)
        self.assertEqual(found['speed, no enemy'], 250)
        self.assertIsNone(found['view bursts, standing'])
        self.assertIsNone(found['first sight, median'])
        self.assertIsNone(found['firing, over 1200 units'])

    def test_standing_goes_by_when_an_enemy_was_seen(self):
        made = rows(4000)
        made['enemyVisible'][1:1001] = 1
        made['enemyDistance'][1:1001] = 1300 / tells.DISTANCE_SCALE
        made['buttons'][1:501] = tells.ATTACK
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
