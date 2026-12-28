"""Check the bot brain fine-tuner's rollout reading, advantages and gradients."""
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import re
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_rates as rates  # noqa: E402
import botbrain_rl as rl  # noqa: E402
import botbrain_train as trainer  # noqa: E402
from test_botbrain_train import training_bytes  # noqa: E402

np = trainer.np


def rollout_bytes(records):
    """A .bbroll file as the bot brain library writes it."""
    header = bytearray(rl.ROLLOUT_HEADER_BYTES)
    header[:8] = rl.ROLLOUT_MAGIC
    struct.pack_into('<6If', header, 8, rl.ROLLOUT_VERSION, rl.ROLLOUT_HEADER_BYTES, trainer.FEATURE_VERSION,
                     trainer.FEATURE_COUNT, trainer.OUTPUT_COUNT, rl.rollout_dtype().itemsize, 1.0 / 32.0)
    return bytes(header) + records.tobytes()


def random_records(rng, count):
    records = np.zeros(count, rl.rollout_dtype())
    records['features'] = rng.standard_normal((count, trainer.FEATURE_COUNT)).astype(np.float16)
    records['offsets'] = (rng.standard_normal((count, trainer.OUTPUT_COUNT)) * 0.5).astype(np.float16)
    records['temperature'] = rng.uniform(0.7, 1.0, count)
    records['yaw_bin'] = rng.integers(0, trainer.RATE_BIN_COUNT, count)
    records['pitch_bin'] = rng.integers(0, trainer.RATE_BIN_COUNT, count)
    records['forward'] = rng.integers(0, trainer.MOVE_CLASS_COUNT, count)
    records['side'] = rng.integers(0, trainer.MOVE_CLASS_COUNT, count)
    records['walk'] = rng.integers(0, 2, count)
    records['buttons'] = rng.integers(0, 1 << trainer.BUTTON_COUNT, count)
    records['overruled'] = rng.integers(0, 16, count)
    records['flags'] = rng.integers(0, 4, count)
    return records


def rule_samples_with_speed(rng, count, speed):
    """Demo decisions of players moving at about the given standardized speed."""
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    samples['features'] = rng.standard_normal((count, trainer.FEATURE_COUNT)).astype(np.float16)
    samples['features'][:, 3] = rng.normal(speed, 1.0, count).astype(np.float16)
    return samples


@unittest.skipIf(np is None, 'numpy is not installed')
class FineTunerTest(unittest.TestCase):
    def test_reads_rollouts_in_episode_order_and_drops_a_cut_record(self):
        records = np.zeros(4, rl.rollout_dtype())
        records['episode'] = [1, 0, 1, 0]
        records['time'] = [2.0, 1.0, 1.0, 2.0]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'a.bbroll'
            path.write_bytes(rollout_bytes(records) + b'\0' * 10)
            with redirect_stdout(io.StringIO()):
                ordered, key = rl.read_rollouts(rl.expand_rollout_paths([directory]), log=lambda _: None)
            self.assertEqual(list(ordered['episode']), [0, 0, 1, 1])
            self.assertEqual(list(ordered['time']), [1.0, 2.0, 1.0, 2.0])
            self.assertEqual(len(np.unique(key)), 2)
            other = bytearray(rollout_bytes(records))
            struct.pack_into('<I', other, 16, trainer.FEATURE_VERSION + 1)
            path.write_bytes(bytes(other))
            with self.assertRaises(ValueError):
                rl.read_rollout(path)

    def test_advantages_end_episodes_and_bootstrap_cut_ones(self):
        values = np.array([0.5, 0.25, 1.0, 2.0])
        rewards = np.array([0.0, 1.0, 0.0, 0.0])
        key = np.array([0, 0, 1, 1], np.uint64)
        ends = np.array([False, True, False, False])
        gamma, lam = 0.5, 0.5
        advantage, returns = rl.advantages(values, rewards, key, ends, gamma, lam)
        # Episode 0 ends with its second decision; episode 1 is cut short
        # and its last value stands for what would follow.
        second = 1.0 - 0.25
        first = (0.0 + gamma * 0.25 - 0.5) + gamma * lam * second
        last = gamma * 2.0 - 2.0
        third = (gamma * 2.0 - 1.0) + gamma * lam * last
        self.assertTrue(np.allclose(advantage, [first, second, third, last]))
        self.assertTrue(np.allclose(returns, advantage + values))

    def test_gradients_match_finite_differences(self):
        rng = np.random.default_rng(3)
        records = random_records(rng, 6)
        mask = rl.masks(records)
        logits = rng.standard_normal((len(records), trainer.OUTPUT_COUNT))
        reference = rl.Heads(rng.standard_normal(logits.shape), records['offsets'].astype(np.float64),
                             records['temperature'].astype(np.float64))
        weights = {group: rng.standard_normal(len(records)) for group in rl.GROUPS}

        def objective(values):
            heads = rl.Heads(values, records['offsets'].astype(np.float64), records['temperature'].astype(np.float64))
            log_prob, gradients = heads.log_probabilities(records, mask)
            kl, kl_gradient = heads.kl(reference)
            total = sum(float((weights[group] * log_prob[group]).sum()) for group in rl.GROUPS) + float(kl.sum())
            gradient = sum(gradients[group] * weights[group][:, None] for group in rl.GROUPS) + kl_gradient
            return total, gradient * heads.scale

        _, analytic = objective(logits)
        step = 1e-6
        for row, column in ((0, 3), (1, trainer.OUTPUT_PITCH + 2), (2, trainer.OUTPUT_FORWARD + 1),
                            (3, trainer.OUTPUT_WALK), (4, trainer.OUTPUT_BUTTONS), (5, trainer.OUTPUT_BUTTONS + 3)):
            plus = logits.copy()
            plus[row, column] += step
            minus = logits.copy()
            minus[row, column] -= step
            numeric = (objective(plus)[0] - objective(minus)[0]) / (2.0 * step)
            self.assertAlmostEqual(analytic[row, column], numeric, places=5)

    def test_all_heads_at_once_say_what_each_does_alone(self):
        rng = np.random.default_rng(42)
        records = random_records(rng, 40)
        mask = rl.masks(records)
        heads, reference = (rl.Heads(2.0 * rng.standard_normal((len(records), trainer.OUTPUT_COUNT)),
                                     records['offsets'].astype(np.float64), records['temperature'].astype(np.float64))
                            for _ in range(2))
        drawn = {start: (start + np.arange(size), records[name], group)
                 for name, start, size, group in rl.Heads.CATEGORICAL}
        drawn[trainer.OUTPUT_WALK] = None, records['walk'], 'move'
        for button, group in rl.BUTTON_GROUPS.items():
            drawn[trainer.OUTPUT_BUTTONS + button] = None, (records['buttons'] >> button) & 1, group

        def chances(values, first, columns):
            """Of the classes of a head, or of a flag not set and set."""
            odds = np.exp(values[:, columns] if columns is not None
                          else np.stack([np.zeros(len(values)), values[:, first]], axis=1))
            return odds / odds.sum(axis=1, keepdims=True)

        log_prob, slopes = heads.log_probabilities(records, mask)
        parts, kl_slope = heads.kl_by_part(reference)
        self.assertEqual(set(parts), set(drawn))
        wanted = {group: np.zeros(len(records)) for group in rl.GROUPS}
        rows = np.arange(len(records))
        view = np.zeros(len(records))
        for first, (columns, chosen, group) in drawn.items():
            own, other = (chances(each.values, first, columns) for each in (heads, reference))
            wanted[group] += np.log(own[rows, chosen]) * mask[group]
            kl = (own * np.log(own / other)).sum(axis=1)
            np.testing.assert_allclose(parts[first], kl, atol=1e-12)
            view += kl * (group == 'view')
            slope = -own
            slope[rows, chosen] += 1.0
            apart = np.log(own / other) - kl[:, None]
            taken = slice(None) if columns is not None else slice(1, None)
            outputs = columns if columns is not None else [first]
            np.testing.assert_allclose(slopes[group][:, outputs], (slope * mask[group][:, None])[:, taken], atol=1e-12)
            np.testing.assert_allclose(kl_slope[:, outputs], (own * apart)[:, taken], atol=1e-12)
            for others in set(rl.GROUPS) - {group}:
                self.assertFalse(slopes[others][:, outputs].any())
        for group in rl.GROUPS:
            np.testing.assert_allclose(log_prob[group], wanted[group], atol=1e-12)
        np.testing.assert_allclose(heads.view_kl(reference), view, atol=1e-12)

    def test_the_keys_of_fights_have_a_penalty_of_their_own(self):
        """The gradient is that of the ordinary KL without these heads in fights and of theirs, each with its weight."""
        rng = np.random.default_rng(31)
        records = random_records(rng, 6)
        offsets, temperature = (records[name].astype(np.float64) for name in ('offsets', 'temperature'))
        logits = rng.standard_normal((len(records), trainer.OUTPUT_COUNT))
        reference = rl.Heads(rng.standard_normal(logits.shape), offsets, temperature)
        held = np.array([True, False, True, False, True, False])
        weight, key_weight = 0.3, 2.0

        def objective(values):
            heads = rl.Heads(values, offsets, temperature)
            rest, keys, gradient = heads.penalty(reference, weight, held, key_weight)
            return weight * float(rest.sum()) + key_weight * float(keys.sum()), gradient * heads.scale

        rest, keys, _ = rl.Heads(logits, offsets, temperature).penalty(reference, weight, held, key_weight)
        whole, plain = rl.Heads(logits, offsets, temperature).kl(reference)
        np.testing.assert_allclose(rest + keys, whole)
        self.assertEqual(list(keys > 0.0), list(held))
        _, analytic = objective(logits)
        step = 1e-6
        for row in (0, 1):
            for column in (3, trainer.OUTPUT_FORWARD + 1, trainer.OUTPUT_SIDE + 2, trainer.OUTPUT_WALK,
                           trainer.OUTPUT_BUTTONS):
                plus, minus = logits.copy(), logits.copy()
                plus[row, column] += step
                minus[row, column] -= step
                numeric = (objective(plus)[0] - objective(minus)[0]) / (2.0 * step)
                self.assertAlmostEqual(analytic[row, column], numeric, places=5)
        # Without fights it is the ordinary one to the bit.
        rest, keys, gradient = rl.Heads(logits, offsets, temperature).penalty(reference, weight)
        np.testing.assert_array_equal(rest, whole)
        np.testing.assert_array_equal(gradient, weight * plain)
        self.assertFalse(keys.any())

    def test_overruled_parts_and_the_second_attack_teach_nothing(self):
        rng = np.random.default_rng(4)
        records = random_records(rng, 3)
        records['overruled'] = [rl.PART_VIEW, rl.PART_MOVE | rl.PART_BUTTONS, 0]
        records['flags'] = [0, 0, rl.FLAG_FIRE_HELD]
        heads = rl.Heads(rng.standard_normal((3, trainer.OUTPUT_COUNT)), records['offsets'].astype(np.float64),
                         records['temperature'].astype(np.float64))
        _, gradients = heads.log_probabilities(records, rl.masks(records))
        self.assertFalse(gradients['view'][0].any())
        self.assertTrue(gradients['view'][1].any())
        self.assertFalse(gradients['move'][1].any())
        self.assertFalse(gradients['buttons'][1].any())
        self.assertFalse(gradients['fire'][2].any())
        self.assertTrue(gradients['fire'][0].any())
        attack2 = trainer.OUTPUT_BUTTONS + rl.BUTTON_ATTACK2
        self.assertFalse(any(gradients[group][:, attack2].any() for group in rl.GROUPS))

    def test_style_features_follow_the_feature_layout(self):
        self.assertEqual(rl.PLAYER_OFFSET + rl.PLAYER_SLOTS * rl.PLAYER_SLOT_FEATURES + rl.THREAT_FEATURES,
                         trainer.FEATURE_COUNT)
        self.assertEqual(len(np.unique(rl.STYLE_FEATURES)), len(rl.STYLE_FEATURES))
        self.assertLess(rl.STYLE_FEATURES.max(), rl.PLAYER_OFFSET + 2)

    def test_area_under_curve(self):
        self.assertAlmostEqual(rl.area_under_curve(np.array([2.0, 3.0]), np.array([0.0, 1.0])), 1.0)
        self.assertAlmostEqual(rl.area_under_curve(np.array([0.0, 3.0]), np.array([1.0, 2.0])), 0.5)

    def test_style_pays_bots_that_move_like_players(self):
        rng = np.random.default_rng(6)
        speed = 3  # self.speed
        humans = rule_samples_with_speed(rng, 4000, 1.0)
        records = random_records(rng, 4000)
        records['features'][:, speed] = rng.normal(-1.0, 1.0, len(records))
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
            args = types.SimpleNamespace(humans=[directory], human_maps=['room'], style_samples=4000,
                                         style_hidden=[16], style_epochs=20, batch=256, style_rate=1e-2,
                                         style_clip=4.0, style_weight=1.0)
            key = np.zeros(len(records), np.uint64)
            style, paid = rl.style_rewards(None, records, key, args, rng, log=lambda _: None)
            self.assertAlmostEqual(paid.mean(), 0.0, places=6)
            like = records['features'][:, speed].astype(np.float64) > 1.0
            self.assertGreater(paid[like].mean(), paid[~like].mean() + 1.0)
            # Nothing paid for whether an enemy is known or in sight.
            present = records['features'][:, rl.ENEMY_PRESENT] > 0
            self.assertAlmostEqual(paid[present].mean(), 0.0, places=6)
            args.human_maps = ['elsewhere']
            with self.assertRaises(ValueError):
                rl.style_rewards(style, records, key, args, rng, log=lambda _: None)

    def test_weights_say_how_many_decisions_come_from_each_path(self):
        rng = np.random.default_rng(8)
        speed = 3  # self.speed
        with tempfile.TemporaryDirectory() as directory:
            paths = [str(Path(directory, name)) for name in ('many', 'few')]
            # The second path holds a tenth of the decisions, in two files.
            for path, count, files, value in ((paths[0], 4000, 1, 0.0), (paths[1], 200, 2, 1.0)):
                Path(path).mkdir()
                samples = rule_samples_with_speed(rng, count, 1.0)
                samples['features'][:, speed] = value
                for number in range(files):
                    Path(path, f'{number}.bbtrain').write_bytes(training_bytes(samples))
            for weights, share in ((None, 400 / 4400), ([1.0, 1.0], 0.5), ([3.0, 1.0], 0.25)):
                rows = rl.human_style_rows(paths, ['room'], 8000, rng, weights=weights)
                self.assertAlmostEqual(rows[:, speed].mean(), share, delta=0.03)
            with self.assertRaises(ValueError):
                rl.human_style_rows(paths, ['elsewhere'], 100, rng, weights=[1.0, 1.0])

    def test_people_are_drawn_one_file_after_another_whatever_the_threads(self):
        rng = np.random.default_rng(43)
        with tempfile.TemporaryDirectory() as directory:
            files = {}
            for name, count in (('a', 700), ('b', 400), ('c', 900)):
                files[name] = rule_samples_with_speed(rng, count, 1.0)
                files[name]['time'] = np.arange(count) / 32.0
                Path(directory, f'{name}.bbtrain').write_bytes(training_bytes(files[name]))
            drawing = np.random.default_rng(5)
            draws = drawing.multinomial(300, np.array([700, 400, 900]) / 2000)
            rows = [samples['features'][np.sort(drawing.integers(0, len(samples), drawn))]
                    for samples, drawn in zip(files.values(), draws)]
            wanted = np.concatenate(rows)[:, rl.STYLE_FEATURES].astype(np.float32)
            with_counts = []
            for threads in (1, 8):
                with mock.patch.object(trainer, 'THREADS', threads):
                    np.testing.assert_array_equal(
                        rl.human_style_rows([directory], ['room'], 300, np.random.default_rng(5)), wanted)
                    with_counts.append(rl.human_style_rows([directory], ['room'], 300, np.random.default_rng(5),
                                                           counts=True))
            np.testing.assert_array_equal(*with_counts)

    def test_style_history_means_the_play_before_each_decision(self):
        features = np.zeros((6, trainer.FEATURE_COUNT), np.float16)
        on_ground = 4
        features[:, on_ground] = [1, 0, 1, 1, 0, 0]
        key = np.array([0, 0, 0, 0, 1, 1], np.uint64)
        time = np.array([0.0, 0.1, 0.2, 0.6, 0.0, 0.1])
        seconds = 0.4
        rows = rl.style_rows(features, key, time, seconds)
        self.assertEqual(rows.shape, (6, rl.style_width(seconds)))
        history = len(rl.HISTORY_COLUMNS) + len(rl.HISTORY_TURNS) + 1
        long_window = len(rl.STYLE_FEATURES) + history
        # Within the last 0.4 s of the same run: the gap before 0.6 s ends one.
        np.testing.assert_allclose(rows[:, long_window + on_ground], [1, 0.5, 2 / 3, 1, 0, 0])
        np.testing.assert_allclose(rows[:, long_window + history - 1], [0, 0.25, 0.5, 0, 0, 0.25])
        # Runs far longer than the window stay apart.
        steps = 100
        features = np.zeros((2 * steps, trainer.FEATURE_COUNT), np.float16)
        features[steps:, on_ground] = 1
        key = np.repeat(np.array([0, 1], np.uint64), steps)
        time = np.tile(np.arange(steps) * 0.05, 2)
        rows = rl.style_rows(features, key, time, seconds)
        np.testing.assert_allclose(rows[steps:, long_window + on_ground], 1.0)
        self.assertEqual(rows[steps, long_window + history - 1], 0.0)

    def test_visible_style_leaves_keys_out_and_sees_motion_change(self):
        forward = trainer.PREVIOUS_ACTION_OFFSET + 4
        self.assertIn(forward, rl.STYLE_FEATURES)
        self.assertNotIn(forward, rl.STYLE_VISIBLE_FEATURES)
        self.assertNotIn(forward, rl.HISTORY_VISIBLE_COLUMNS)
        features = np.zeros((4, trainer.FEATURE_COUNT), np.float16)
        speed = 3
        features[:, speed] = [0, 1, 1, 0]
        key = np.zeros(4, np.uint64)
        time = np.arange(4) * 0.2
        seconds = 1.0
        rows = rl.style_rows(features, key, time, seconds, visible=True)
        self.assertEqual(rows.shape, (4, rl.style_width(seconds, visible=True)))
        history = len(rl.HISTORY_VISIBLE_COLUMNS) + len(rl.HISTORY_TURNS) + rl.HISTORY_CHANGES + 1
        speed_change = len(rl.STYLE_VISIBLE_FEATURES) + history + history - 2
        # Speed changes by 1 in 0.2 s, 5 per second, on the second and the
        # fourth decision; averaged over the decisions of the last second.
        np.testing.assert_allclose(rows[:, speed_change], [0, 2.5, 5 / 3, 2.5], rtol=1e-5)

    def test_style_history_tells_how_often_players_change(self):
        # Players leave the ground now and then; bots spend whole episodes
        # on it or off it, as often in all.
        rng = np.random.default_rng(8)
        on_ground = 4
        count = 6000
        humans = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
        humans['features'] = rng.standard_normal((count, trainer.FEATURE_COUNT)).astype(np.float16)
        humans['features'][:, on_ground] = rng.choice([-1.0, 1.0], count)
        humans['time'] = np.arange(count) * 0.045
        records = random_records(rng, count)
        records['episode'] = np.repeat(np.arange(count // 60), 60)
        records['time'] = np.tile(np.arange(60) / 32.0, count // 60)
        records['features'][:, on_ground] = np.repeat(rng.choice([-1.0, 1.0], count // 60), 60)
        key = records['episode'].astype(np.uint64)
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
            args = types.SimpleNamespace(humans=[directory], human_maps=['room'], style_samples=4000,
                                         style_hidden=[16], style_epochs=20, batch=256, style_rate=1e-2,
                                         style_clip=4.0, style_weight=1.0, style_seconds=1.0)
            style, paid = rl.style_rewards(None, records, key, args, rng, log=lambda _: None)
            # The first second of each episode has no whole window: not judged.
            first = records['time'] < 1.0 - 1.0 / 32.0
            self.assertFalse(paid[first].any())
            self.assertTrue(paid[~first].any())
            human_rows = rl.human_style_rows([directory], ['room'], 2000, rng, args.style_seconds)
            bot_rows = rl.style_rows(records['features'], key, records['time'].astype(np.float64), 1.0)
            self.assertGreater(rl.area_under_curve(style.logits(human_rows), style.logits(bot_rows)), 0.9)

    def key_play(self, forward, side=0, degrees=0.0, times=None):
        """Features and times of one run with these keys and turns, in degrees since the decision before."""
        previous = trainer.PREVIOUS_ACTION_OFFSET
        time = np.arange(len(forward)) / 20.0 if times is None else np.asarray(times, np.float64)
        features = np.zeros((len(forward), trainer.FEATURE_COUNT), np.float32)
        features[:, previous] = 1.0
        features[:, previous + 4] = forward
        features[:, previous + 5] = side
        # A turn rate of 1 is 360 degrees a second, as RateScale in src/botbrain/features.cpp.
        features[1:, previous + 2] = (np.zeros(len(forward)) + degrees)[1:] / np.diff(time) / 360.0
        return features, time

    def counted(self, features, time, key=None):
        """How often each kind happened in the last 0.5 and 2 s of every decision."""
        key = np.zeros(len(time), np.uint64) if key is None else key
        rows = rl.style_rows(features, key, time, 0.0, counts=True)
        self.assertEqual(rows.shape[1], rl.style_width(0.0, counts=True))
        self.assertEqual(rows.dtype, np.float32)
        kinds = len(rl.COUNT_KINDS)
        first = len(rl.STYLE_FEATURES)
        windows = [rows[:, first + kinds * index:first + kinds * (index + 1)] * length
                   for index, length in enumerate(rl.COUNT_WINDOWS)]
        return [{kind: window[:, index] for index, kind in enumerate(rl.COUNT_KINDS)} for window in windows]

    def test_counts_tell_letting_go_pressing_again_and_turning_round(self):
        # Let go at 1 s and pressed again 0.1 s later; let go at 1.5 s and,
        # 0.2 s later, back; let go at 2 s for longer than counts as an answer.
        count = 60
        forward = np.ones(count)
        forward[20:22] = 0
        forward[30:34] = 0
        forward[34:40] = -1
        forward[40:52] = 0
        short, long = self.counted(*self.key_play(forward))
        for kind, rows in (('forward let go', (20, 30, 40)), ('forward again', (22,)), ('forward turned round', (34,))):
            happened = np.isin(np.arange(count), rows).cumsum()
            np.testing.assert_allclose(long[kind][:40], happened[:40], atol=1e-5)
            # The last 0.5 s are the last 10 decisions.
            np.testing.assert_allclose(short[kind][10:], (happened[10:] - happened[:-10]), atol=1e-5)
        for kind in ('view turned back', 'side let go', 'side again', 'side turned round'):
            self.assertFalse(long[kind].any())
        side = self.counted(*self.key_play(np.zeros(count), side=forward))[1]
        np.testing.assert_allclose(side['side again'], long['forward again'])
        np.testing.assert_allclose(side['side turned round'], long['forward turned round'])

    def test_counts_tell_a_view_that_turns_back_from_a_hand_at_rest(self):
        count = 60
        turns = np.zeros(count)
        turns[10:14] = 3.0
        turns[14:18] = -3.0
        turns[20:22] = 3.0
        turns[40:42] = -3.0  # long after: no answer
        turns[45:55] = np.tile([0.2, -0.2], 5)
        _, long = self.counted(*self.key_play(np.zeros(count), degrees=turns))
        # The first swing back leaves the last 2 s, 40 decisions, at the 54th.
        np.testing.assert_allclose(long['view turned back'][:54], np.isin(np.arange(54), (14, 20)).cumsum(), atol=1e-5)

    def test_counts_stay_within_a_life_and_wait_for_whole_windows(self):
        count = 80
        forward = np.ones(count)
        forward[38:40] = 0  # let go as one life ends; the next begins with it pressed
        features, time = self.key_play(forward)
        key = np.repeat(np.array([0, 1], np.uint64), count // 2)
        time[count // 2:] -= time[count // 2]
        long = self.counted(features, time, key)[1]
        self.assertFalse(long['forward again'].any())
        self.assertFalse(long['forward let go'][count // 2:].any())
        rows = rl.style_rows(features, key, time, 0.0, counts=True)
        np.testing.assert_array_equal(rows[:, -1] >= 1.0, time >= rl.COUNT_HISTORY)
        # A decision that follows none has no keys: pressing one then is no change, nor is a gap in the recording.
        features[count // 2:, trainer.PREVIOUS_ACTION_OFFSET + 4] = np.r_[0, np.ones(count // 2 - 1)]
        features[count // 2, trainer.PREVIOUS_ACTION_OFFSET] = 0.0
        time[60:] += 1.0
        long = self.counted(features, time, key)[1]
        self.assertFalse(any(values[count // 2:].any() for values in long.values()))

    def test_counts_skip_decisions_that_do_not_know_the_one_before(self):
        # Demos hold no keys and no turn for such a decision, though the player kept both.
        count = 60
        forward = np.ones(count)
        forward[25] = 0
        turns = np.full(count, 3.0)
        turns[25] = 0.0
        features, time = self.key_play(forward, side=-forward, degrees=turns)
        self.assertEqual(self.counted(features, time)[1]['forward again'][25:50].max(), 1.0)
        features[25, trainer.PREVIOUS_ACTION_OFFSET] = 0.0
        self.assertFalse(any(values.any() for values in self.counted(features, time)[1].values()))
        # A key let go or turned round meanwhile counts at the next decision that knows.
        features[26:, trainer.PREVIOUS_ACTION_OFFSET + 4] = 0.0
        features[26:, trainer.PREVIOUS_ACTION_OFFSET + 5] = 1.0
        long = self.counted(features, time)[1]
        for kind in ('forward let go', 'side turned round'):
            np.testing.assert_allclose(long[kind][:50], np.arange(50) >= 26, atol=1e-5)

    def test_counts_of_a_stretch_that_starts_within_a_held_key_and_a_turn(self):
        # The run before turns on after its last look and holds the other key; none of it is this stretch's.
        before = 30
        count = before + 30
        forward = np.r_[-np.ones(before), 1, np.zeros(count - before - 1)]
        turns = np.r_[np.full(before, -3.0), np.full(count - before, 3.0)]
        time = np.r_[np.arange(before) / 20.0, 100.0 + np.arange(count - before) / 20.0]
        time[before - 1] = time[before - 2] + 0.09
        features, time = self.key_play(forward, degrees=turns, times=time)
        features[before, trainer.PREVIOUS_ACTION_OFFSET + 2] = 3.0 * 20.0 / 360.0
        long = self.counted(features, time, np.repeat(np.array([0, 1], np.uint64), (before, count - before)))[1]
        # Its first decision knows the key held, so letting go at the second counts; the turn goes on.
        np.testing.assert_allclose(long['forward let go'], np.arange(count) > before, atol=1e-5)
        for kind in ('view turned back', 'forward again', 'forward turned round'):
            self.assertFalse(long[kind].any(), kind)

    def test_counts_of_a_judged_decision_do_not_depend_on_where_its_stretch_starts(self):
        # At this interval every decision is a look, and an answer to a key held 2.54 s ago still counts.
        rng = np.random.default_rng(24)
        count = 1500
        keys = np.repeat(rng.integers(-1, 2, count), rng.integers(1, 10, count))[:count]
        features, time = self.key_play(keys, side=np.roll(keys, 7), times=np.arange(count) * 0.0553)
        whole = rl.style_rows(features, np.zeros(count), time, 0.0, counts=True)
        judged = 0
        for begin in range(100, count - 60, 7):
            part = slice(begin, begin + 60)
            rows = rl.style_rows(features[part], np.zeros(60), time[part], 0.0, counts=True)
            known = rows[:, -1] >= 1.0
            judged += known.sum()
            np.testing.assert_allclose(rows[known], whole[part][known], atol=1e-6)
        self.assertGreater(judged, 1000)
        # The view needs one look more: what it turned by a stretch's first look is not known.
        turns = np.zeros(120)
        turns[40] = 3.0
        turns[50] = -3.0
        features, time = self.key_play(np.zeros(120), degrees=turns, times=np.arange(120) * 0.0553)
        whole = rl.style_rows(features, np.zeros(120), time, 0.0, counts=True)
        rows = rl.style_rows(features[40:], np.zeros(80), time[40:], 0.0, counts=True)
        self.assertEqual(whole[86, -1 - len(rl.COUNT_KINDS)], 0.5)
        np.testing.assert_allclose(rows[rows[:, -1] >= 1.0], whole[40:][rows[:, -1] >= 1.0], atol=1e-6)

    def test_people_come_in_the_number_asked_for_with_whole_windows(self):
        """However often a demo holds a decision, and with recordings that break off."""
        previous = trainer.PREVIOUS_ACTION_OFFSET
        count = 8000
        for interval in (1.0 / 32.0, 0.044, 0.0625):
            humans = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
            humans['time'] = np.arange(count) * interval
            humans['features'][:, previous] = 1.0
            with tempfile.TemporaryDirectory() as directory:
                Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
                rows = rl.human_style_rows([directory], ['room'], 2000, np.random.default_rng(25), counts=True)
            self.assertEqual(len(rows), 2000, interval)
            self.assertGreaterEqual(rows[:, -1].min(), 1.0)

        # Forward let go and pressed again each second: 60 a minute, though every fifth second a new run starts.
        humans = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
        second = np.arange(count) // 20
        humans['time'] = np.arange(count) / 20.0 + second // 5
        humans['features'][:, previous] = 1.0
        humans['features'][:, previous + 4] = np.arange(count) % 20 >= 4
        records = np.zeros(400, rl.rollout_dtype())
        records['features'][:, previous] = 1.0
        records['time'] = np.arange(400) / 32.0
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
            args = types.SimpleNamespace(humans=[directory], human_maps=['room'], style_samples=2000,
                                         style_hidden=[4], style_epochs=1, batch=256, style_rate=1e-3,
                                         style_clip=4.0, style_weight=1.0, style_counts=True)
            lines = []
            rl.style_rewards(None, records, np.zeros(400, np.uint64), args, np.random.default_rng(26), lines.append)
        self.assertAlmostEqual(float(re.search(r'forward again 0\.0 ([\d.]+)', lines[0])[1]), 60.0, delta=2.0)

    def test_counts_do_not_tell_how_often_decisions_were_recorded(self):
        """The same play held every 1/32 s and every 0.044 s has the same counts, unlike its decisions."""
        rng = np.random.default_rng(21)
        seconds = 4000.0
        found = []
        changes = np.cumsum(rng.exponential(0.25, 40000))
        keys = rng.integers(-1, 2, len(changes) + 1)
        fine = np.arange(0.0, seconds, 0.002)
        # A hand that turns one way for a twentieth of a second or so.
        shake = np.cumsum(np.convolve(rng.standard_normal(len(fine)), np.exp(-np.arange(200) / 25.0), 'same') * 0.1)
        for interval in (1.0 / 32.0, 0.044):
            time = np.arange(0.0, seconds, interval) + rng.uniform(0.0, 0.004, int(np.ceil(seconds / interval)))
            forward = keys[np.searchsorted(changes, time)]
            angle = np.interp(time, fine, shake)
            features, time = self.key_play(forward, degrees=np.diff(angle, prepend=angle[0]), times=time)
            whole = time >= rl.COUNT_HISTORY
            long = self.counted(features, time)[1]
            turn = np.sign(features[:, trainer.PREVIOUS_ACTION_OFFSET + 2])
            found.append((*(long[kind][whole].mean() for kind in rl.COUNT_KINDS[:4]),
                          (turn[1:] * turn[:-1] < 0).sum() / seconds))
        looked, decided = np.array(found)[:, :4], np.array(found)[:, 4]
        np.testing.assert_allclose(looked[0, 1:], looked[1, 1:], rtol=0.02)
        np.testing.assert_allclose(looked[0, 0], looked[1, 0], rtol=0.08)
        self.assertGreater(decided[0], 1.2 * decided[1])

    def test_the_view_is_looked_at_on_the_tick_however_often_decisions_were_recorded(self):
        # A hand that sways at 9 degrees a second turns 0.45 between looks and rests, at 12 it turns 0.6 and turns
        # back each time; between uneven looks at the decisions themselves the slower one would turn back as well.
        half_period = 0.35
        for interval in (1.0 / 32.0, 0.044, 0.05):
            time = np.arange(0.0, 400.0, interval)
            # Demos hold their time in 32 bits, which puts many of these decisions just before the tick.
            path = np.abs((time / half_period) % 2.0 - 1.0) * half_period
            for speed, turns_back in ((9.0, 0.0), (12.0, 60.0 / half_period)):
                features, _ = self.key_play(np.zeros(len(time)), degrees=speed * np.diff(path, prepend=path[0]),
                                            times=time)
                stored = (time + 500.0).astype(np.float32).astype(np.float64)
                long = self.counted(features, stored)[1]['view turned back']
                a_minute = 30.0 * long[time >= rl.COUNT_HISTORY].mean()
                np.testing.assert_allclose(a_minute, turns_back, rtol=0.02, atol=0.1, err_msg=f'{interval} {speed}')

    def test_counts_change_neither_the_other_windows_nor_the_stretches_read_without_them(self):
        self.assertEqual([rl.style_history(5.0, True), rl.style_history(2.0, True), rl.style_history(2.0, False)],
                         [5.0, rl.COUNT_HISTORY, 2.0])
        humans = np.zeros(4000, trainer.sample_dtype(trainer.FEATURE_COUNT))
        humans['time'] = np.arange(4000) * 0.044
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
            for counts, chunk in ((False, rl.HUMAN_CHUNK), (True, rl.COUNT_HUMAN_CHUNK)):
                with mock.patch.object(rl, 'style_rows', wraps=rl.style_rows) as rows:
                    rl.human_style_rows([directory], ['room'], 500, np.random.default_rng(27), 2.0, counts=counts)
                self.assertEqual({len(call.args[0]) for call in rows.call_args_list}, {chunk})

    def test_counts_teach_bots_not_to_let_go_and_press_again(self):
        # Both hold forward as much of the time; bots let it go often and
        # briefly, players seldom and for longer.
        rng = np.random.default_rng(22)
        count = 6000
        previous = trainer.PREVIOUS_ACTION_OFFSET

        def held(length, off):
            return ((np.arange(count) + rng.integers(0, length)) % length >= off).astype(np.float16)

        humans = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
        humans['features'][:, previous] = 1.0
        humans['features'][:, previous + 4] = held(100, 20)
        humans['time'] = np.arange(count) * 0.044
        records = np.zeros(count, rl.rollout_dtype())
        records['features'][:, previous] = 1.0
        records['features'][:, previous + 4] = held(1000, 200)
        records['features'][3000:, previous + 4] = held(20, 4)[3000:]
        records['time'] = np.arange(count) / 32.0
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'h.bbtrain').write_bytes(training_bytes(humans))
            args = types.SimpleNamespace(humans=[directory], human_maps=['room'], style_samples=4000,
                                         style_hidden=[16], style_epochs=10, batch=256, style_rate=1e-2,
                                         style_clip=4.0, style_weight=1.0, style_counts=True)
            lines = []
            key = np.zeros(count, np.uint64)
            _, paid = rl.style_rewards(None, records, key, args, rng, log=lines.append)
        self.assertFalse(paid[records['time'] < rl.COUNT_HISTORY].any())
        self.assertGreater(paid[200:2900].mean(), paid[3200:].mean() + 1.0)
        self.assertTrue(any('forward again' in line for line in lines))

    def test_iteration_writes_a_model_and_keeps_its_state(self):
        rng = np.random.default_rng(5)
        records = random_records(rng, 64)
        records['episode'] = np.repeat(np.arange(4), 16)
        records['time'] = np.tile(np.arange(16) / 32.0, 4)
        records['reward'] = rng.standard_normal(64) * 0.1
        network = trainer.Network([trainer.FEATURE_COUNT, 8, trainer.OUTPUT_COUNT], rng)
        standardize = trainer.Standardizer(np.zeros(trainer.FEATURE_COUNT), np.ones(trainer.FEATURE_COUNT))
        # A flag too rare in the recordings the policy began with stays ignored, however often bots set it.
        standardize.scale[300] = 0.0
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            (folder / 'r.bbroll').write_bytes(rollout_bytes(records))
            trainer.write_model(folder / 'p.bbmodel', network, standardize, rl.model_reference())
            arguments = [str(folder), '--policy', str(folder / 'p.bbmodel'), '--reference', str(folder / 'p.bbmodel'),
                         '--state', str(folder / 's.npz'), '--output', str(folder / 'n.bbmodel'), '--batch', '16',
                         '--value-hidden', '8', '--fresh-value-epochs', '1', '--policy-rate', '1e-3']
            with redirect_stdout(io.StringIO()):
                self.assertEqual(rl.main(arguments), 0)
                updated, kept = trainer.read_model(folder / 'n.bbmodel')
                np.testing.assert_array_equal(kept.scale, standardize.scale)
                np.testing.assert_array_equal(kept.mean, standardize.mean)
                self.assertFalse(np.array_equal(updated.weights[0], network.weights[0]))
                value, kl_weight, style = rl.load_state(folder / 's.npz')
                self.assertEqual(value.weights[-1].shape, (1, 8))
                self.assertGreater(kl_weight, 0.0)
                self.assertIsNone(style)
                arguments[arguments.index('--policy') + 1] = str(folder / 'n.bbmodel')
                (folder / 'h.bbtrain').write_bytes(training_bytes(rule_samples_with_speed(rng, 100, 0.0)))
                arguments += ['--humans', str(folder / 'h.bbtrain'), '--style-samples', '50', '--style-hidden', '4']
                self.assertEqual(rl.main(arguments), 0)
                _, _, style = rl.load_state(folder / 's.npz')
                self.assertEqual(style.network.weights[0].shape, (4, len(rl.STYLE_FEATURES)))
                self.assertEqual(rl.main(arguments), 0)

    def write_iteration(self, folder):
        """Rollouts, demos, a policy, a reference and a table that asks for few turns from rest, with the arguments
        for an iteration on them."""
        rng = np.random.default_rng(15)
        count = 600
        records = random_records(rng, count)
        records['episode'] = np.repeat(np.arange(6), 100)
        records['time'] = np.tile(np.arange(100) / 32.0, 6)
        records['reward'] = rng.standard_normal(count) * 0.1
        records['overruled'] = 0
        features = records['features']
        previous = trainer.PREVIOUS_ACTION_OFFSET
        features[:, previous:previous + trainer.PREVIOUS_ACTION_FEATURES] = 0
        features[:, previous:previous + 2] = 1  # one known, a decision ago
        features[:, rl.PLAYER_OFFSET:] = 0
        features[:, rl.GEOMETRY_OFFSET] = 0.5
        (folder / 'r.bbroll').write_bytes(rollout_bytes(records))
        (folder / 'h.bbtrain').write_bytes(training_bytes(rule_samples_with_speed(rng, 600, 0.0)))
        standardize = trainer.Standardizer(np.zeros(trainer.FEATURE_COUNT), np.ones(trainer.FEATURE_COUNT))
        for name in ('p', 'reference'):
            trainer.write_model(folder / f'{name}.bbmodel', trainer.Network(
                [trainer.FEATURE_COUNT, 8, trainer.OUTPUT_COUNT], rng), standardize, rl.model_reference())
        chances = {name: np.full((rates.cell_count(name), len(channel.classes)), np.nan)
                   for name, channel in rates.CHANNELS.items()}
        speeds = rates.TURN_SPEEDS
        chances['yaw'][0] = [0.2 / speeds] * speeds + [0.6] + [0.2 / speeds] * speeds
        rates.Rates(chances, {name: np.zeros((1, len(values)), np.int64) for name, values in chances.items()},
                    {'weights': np.ones(1), 'shares': np.full((1, 2), 0.5)}).save(folder / 'rates.npz')
        return [str(folder / 'r.bbroll'), '--policy', str(folder / 'p.bbmodel'), '--reference',
                str(folder / 'reference.bbmodel'), '--state', str(folder / 's.npz'), '--batch', '64',
                '--value-hidden', '8', '--fresh-value-epochs', '1', '--policy-rate', '1e-3', '--style-samples', '100',
                '--style-hidden', '4', '--humans', str(folder / 'h.bbtrain')]

    def run_main(self, arguments, output):
        text = io.StringIO()
        with redirect_stdout(text):
            self.assertEqual(rl.main([*arguments, '--output', str(output)]), 0)
        return text.getvalue()

    def test_without_rates_an_iteration_is_the_training_alone(self):
        """The model and the state are to the bit those of the steps without the rates."""
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            text = self.run_main(arguments, folder / 'n.bbmodel')
            self.assertNotIn('rate epoch', text)

            seen = {}

            def keep(*given, **named):
                seen['args'] = given[8]
                return train(*given, **named)

            train = rl.train_iteration
            with mock.patch.object(rl, 'train_iteration', keep):
                (folder / 's.npz').rename(folder / 'first.npz')
                self.run_main(arguments, folder / 'again.bbmodel')
            args = seen['args']
            records, key = rl.read_rollouts([folder / 'r.bbroll'], log=lambda _: None)
            policy, standardize = trainer.read_model(folder / 'p.bbmodel')
            reference = trainer.read_model(folder / 'reference.bbmodel')
            value = rl.value_network(args.value_hidden, np.random.default_rng(args.seed))
            style, paid = rl.style_rewards(None, records, key, args, np.random.default_rng(args.seed + 1),
                                           log=lambda _: None)
            weight = rl.train_iteration(records, key, policy, standardize, *reference, value, args.kl_weight, args,
                                        log=lambda _: None, rewards=records['reward'].astype(np.float64) + paid)
            trainer.write_model(folder / 'direct.bbmodel', policy, standardize, rl.model_reference())
            rl.save_state(folder / 'direct.npz', value, weight, style)
            self.assertEqual((folder / 'n.bbmodel').read_bytes(), (folder / 'direct.bbmodel').read_bytes())
            with np.load(folder / 'first.npz') as first, np.load(folder / 'direct.npz') as direct:
                self.assertEqual(sorted(first.files), sorted(direct.files))
                for name in first.files:
                    np.testing.assert_array_equal(first[name], direct[name])

    def test_an_iteration_does_not_depend_on_the_threads(self):
        """The model, the state and what is printed, with the rates and the keys of fights."""
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = [*self.write_iteration(folder), '--rates', str(folder / 'rates.npz'), '--key-reference',
                         str(folder / 'reference.bbmodel')]
            found = []
            with mock.patch.object(trainer, 'THREADS', trainer.THREADS):
                for threads in ('1', '3', '8'):
                    (folder / 's.npz').unlink(missing_ok=True)
                    text = self.run_main([*arguments, '--threads', threads], folder / 'n.bbmodel')
                    self.assertEqual(trainer.THREADS, int(threads))
                    with np.load(folder / 's.npz') as state:
                        found.append(((folder / 'n.bbmodel').read_bytes(),
                                      {name: state[name].tobytes() for name in state.files},
                                      re.sub(r'\d+ s\b', '', text)))
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    self.run_main([*arguments, '--threads', '0'], folder / 'n.bbmodel')
            self.assertIn('rate epoch 3', found[0][2])
            self.assertEqual(found[0], found[1])
            self.assertEqual(found[0], found[2])

    def test_a_batch_in_parts_teaches_what_it_does_whole(self):
        """Every gradient of an iteration: Adam would hide one that is too large by a factor."""
        found = []
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = [*self.write_iteration(folder), '--rates', str(folder / 'rates.npz'), '--key-reference',
                         str(folder / 'reference.bbmodel')]
            update = rl.Adam.update
            for parts in (1, 4):
                gradients = []

                def keep(optimizer, given, max_norm=None):
                    gradients.append(np.concatenate([gradient.ravel() for gradient in given]))
                    update(optimizer, given, max_norm)

                (folder / 's.npz').unlink(missing_ok=True)
                with mock.patch.object(trainer, 'BATCH_PARTS', parts), mock.patch.object(rl.Adam, 'update', keep):
                    text = self.run_main(arguments, folder / 'n.bbmodel')
                found.append((gradients, [float(number) for number in re.findall(r'[-+]?\d+\.\d+', text)]))
        (whole, numbers), (parts, same_numbers) = found
        # Discriminator, value network, policy and rates.
        self.assertEqual(len({len(gradient) for gradient in whole}), 3)
        for one, four in zip(whole, parts, strict=True):
            np.testing.assert_allclose(four, one, rtol=0.0, atol=1e-3 * np.abs(one).max())
        np.testing.assert_allclose(same_numbers, numbers, atol=2e-3)

    def test_an_iteration_with_counts_keeps_their_discriminator(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            samples = rule_samples_with_speed(np.random.default_rng(23), 600, 0.0)
            samples['time'] = np.arange(600) * 0.044
            (folder / 'h.bbtrain').write_bytes(training_bytes(samples))
            for _ in range(2):
                text = self.run_main([*arguments, '--style-counts'], folder / 'n.bbmodel')
                self.assertIn('style: changes a minute', text)
                self.assertNotIn('starting a new one', text)
            _, _, style = rl.load_state(folder / 's.npz')
            self.assertEqual(style.network.weights[0].shape[1], rl.style_width(0.0, counts=True))
            humans = arguments.index('--humans')
            for wrong in ([*arguments, '--style-counts', '--style-visible'],
                          [*arguments[:humans], *arguments[humans + 2:], '--style-counts']):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    rl.main([*wrong, '--output', str(folder / 'x.bbmodel')])

    def test_a_key_reference_holds_the_keys_of_fights(self):
        """Half of the play has an enemy in sight: there the keys go to the other policy's, the rest does not follow
        it, and its weight is no part of the state."""
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            records = rl.read_rollout(folder / 'r.bbroll')
            fighting = records['episode'] < 3
            features = records['features']
            features[:, trainer.PREVIOUS_ACTION_OFFSET + rates.HOLD_ATTACK] = 4.0
            for column in (0, rates.SLOT_VISIBLE):
                features[fighting, rl.PLAYER_OFFSET + column] = 1.0
            records['reward'] = 0.0
            (folder / 'r.bbroll').write_bytes(rollout_bytes(records))
            other, standardize = trainer.read_model(folder / 'reference.bbmodel')
            other.biases[-1][trainer.OUTPUT_FORWARD:trainer.OUTPUT_WALK] = [3.0, 0.0, 0.0, 0.0, 0.0, 3.0]
            trainer.write_model(folder / 'keys.bbmodel', other, standardize, rl.model_reference())
            keys = rates.FightKeys(other, standardize, 1.0 / 32.0)

            def chances(name):
                logits = trainer.read_model(folder / f'{name}.bbmodel')[0].forward(features.astype(np.float32))[-1]
                return {key: np.exp(rl.log_softmax(logits[:, start:start + 3].astype(np.float64)))
                        for key, start in rates.KEY_HEADS.items()}

            wanted = {key: np.exp(values) for key, values in keys.logits(features).items()}
            start = chances('p')
            arguments += ['--policy-rate', '1e-2', '--epochs', '20', '--clip', '10', '--style-weight', '0']
            plain = self.run_main(arguments, folder / 'plain.bbmodel')
            (folder / 's.npz').rename(folder / 'plain.npz')
            text = self.run_main([*arguments, '--key-reference', str(folder / 'keys.bbmodel'), '--key-seconds',
                                  str(1.0 / 32.0), '--key-weight', '5'], folder / 'held.bbmodel')
            self.assertNotIn('keys in fights', plain)
            self.assertIn('keys in fights', text)
            held, free = chances('held'), chances('plain')
            for key in rates.KEYS:
                before = np.abs(start[key] - wanted[key])
                after = np.abs(held[key] - wanted[key])
                self.assertLess(after[fighting].mean(), 0.35 * before[fighting].mean())
                self.assertLess(after[fighting].mean(), 0.5 * np.abs(free[key] - wanted[key])[fighting].mean())
            with np.load(folder / 'plain.npz') as first, np.load(folder / 's.npz') as second:
                self.assertEqual(sorted(first.files), sorted(second.files))
            for wrong in (['--key-weight', '0'], ['--key-weight', 'nan'], ['--key-seconds', '0'], ['--epochs', '0']):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    rl.main([*arguments, '--rates', str(folder / 'rates.npz'), '--key-reference',
                             str(folder / 'keys.bbmodel'), *wrong, '--output', str(folder / 'x.bbmodel')])

    def test_the_kl_is_told_apart_for_a_view_that_others_turned(self):
        """Where looks steer, the policy's view stays near the reference's and hides how far its keys went."""
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            records = rl.read_rollout(folder / 'r.bbroll')
            for steered in (0, len(records) // 3, len(records)):
                records['overruled'] = rl.PART_MOVE
                records['overruled'][:steered] |= rl.PART_VIEW
                (folder / 'r.bbroll').write_bytes(rollout_bytes(records))
                (folder / 's.npz').unlink(missing_ok=True)
                text = self.run_main(arguments, folder / 'next.bbmodel')
                whole = float(re.findall(r'kl to reference (\S+)', text)[-1])
                (parts,) = re.findall(r'of it the view (\S+) where the policy turned it and (\S+) where it did not; '
                                      r'keys and buttons (\S+)', text)
                own, others, keys = map(float, parts)
                share = steered / len(records)
                self.assertGreater(keys, 0.0)
                self.assertEqual((own > 0.0, others > 0.0), (share < 1.0, share > 0.0))
                self.assertAlmostEqual((1.0 - share) * own + share * others + keys, whole, delta=2e-4)

    def test_the_views_kl_leaves_keys_out(self):
        rows, rng = 4, np.random.default_rng(1)
        logits = rng.standard_normal((rows, trainer.OUTPUT_COUNT))
        plain, still = rl.Heads(logits, 0.0, np.ones(rows)), logits.copy()
        still[:, trainer.OUTPUT_FORWARD] += 2.0
        self.assertTrue((rl.Heads(still, 0.0, np.ones(rows)).view_kl(plain) == 0.0).all())
        still[:, trainer.OUTPUT_PITCH] += 2.0
        self.assertTrue((rl.Heads(still, 0.0, np.ones(rows)).view_kl(plain) > 0.0).all())

    def test_rates_follow_the_policy_epochs_and_leave_their_kl_alone(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            plain = self.run_main(arguments, folder / 'plain.bbmodel').splitlines()
            (folder / 's.npz').rename(folder / 'plain.npz')
            fitted = self.run_main([*arguments, '--rates', str(folder / 'rates.npz')],
                                   folder / 'fitted.bbmodel').splitlines()
            # Up to the last line, which tells the file and the time.
            self.assertEqual(plain[:-1], fitted[:len(plain) - 1])
            self.assertTrue(any(line.startswith('rate epoch 3') for line in fitted))
            self.assertNotEqual((folder / 'plain.bbmodel').read_bytes(), (folder / 'fitted.bbmodel').read_bytes())
            with np.load(folder / 'plain.npz') as first, np.load(folder / 's.npz') as second:
                for name in first.files:
                    np.testing.assert_array_equal(first[name], second[name])

    def test_no_policy_epochs_only_fit_the_rates(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = [*self.write_iteration(folder), '--epochs', '0']
            text = self.run_main([*arguments, '--rates', str(folder / 'rates.npz'), '--rate-epochs', '400',
                                  '--rate-rate', '1e-2', '--rate-limit', '1000'], folder / 'n.bbmodel')
            for absent in ('style', 'value epoch', 'policy epoch', 'kl weight'):
                self.assertNotIn(absent, text)
            self.assertFalse((folder / 's.npz').exists())
            network, standardize = trainer.read_model(folder / 'n.bbmodel')
            play = rates.Play(rl.read_rollout(folder / 'r.bbroll'))
            values = play.values(rates.forward_with(network, standardize))
            chances = rates.class_chances('yaw', values, play.cells.turns_right).mean(axis=0)
            # From 1 in 37 for the rest. The people who hold the network look like these bots and keep it from 0.6.
            rest = rates.YAW_REST
            np.testing.assert_allclose([chances[:rest].sum(), chances[rest], chances[rest + 1:].sum()],
                                       [0.2, 0.6, 0.2], atol=0.07)

            without_humans = arguments[:arguments.index('--humans')]
            for wrong in (arguments, [*without_humans, '--rates', str(folder / 'rates.npz')],
                          *([*arguments, '--rates', str(folder / 'rates.npz'), *wrong] for wrong in (
                              ('--rate-limit', '1'), ('--rate-turn-back', '0'), ('--rate-turn-back', '1.1'),
                              ('--rate-turn-back', 'nan')))):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    rl.main([*wrong, '--output', str(folder / 'x.bbmodel')])
            # A table of another version is refused in a word, before anything is read.
            np.savez(folder / 'old.npz', version=np.int64(3), yaw_chance=np.zeros((70, 3)))
            errors = io.StringIO()
            with redirect_stderr(errors), self.assertRaises(SystemExit):
                rl.main([*arguments, '--rates', str(folder / 'old.npz'), '--output', str(folder / 'x.bbmodel')])
            self.assertIn('of version 3, not of version', errors.getvalue())

    def test_the_fit_does_what_the_trainer_was_asked_for(self):
        """The parts to move, the share of turns back and the turn before a rest all reach the fit: here bots turn left
        for four decisions and rest for four, and the table wants them to turn back and to walk forward more often."""
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            records = rl.read_rollout(folder / 'r.bbroll')
            turning = np.arange(len(records)) % 100 % 8 >= 4
            # 360 degrees a second.
            records['features'][:, trainer.PREVIOUS_ACTION_OFFSET + rates.PREVIOUS_YAW] = turning
            (folder / 'r.bbroll').write_bytes(rollout_bytes(records))

            quiet, rest = rates.QUIET, rates.YAW_REST
            table = rates.Rates.load(folder / 'rates.npz')
            table.chances['yaw'][:] = np.nan
            shape = rates.CHANNELS['yaw'].shape
            # The four turns make 45 degrees. Rests after them have cells of their own; that of other rests stays empty.
            for state in (rates.TURNING[-1], rates.AFTER[-1]):
                table.chances['yaw'][np.ravel_multi_index((quiet, state, 0), shape)] = [0.8, 0, 0, 0.1, 0, 0, 0.1]
            just_shot = 1  # the button is up, and how long it has been is told as 0
            table.chances['forward'][np.ravel_multi_index((quiet, 1, 0, 0, just_shot),
                                                          rates.CHANNELS['forward'].shape)] = [0.05, 0.15, 0.8]
            table.save(folder / 'rates.npz')

            records, key = rl.read_rollouts([folder / 'r.bbroll'], log=lambda _: None)
            play = rates.Play(records, last=rates.last_turns(records['features'], key, records['time']))
            state = np.unravel_index(play.cells.index['yaw'], shape)[1]
            rested, turned = state == rates.AFTER[-1], state == rates.TURNING[-1]
            self.assertGreater(min(rested.sum(), turned.sum()), 200)

            def chances(name):
                """To turn back while turning and after a turn, and to walk forward."""
                values = play.values(rates.forward_with(*trainer.read_model(folder / f'{name}.bbmodel')))
                yaw = rates.class_chances('yaw', values, play.cells.turns_right)[:, :rest].sum(axis=1)
                forward = rates.class_chances('forward', values, play.cells.turns_right)[:, 2]
                return np.array([yaw[turned].mean(), yaw[rested].mean(), forward.mean()])

            fitting = [*arguments, '--epochs', '0', '--rates', str(folder / 'rates.npz'), '--rate-epochs', '300',
                       '--rate-rate', '1e-2', '--rate-limit', '1000']
            # The people who hold the network look much like these bots, so it stops a little short of the table.
            for name, options in (('all', ()), ('view', ('--rate-parts', 'view')), ('keys', ('--rate-parts', 'keys')),
                                  ('fewer', ('--rate-turn-back', '0.25'))):
                self.run_main([*fitting, *options], folder / f'{name}.bbmodel')
            start = chances('p')  # half of the bins turn back, one of three keys walks on
            np.testing.assert_allclose(start, [0.5, 0.5, 0.33], atol=0.05)
            for name, wanted in (('all', [0.8, 0.8, 0.8]), ('view', [0.8, 0.8, start[2]]),
                                 ('keys', [*start[:2], 0.8]), ('fewer', [0.2, 0.2, 0.8])):
                np.testing.assert_allclose(chances(name), wanted, atol=0.08, err_msg=name)

    def test_rates_are_held_on_the_maps_asked_for(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            arguments = self.write_iteration(folder)
            humans = arguments.index('--humans')
            arguments = [*arguments[:humans], '--epochs', '0', '--rates', str(folder / 'rates.npz'),
                         *arguments[humans:], str(folder / 'other.bbtrain')]
            samples = rule_samples_with_speed(np.random.default_rng(19), 600, 0.0)
            (folder / 'other.bbtrain').write_bytes(training_bytes(samples, map_name='yard'))
            read = []

            def keep(file, *given):
                read.append(file.map_name)
                return read_stretches(file, *given)

            read_stretches = rates.read_stretches
            with mock.patch.object(rates, 'read_stretches', keep):
                self.run_main(arguments, folder / 'all.bbmodel')
                self.assertEqual(sorted(read), ['room', 'yard'])
                read.clear()
                self.run_main([*arguments, '--human-maps', 'yard'], folder / 'yard.bbmodel')
                self.assertEqual(read, ['yard'])

    def test_mapped_rollouts_are_those_read(self):
        records = random_records(np.random.default_rng(16), 5)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'a.bbroll'
            for kept in (records, records[:0]):
                path.write_bytes(rollout_bytes(kept) + b'\0' * 10)
                self.assertEqual(np.array(rl.map_rollout(path)).tobytes(), rl.read_rollout(path).tobytes())
            path.write_bytes(b'short')
            with self.assertRaises(ValueError):
                rl.map_rollout(path)


if __name__ == '__main__':
    unittest.main()
