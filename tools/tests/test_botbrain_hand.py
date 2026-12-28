"""Check the hand that turns the view: what it is told, what it learns from and that it learns it, on synthetic play."""
import importlib.util
from pathlib import Path
import re
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import botbrain_train as trainer  # noqa: E402

if trainer.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_hand as hands  # noqa: E402
import botbrain_intent as intent  # noqa: E402

np = trainer.np

# Between the decisions of a demo; the hand's steps are shorter.
GAP = 0.043
TURN_RATE = 120.0


def stretch_of(yaw, pitch=None, seen=(), walks_from=0):
    """A life whose view goes as told, its decisions GAP apart, with an enemy in sight at these rows."""
    count = len(yaw)
    pitch = np.zeros(count) if pitch is None else pitch
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    samples['yaw_rate'][:-1], samples['pitch_rate'][:-1] = np.diff(yaw) / GAP, np.diff(pitch) / GAP
    samples['features'][walks_from:, intent.SPEED] = 0.5
    samples['features'][walks_from:, intent.VELOCITY_FORWARD] = 0.4
    samples['features'][walks_from:, intent.VELOCITY_LEFT] = -0.3
    times = 100.0 + np.arange(count) * GAP
    in_sight = np.isin(np.arange(count), seen)
    return intent.Stretch(samples, yaw, pitch, times, in_sight, intent.find_looks(yaw, pitch, times))


def turn_by_turn(rng, looks):
    """Holds a view for about a second, then goes to one 20 to 60 degrees off at TURN_RATE."""
    parts, now = [np.zeros(30)], 0.0
    for _ in range(looks):
        goal = now + rng.choice((-1.0, 1.0)) * rng.uniform(20.0, 60.0)
        way = np.arange(now, goal, np.sign(goal - now) * TURN_RATE * GAP)[1:]
        parts += [way, np.full(rng.integers(12, 40), goal)]
        now = goal
    return np.concatenate(parts)


def flick_by_flick(rng, looks):
    """Holds a view for about a second, then goes to one up to 150 degrees off as fast as people do, the hand slowing
    down on the last third of the way."""
    parts, now = [np.zeros(30)], 0.0
    for _ in range(looks):
        turn = rng.choice((-1.0, 1.0)) * rng.uniform(20.0, 150.0)
        speeds = np.array([0.5, 1.0, 1.0, 0.6, 0.25]) * rng.uniform(0.8, 1.2, 5)
        way = now + turn * np.cumsum(speeds) / speeds.sum()
        now += turn
        parts += [way, np.full(rng.integers(12, 40), now)]
    return np.concatenate(parts)


class HandTest(unittest.TestCase):
    def exactly(self, but=None):
        """What is told of looks is what they were, but for one setting."""
        for name in {'MISS_DEGREES', 'MISS_TIME', 'LAG_SECONDS'} - {but}:
            patch = mock.patch.object(hands, name, 0.0)
            patch.start()
            self.addCleanup(patch.stop)

    def test_rates_are_drawn_within_their_bins(self):
        rng = np.random.default_rng(1)
        bins = rng.integers(0, hands.BINS, 2000)
        rates = hands.rate_in(bins, rng.random(2000))
        np.testing.assert_array_equal(hands.rate_bin(rates), bins)
        self.assertTrue(np.all(rates[bins == hands.ZERO_BIN] == 0.0))
        self.assertLessEqual(np.abs(rates).max(), hands.MAX_RATE)
        logits = np.log(np.tile([0.2, 0.0001, 0.8], (4000, 1)))
        drawn = np.bincount(hands.draw_bins(logits, rng.random(4000)), minlength=3) / 4000.0
        np.testing.assert_allclose(drawn, [0.2, 0.0, 0.8], atol=0.03)

    def test_a_hand_remembers_how_it_turned(self):
        memory = hands.Hands(2)
        for _ in range(8):
            memory.moved(np.array([[0.0, 30.0], [1.0, -1.0]]))
        np.testing.assert_allclose(memory.still, [[0.25, 0.0, 0.0], [0.25, 0.25, 0.25]])
        memory.moved(np.array([[50.0, 0.0], [0.0, 0.0]]))
        np.testing.assert_allclose(memory.rates[0, :2], [[50.0, 0.0], [0.0, 30.0]])
        np.testing.assert_allclose(memory.still[0], [0.0, hands.STEP, 0.0])
        self.assertTrue(np.all(memory.busy[1] == 0.0) and np.all(memory.busy[0] > 0.0))

    def test_the_server_has_a_table_of_the_rates_drawn_now(self):
        """intent_tests.cpp holds the server to that table, so both would else drift apart unseen."""
        native = ROOT / 'tests/native/botbrain'
        spec = importlib.util.spec_from_file_location('make_intent_table', native / 'make_intent_table.py')
        maker = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(maker)
        table = re.search(r'WantedHandRates\[\d+\]\[2\] = \{(.*?)\n\};', (native / 'intent_table.h').read_text(), re.S)
        numbers = [float(number) for number in re.findall(r'-?\d+\.\d+', table[1])]
        np.testing.assert_allclose(maker.hand_rates(), np.reshape(numbers, (-1, 2)), atol=0.1)

    def test_the_pitch_is_drawn_knowing_the_yaw(self):
        def network(inputs, first_told, odds):
            """Odds that are the same for all, and a certain choice of the bin told in the inputs from first_told on."""
            made = trainer.Network([inputs, hands.BINS], np.random.default_rng(1))
            made.weights[0][:], made.biases[0][:] = 0.0, 0.0
            if first_told is not None:
                made.weights[0][:, first_told:first_told + hands.BINS] = odds * np.eye(hands.BINS)
            return made, trainer.Standardizer(np.zeros(inputs), np.ones(inputs))

        certain, count = 50.0, 500
        hand = hands.HandModel(network(hands.INPUTS, None, 0.0),
                               network(hands.INPUTS + hands.BINS, hands.INPUTS, certain))
        rates = hand.draw(np.zeros((count, hands.INPUTS), np.float32), np.random.default_rng(2))
        bins = hands.rate_bin(rates)
        self.assertGreater(len(np.unique(bins[:, 0])), hands.BINS // 2)
        np.testing.assert_array_equal(bins[:, 0], bins[:, 1])

    def test_the_mirror_image_of_a_turn_has_the_mirrored_inputs(self):
        rng = np.random.default_rng(2)
        count, turn = 40, np.array([-1.0, 1.0])
        memory, other = hands.Hands(count), hands.Hands(count)
        for _ in range(6):
            rates = rng.normal(0.0, 60.0, (count, 2))
            memory.moved(rates)
            other.moved(rates * turn)
        way, motion = rng.normal(0.0, 20.0, (count, 2)), rng.normal(0.0, 100.0, (count, 3))
        turning = hands.Turning(way, rng.random(count), rng.random(count) - 0.3, rng.random(count) * 50.0, motion)
        inputs = hands.hand_inputs(memory, turning)
        self.assertEqual(inputs.shape, (count, hands.INPUTS))
        turned = hands.hand_inputs(other, turning._replace(way=way * turn, motion=motion * [1.0, 1.0, -1.0]))
        np.testing.assert_allclose(turned, hands.mirrored(inputs), atol=1e-6)
        self.assertFalse(np.allclose(turned, inputs))

    def test_a_lane_has_the_steps_of_the_recorded_view(self):
        self.exactly()
        yaw = np.concatenate([np.zeros(60), np.arange(1, 10) * 5.0, np.full(60, 50.0)])
        lane = hands.lane_of(stretch_of(yaw, 0.1 * yaw), np.random.default_rng(3))
        # No angle is lost between decisions of another length.
        np.testing.assert_allclose((lane.rates * hands.STEP).sum(axis=0), [50.0, 5.0], atol=0.01)
        turning = np.flatnonzero(np.abs(lane.rates[:, 0]) > hands.EDGES[0])
        first, last = turning[0], turning[-1]
        np.testing.assert_allclose(lane.way[[first - 2, first + 1], 0], [0.0, 50.0], atol=6.0)
        np.testing.assert_allclose(lane.way[-1], 0.0, atol=0.01)
        self.assertAlmostEqual(lane.since[first + 2], 2.0 * hands.STEP, delta=1.5 * GAP)
        self.assertAlmostEqual(lane.until[first + 2], (last - first - 2) * hands.STEP, delta=2.5 * GAP)
        self.assertTrue(np.all(lane.until[last + 4:] == 0.0) and np.all(lane.until[:first - 3] == 0.0))
        self.assertAlmostEqual(lane.size[last], np.hypot(50.0, 5.0), delta=0.5)
        np.testing.assert_allclose(lane.motion[0], [125.0, 100.0, -75.0], atol=0.1)

    def test_nothing_is_learned_near_enemies_or_before_the_first_step(self):
        self.exactly()
        seen, walks = 100, 40
        lane = hands.lane_of(stretch_of(np.zeros(200), seen=[seen], walks_from=walks), np.random.default_rng(4))
        at = np.arange(len(lane.learned)) * hands.STEP
        expected = (at > walks * GAP) & ((at < seen * GAP) | (at > seen * GAP + hands.PAUSE_SECONDS))
        self.assertLess(np.count_nonzero(lane.learned != expected), 8)
        self.assertIsNone(hands.lane_of(stretch_of(np.zeros(200), walks_from=200), np.random.default_rng(4)))

    def test_a_swing_out_and_back_is_no_turn_to_a_look(self):
        self.exactly()
        out = np.concatenate([np.arange(1, 9) * 8.0, 64.0 - np.arange(1, 7) * 8.0])
        for way, share in ((np.linspace(0.0, 16.0, 16)[1:-1], 0.0), (out, 1.0)):
            yaw = np.concatenate([np.zeros(60), way, np.full(60, 16.0)])
            lane = hands.lane_of(stretch_of(yaw), np.random.default_rng(5))
            turning = np.abs(lane.rates[:, 0]) > hands.EDGES[0]
            self.assertAlmostEqual(np.mean(~lane.learned[turning]), share, delta=0.15)
            self.assertTrue(lane.learned[:40].all() and lane.learned[-20:].all())

    def test_the_end_told_misses_that_of_the_look_once(self):
        misses = []
        for seed in range(200):
            lane = hands.lane_of(stretch_of(np.zeros(100)), np.random.default_rng(seed))
            self.assertLess(np.ptp(lane.way, axis=0).max(), 1e-6)
            misses.append(lane.way[0])
        np.testing.assert_allclose(np.std(misses, axis=0), hands.MISS_DEGREES, rtol=0.15)

    def lanes_of_one_turn(self, setting):
        """Lanes of a turn from 0 to 50 degrees, each told by chance as the setting says, and as it was."""
        yaw = np.concatenate([np.zeros(60), np.arange(1, 10) * 5.0, np.full(60, 50.0)])
        for seed in range(200):
            with mock.patch.object(hands, setting, 0.0):
                exact = hands.lane_of(stretch_of(yaw), np.random.default_rng(seed))
            yield hands.lane_of(stretch_of(yaw), np.random.default_rng(seed)), exact

    def test_a_look_is_told_of_a_little_before_the_view_sets_out(self):
        self.exactly(but='LAG_SECONDS')
        lags = []
        for lane, exact in self.lanes_of_one_turn('LAG_SECONDS'):
            turned = exact.since < 1.0
            lag = lane.since[turned] - exact.since[turned]
            self.assertLess(np.ptp(lag), 1e-4)
            lags.append(lag[0])
            # The turn that is told of is as long, so it should be over sooner by as much.
            turning = lane.until[turned] > 0.0
            np.testing.assert_allclose((exact.until - lane.until)[turned][turning], lags[-1], atol=1e-4)
            # And the way is that to the new look from then on.
            told = lane.since < 1.0
            np.testing.assert_array_equal(np.abs(lane.way[:, 0] - exact.way[:, 0]) > 1.0, told & ~turned)
        self.assertGreaterEqual(min(lags), 0.0)
        self.assertLessEqual(max(lags), hands.LAG_SECONDS + 1e-4)
        self.assertAlmostEqual(np.mean(lags), 0.5 * hands.LAG_SECONDS, delta=0.1 * hands.LAG_SECONDS)
        self.assertAlmostEqual(np.std(lags), hands.LAG_SECONDS / 12.0 ** 0.5, delta=0.1 * hands.LAG_SECONDS)

    def test_the_time_told_for_a_turn_is_off_by_a_share_of_it(self):
        self.exactly(but='MISS_TIME')
        shares = []
        for lane, exact in self.lanes_of_one_turn('MISS_TIME'):
            np.testing.assert_array_equal(lane.since, exact.since)
            first = np.flatnonzero(exact.until > 0.0)[0]
            shares.append(np.log((lane.until + lane.since)[first] / (exact.until + exact.since)[first]))
        self.assertAlmostEqual(np.mean(shares), 0.0, delta=0.2 * hands.MISS_TIME)
        np.testing.assert_allclose(np.std(shares), hands.MISS_TIME, rtol=0.15)

    def test_a_hand_turns_as_the_people_it_learned_from(self):
        rng = np.random.default_rng(6)
        stretches = [stretch_of(turn_by_turn(rng, 12)) for _ in range(60)]
        training = hands.HandTraining(hidden=(48,), steps=2500, batch=256, learning_rate=5e-3)
        said = []
        hand = hands.train_hand(iter(stretches), rng, training, keep=1.0, log=said.append)
        # The steps learned from, those of braking, and the two networks.
        self.assertEqual(len(said), 4)
        count, goal = 200, 40.0
        memory, yaw = hands.Hands(count), np.zeros(count)
        rates = []
        for step in range(48):
            since = np.full(count, step * hands.STEP)
            way = np.stack([goal - yaw, np.zeros(count)], axis=1)
            until = np.maximum(goal / TURN_RATE - since, 0.0)
            turning = hands.Turning(way, since, until, np.full(count, goal), np.tile([125.0, 100.0, -75.0], (count, 1)))
            drawn = hand.draw(hands.hand_inputs(memory, turning), rng)
            memory.moved(drawn)
            yaw += drawn[:, 0] * hands.STEP
            rates.append(drawn)
        rates = np.array(rates)
        # It comes there at their pace and then rests; they never looked up or down.
        self.assertLess(np.median(np.abs(yaw - goal)), 3.0)
        self.assertAlmostEqual(np.median(rates[4:8, :, 0]), TURN_RATE, delta=25.0)
        self.assertGreater(np.mean(rates[-10:, :, 0] == 0.0), 0.9)
        self.assertGreater(np.mean(rates[:, :, 1] == 0.0), 0.98)

    def test_a_hand_brakes_as_people_do_when_it_ran_past_the_end(self):
        """People hardly ever do, so nothing else teaches it: bots' hands went faster still, and all the way round."""
        rng = np.random.default_rng(8)
        lanes = [hands.lane_of(stretch_of(flick_by_flick(rng, 12)), rng) for _ in range(80)]
        plain = hands.examples(lanes[:60], 1.0, rng)
        braking = hands.examples([hands.braking_of(lane, rng) for lane in lanes[:60]], 1.0, rng)
        others = hands.examples([hands.braking_of(lane, rng) for lane in lanes[60:]], 1.0, rng)
        training = hands.HandTraining(hidden=(32,), steps=1500, batch=256, learning_rate=5e-3)
        # The last yaw rate as hand_inputs() tells it, and the share of it that is left after a step.
        last = 2 * len(hands.WAY_DEGREES)
        fast = np.abs(others[0][:, last]) > np.abs(others[0][:, last]).mean()
        inputs, left = others[0][fast], []
        speed = np.abs(hands.rate_in(others[1][fast, 0], np.full(fast.sum(), 0.5))).mean()
        for lesson in (braking, None):
            hand = hands.fit_hand(*plain, training, np.random.default_rng(9), log=lambda line: None, braking=lesson)
            drawn = hand.draw(inputs, np.random.default_rng(10))[:, 0]
            left.append(np.mean(drawn * np.sign(inputs[:, last])) / speed)
        self.assertAlmostEqual(left[0], 1.0, delta=0.15)
        self.assertGreater(abs(left[1] - 1.0), 2.0 * abs(left[0] - 1.0) + 0.1)

    def test_braking_is_told_of_an_end_behind(self):
        self.exactly()
        rng = np.random.default_rng(11)
        lanes = [hands.lane_of(stretch_of(flick_by_flick(rng, 12)), rng) for _ in range(20)]
        behind, soon = [], []
        for lane in lanes:
            brakes = hands.braking_of(lane, rng)
            chosen = brakes.learned
            last = np.concatenate([[0.0], lane.rates[:-1, 0]])
            self.assertGreater(chosen.sum(), 10)
            # Only steps in which a fast turn that is learned slows down near its end.
            self.assertTrue(np.all(lane.learned[chosen]))
            self.assertTrue(np.all(np.abs(lane.rates[chosen, 0]) < hands.BRAKING_LEFT * np.abs(last[chosen])))
            self.assertTrue(np.all(np.abs(last[chosen]) > hands.BRAKING_RATE))
            self.assertTrue(np.all(np.abs(lane.way[chosen, 0])
                                   <= np.maximum(hands.BRAKING_DEGREES, hands.BRAKING_SECONDS * np.abs(last[chosen]))))
            behind.append(-brakes.way[chosen, 0] * np.sign(last[chosen]))
            soon.append(brakes.until[chosen])
            # How they turned stays, and so does all that is told of the other steps.
            np.testing.assert_array_equal(brakes.rates, lane.rates)
            np.testing.assert_array_equal(brakes.way[~chosen], lane.way[~chosen])
            np.testing.assert_array_equal(brakes.way[:, 1], lane.way[:, 1])
        behind, soon = np.concatenate(behind), np.concatenate(soon)
        self.assertGreaterEqual(behind.min(), hands.PASSED_DEGREES[0] - 1e-3)
        self.assertLessEqual(behind.max(), hands.PASSED_DEGREES[1] + 1e-3)
        self.assertAlmostEqual(np.mean(soon == 0.0), 0.5, delta=0.1)
        self.assertLessEqual(soon.max(), hands.PASSED_SECONDS)

    def test_turning_away_from_the_end_is_not_learned(self):
        """Swings back on the way to a look: from them hands learned to go on away from its end, ever faster."""
        self.exactly()
        way = np.concatenate([np.arange(1, 6) * 12.0, 60.0 - np.arange(1, 5) * 12.0, 12.0 + np.arange(1, 8) * 12.0])
        for side in (-1.0, 1.0):
            yaw = side * np.concatenate([np.zeros(60), way, np.full(60, 100.0)])
            lane = hands.lane_of(stretch_of(yaw), np.random.default_rng(12))
            away = -side * lane.rates[:, 0] > 200.0
            self.assertGreater(away.sum(), 3)
            self.assertFalse(lane.learned[away].any())
            self.assertGreater(lane.learned[side * lane.rates[:, 0] >= 0.0].mean(), 0.98)

    def test_people_who_only_stand_teach_nothing(self):
        with self.assertRaises(SystemExit):
            hands.train_hand([stretch_of(np.zeros(100), walks_from=100)], np.random.default_rng(7))


if __name__ == '__main__':
    unittest.main()
