"""Check the bot brain trainer's gradients, file formats and learning on synthetic data."""
from contextlib import nullcontext, redirect_stderr, redirect_stdout
import gc
import io
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_train as trainer

np = trainer.np
RATE_EDGES = (2.0, 5.0, 10.0, 20.0, 35.0, 55.0, 80.0, 110.0, 150.0,
              200.0, 270.0, 360.0, 480.0, 640.0, 850.0, 1150.0, 1600.0, 2400.0)
TURN_BIN = trainer.RATE_ZERO_BIN + 7


def training_bytes(samples, feature_version=trainer.FEATURE_VERSION,
                   previous=(trainer.PREVIOUS_ACTION_OFFSET, trainer.PREVIOUS_ACTION_FEATURES)):
    """A .bbtrain file as demo2snap --train writes it."""
    count = trainer.FEATURE_COUNT
    header = bytearray(trainer.TRAINING_HEADER_BYTES)
    header[:8] = trainer.TRAINING_MAGIC
    struct.pack_into('<7I2fI', header, 8, trainer.TRAINING_VERSION, trainer.TRAINING_HEADER_BYTES, feature_version,
                     count, 2 * count + trainer.TRAINING_LABEL_BYTES, trainer.RATE_BIN_COUNT, len(RATE_EDGES),
                     1.0 / 32.0, 3200.0, trainer.BUTTON_COUNT)
    header[48:52] = b'room'
    struct.pack_into(f'<{len(RATE_EDGES)}f', header, 112, *RATE_EDGES)
    struct.pack_into('<2I', header, 112 + 4 * len(RATE_EDGES), *previous)
    return bytes(header) + samples.tobytes()


def rule_samples(rng, count, episode=0):
    """Samples whose labels follow two features: turn left when feature 0 is
    positive and hold forward when feature 1 is."""
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    features = rng.standard_normal((count, trainer.FEATURE_COUNT)).astype(np.float16)
    samples['features'] = features
    turning = features[:, 0] > 0
    samples['yaw_bin'] = np.where(turning, TURN_BIN, trainer.RATE_ZERO_BIN)
    samples['yaw_rate'] = np.where(turning, 100.0, 0.0)
    samples['pitch_bin'] = trainer.RATE_ZERO_BIN
    samples['forward'] = np.where(features[:, 1] > 0, 2, 1)
    samples['side'] = 1
    samples['buttons'] = np.where(features[:, 2] > 1.0, 1, 0)
    samples['episode'] = episode
    return samples


@unittest.skipIf(np is None, 'numpy is not installed')
class TrainerTest(unittest.TestCase):
    def folder(self):
        """A folder that is removed after the test, because Windows keeps files that are still mapped."""
        directory = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, directory)
        self.addCleanup(gc.collect)
        return nullcontext(directory)

    def test_gradients_match_finite_differences(self):
        rng = np.random.default_rng(1)
        network = trainer.Network([trainer.FEATURE_COUNT, 5, trainer.OUTPUT_COUNT], rng)
        network.weights = [value.astype(np.float64) for value in network.weights]
        network.biases = [rng.standard_normal(value.shape) * 0.1 for value in network.biases]
        samples = rule_samples(rng, 4)
        inputs = samples['features'].astype(np.float64)
        labels = {name: samples[name].astype(np.int64) for name in ('yaw_bin', 'pitch_bin', 'forward', 'side')}
        labels['walk'] = np.array([0.0, 1.0, 0.0, 1.0])
        labels['buttons'] = ((samples['buttons'][:, None] >> np.arange(trainer.BUTTON_COUNT)) & 1).astype(float)

        def total():
            parts, _ = trainer.losses(network.forward(inputs)[-1], labels)
            return sum(parts.values()) / len(inputs)

        activations = network.forward(inputs)
        _, gradient = trainer.losses(activations[-1], labels)
        analytic = network.backward(activations, gradient)
        step = 1e-6
        for parameter, grad in zip(network.parameters(), analytic):
            flat = parameter.reshape(-1)
            for index in rng.choice(flat.size, size=min(flat.size, 12), replace=False):
                saved = flat[index]
                flat[index] = saved + step
                above = total()
                flat[index] = saved - step
                below = total()
                flat[index] = saved
                self.assertAlmostEqual(grad.reshape(-1)[index], (above - below) / (2 * step), places=5)

    def test_learns_rule_and_round_trips_model(self):
        rng = np.random.default_rng(2)
        with self.folder() as directory:
            for index in range(8):
                Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(rule_samples(rng, 600)))
            # An exact copy must not count twice.
            Path(directory, 'copy.bbtrain').write_bytes(Path(directory, '0.bbtrain').read_bytes())
            messages = []
            files = trainer.open_files([directory], log=messages.append)
            self.assertEqual(len(files), 8)
            self.assertTrue(any('same contents' in message for message in messages))

            # Two named files validate: a hashed share of eight files can hold most of them.
            held_files = {0, 1}
            network, standardize, reference = trainer.train(
                files, hidden=[32], epochs=8, batch=128, learning_rate=3e-3, validation=0.25,
                previous_dropout=0.3, patience=3, seed=0, log=messages.append, held_files=held_files)
            train_blocks, held_blocks = trainer.split_blocks(files, 0.25, log=messages.append, held_files=held_files)
            self.assertTrue(held_blocks and train_blocks)
            learned = trainer.evaluate(network, standardize, files, held_blocks)
            prior = trainer.Network([trainer.FEATURE_COUNT, trainer.OUTPUT_COUNT], rng)
            prior.weights[0][:] = 0.0
            prior.biases[0] = trainer.prior_biases(files, held_blocks)
            baseline = trainer.evaluate(prior, standardize, files, held_blocks)
            self.assertLess(learned['yaw'], 0.5 * baseline['yaw'])
            self.assertLess(learned['keys'], 0.75 * baseline['keys'])

            path = Path(directory, 'policy.bbmodel')
            trainer.write_model(path, network, standardize, reference)
            loaded, loaded_standardize = trainer.read_model(path)
            sample = files[0].samples['features'][:16]
            np.testing.assert_allclose(loaded.forward(loaded_standardize(sample))[-1],
                                       network.forward(standardize(sample))[-1], rtol=1e-6, atol=1e-6)
            header = path.read_bytes()[:trainer.MODEL_HEADER_BYTES]
            self.assertEqual(struct.unpack_from('<f3I', header, 32), (1.0 / 32.0, 2, trainer.OUTPUT_COUNT, 18))
            self.assertEqual(struct.unpack_from('<18f', header, 48), RATE_EDGES)

    def test_constant_features_are_ignored_and_progress_is_saved(self):
        rng = np.random.default_rng(7)
        with self.folder() as directory:
            for index in range(6):
                samples = rule_samples(rng, 300)
                samples['features'][:, 300] = 0
                Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(samples))
            files = trainer.open_files([directory], log=lambda message: None)
            saved = []
            network, standardize, _ = trainer.train(
                files, hidden=[16], epochs=3, batch=64, learning_rate=3e-3, validation=0.2, previous_dropout=0.3,
                patience=2, seed=0, check_every=500, save=lambda *model: saved.append(1), log=lambda message: None)
            self.assertEqual(standardize.scale[300], 0.0)
            self.assertGreater(standardize.scale[0], 0.0)
            self.assertTrue(saved)
            path = Path(directory, 'policy.bbmodel')
            trainer.write_model(path, network, standardize, files[0])
            self.assertFalse(Path(directory, 'policy.bbmodel.partial').exists())

    def test_learning_rate_halves_only_after_checks_keep_failing(self):
        rng = np.random.default_rng(11)
        with self.folder() as directory:
            for index in range(4):
                Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(rule_samples(rng, 200)))
            files = trainer.open_files([directory], log=lambda message: None)
            messages = []
            # Noise-free labels learned at once: later checks stop improving.
            trainer.train(files, hidden=[16], epochs=60, batch=64, learning_rate=3e-2, validation=0.25,
                          previous_dropout=0.0, patience=5, seed=0, check_every=200, log=messages.append,
                          decay_patience=2)
            stale = [message for message in messages if message.startswith('no improvement')]
            self.assertTrue(stale[-1].endswith('stopping'), stale)
            for message in stale:
                count = int(message.split(' in ')[1].split(' ')[0])
                halved = 'learning rate now' in message
                self.assertEqual(halved, count % 2 == 0 and not message.endswith('stopping'), message)
            self.assertTrue(any('no improvement in 1 check(s)' == message for message in stale), stale)

    def test_refuses_other_feature_versions(self):
        rng = np.random.default_rng(3)
        with self.folder() as directory:
            path = Path(directory, 'old.bbtrain')
            path.write_bytes(training_bytes(rule_samples(rng, 4), feature_version=trainer.FEATURE_VERSION + 1))
            with self.assertRaisesRegex(ValueError, 'feature version'):
                trainer.TrainingFile(path)
            path.write_bytes(training_bytes(rule_samples(rng, 4), previous=(0, 13)))
            with self.assertRaisesRegex(ValueError, 'without a new version'):
                trainer.TrainingFile(path)
            bad = rule_samples(rng, 4)
            bad['forward'][0] = 3
            path.write_bytes(training_bytes(bad))
            with self.assertRaisesRegex(ValueError, 'outside the action encoding'):
                trainer.labels_of(np.asarray(trainer.TrainingFile(path).samples))
            path.write_bytes(training_bytes(rule_samples(rng, 4))[:-1])
            with self.assertRaisesRegex(ValueError, 'truncated'):
                trainer.TrainingFile(path)

    def test_few_files_split_by_episode(self):
        rng = np.random.default_rng(4)
        with self.folder() as directory:
            samples = np.concatenate([rule_samples(rng, 10, episode) for episode in range(40)])
            Path(directory, 'one.bbtrain').write_bytes(training_bytes(samples))
            messages = []
            files = trainer.open_files([directory], log=messages.append)
            train_blocks, held_blocks = trainer.split_blocks(files, 0.25, log=messages.append)
            self.assertTrue(any('by episode' in message for message in messages))
            held_rows = np.concatenate([np.arange(start, stop) for _, start, stop in held_blocks])
            train_rows = np.concatenate([np.arange(start, stop) for _, start, stop in train_blocks])
            self.assertEqual(len(held_rows) + len(train_rows), len(samples))
            self.assertFalse(set(samples['episode'][held_rows]) & set(samples['episode'][train_rows]))

    def test_split_always_validates_and_trains(self):
        rng = np.random.default_rng(5)
        with self.folder() as directory:
            for index in range(5):
                Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(rule_samples(rng, 3)))
            files = trainer.open_files([directory], log=lambda message: None)
            for share in (0.001, 0.999):
                train_blocks, held_blocks = trainer.split_blocks(files, share, log=lambda message: None)
                self.assertTrue(train_blocks and held_blocks)
            train_blocks, held_blocks = trainer.split_blocks(files, 0.0, log=lambda message: None)
            self.assertEqual((len(train_blocks), len(held_blocks)), (5, 0))

    def test_validation_inputs_validate_exactly_those_files(self):
        rng = np.random.default_rng(7)
        with self.folder() as directory:
            train_folder = Path(directory, 'train')
            valid_folder = Path(directory, 'valid')
            train_folder.mkdir()
            valid_folder.mkdir()
            for index in range(3):
                Path(train_folder, f'{index}.bbtrain').write_bytes(training_bytes(rule_samples(rng, 50)))
            Path(valid_folder, 'held.bbtrain').write_bytes(training_bytes(rule_samples(rng, 40)))
            # A validation file that repeats a training file is skipped, not held out.
            Path(valid_folder, 'copy.bbtrain').write_bytes(Path(train_folder, '0.bbtrain').read_bytes())
            files = trainer.open_files([train_folder, valid_folder], log=lambda message: None)
            self.assertEqual(len(files), 4)
            train_blocks, held_blocks = trainer.split_blocks(files, 0.1, log=lambda message: None, held_files={3})
            self.assertEqual(trainer.block_rows(train_blocks), 150)
            self.assertEqual(trainer.block_rows(held_blocks), 40)
            self.assertEqual({index for index, _, _ in held_blocks}, {3})

            output = Path(directory, 'policy.bbmodel')
            argv = ['--output', str(output), '--epochs', '1', '--hidden', '8',
                    '--validation-inputs', str(valid_folder), '--', str(train_folder)]
            messages = io.StringIO()
            with redirect_stdout(messages):
                self.assertEqual(trainer.main(argv), 0)
            self.assertTrue(output.exists())
            self.assertIn('150 training and 40 validation samples', messages.getvalue())

            with self.assertRaises(SystemExit), open(os.devnull, 'w') as quiet, redirect_stderr(quiet), redirect_stdout(quiet):
                trainer.main(['--output', str(output), '--validation-inputs', str(train_folder), '--',
                              str(train_folder)])

            # A validation link to a training file is a duplicate, and the training file stays.
            Path(valid_folder, 'copy.bbtrain').unlink()
            try:
                Path(valid_folder, 'link.bbtrain').symlink_to(Path(train_folder, '1.bbtrain'))
            except OSError as error:
                if os.name != 'nt':
                    raise
                self.skipTest(f'Windows allows links only with an extra right: {error}')
            messages = io.StringIO()
            with redirect_stdout(messages):
                self.assertEqual(trainer.main(argv), 0)
            self.assertIn('150 training and 40 validation samples', messages.getvalue())

    def test_batches_cover_every_sample_once(self):
        rng = np.random.default_rng(6)
        with self.folder() as directory:
            count = 3 * trainer.BLOCK_ROWS + 17
            samples = rule_samples(rng, count)
            samples['time'] = np.arange(count)
            Path(directory, 'big.bbtrain').write_bytes(training_bytes(samples))
            files = trainer.open_files([directory], log=lambda message: None)
            blocks = [(0, start, min(start + trainer.BLOCK_ROWS, count))
                      for start in range(0, count, trainer.BLOCK_ROWS)]
            seen = []
            for features, labels in trainer.batches(files, blocks, 1000, rng):
                self.assertLessEqual(len(features), 1000)
                self.assertEqual(len(features), len(labels['yaw_bin']))
                seen.append(features[:, 0])
            np.testing.assert_array_equal(np.sort(np.concatenate(seen)), np.sort(samples['features'][:, 0]))


if __name__ == '__main__':
    unittest.main()
