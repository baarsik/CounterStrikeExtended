"""Check the bot brain fine-tuner's rollout reading, advantages and gradients."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import struct
import sys
import tempfile
import types
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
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


if __name__ == '__main__':
    unittest.main()
