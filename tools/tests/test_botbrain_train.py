"""Check the bot brain trainer's gradients, file formats and learning on synthetic data."""
from contextlib import nullcontext, redirect_stderr, redirect_stdout
import gc
import io
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_train as trainer

np = trainer.np
RATE_EDGES = (2.0, 5.0, 10.0, 20.0, 35.0, 55.0, 80.0, 110.0, 150.0,
              200.0, 270.0, 360.0, 480.0, 640.0, 850.0, 1150.0, 1600.0, 2400.0)
TURN_BIN = trainer.RATE_ZERO_BIN + 7


def training_bytes(samples, feature_version=trainer.FEATURE_VERSION,
                   previous=(trainer.PREVIOUS_ACTION_OFFSET, trainer.PREVIOUS_ACTION_FEATURES), map_name='room'):
    """A .bbtrain file as demo2snap --train writes it."""
    count = trainer.FEATURE_COUNT
    header = bytearray(trainer.TRAINING_HEADER_BYTES)
    header[:8] = trainer.TRAINING_MAGIC
    struct.pack_into('<7I2fI', header, 8, trainer.TRAINING_VERSION, trainer.TRAINING_HEADER_BYTES, feature_version,
                     count, 2 * count + trainer.TRAINING_LABEL_BYTES, trainer.RATE_BIN_COUNT, len(RATE_EDGES),
                     1.0 / 32.0, 3200.0, trainer.BUTTON_COUNT)
    header[48:48 + len(map_name)] = map_name.encode()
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


def set_rows(samples, feature, count):
    """Makes a feature of the samples a flag that is 1 in the first count rows only."""
    samples['features'][:, feature] = np.arange(len(samples)) < count


def flag_files(directory, counts, feature=300, samples=600):
    """Opened files whose feature is a flag, set in counts[i] rows of file i."""
    rng = np.random.default_rng(13)
    for index, count in enumerate(counts):
        rows = rule_samples(rng, samples)
        set_rows(rows, feature, count)
        Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(rows))
    return trainer.open_files([directory], log=lambda message: None)


UNKNOWN_WEAPONS_LINE = r'^ignored in every training set, .*: enemy0\.weapon0 \d+, .*mate3\.weapon0 \d+$'
ROW_DIGIT = 1024  # Half precision holds every whole number up to 2048.


def numbered_samples(file_number, count):
    """Samples that say in their features which file and row they are."""
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    rows = np.arange(count)
    samples['features'][:, 0] = file_number
    samples['features'][:, 1] = rows // ROW_DIGIT
    samples['features'][:, 2] = rows % ROW_DIGIT
    return samples


def rows_of(features):
    """(file number, row) of numbered samples, one row each."""
    numbers = features[:, :3].astype(np.int64)
    return np.stack([numbers[:, 0], numbers[:, 1] * ROW_DIGIT + numbers[:, 2]], axis=1)


def write_maps(directory, maps):
    """One file of numbered samples for each (map name, sample count)."""
    for number, (map_name, count) in enumerate(maps):
        Path(directory, f'{number}.bbtrain').write_bytes(
            training_bytes(numbered_samples(number, count), map_name=map_name))
    return trainer.open_files([directory], log=lambda message: None)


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

    def test_a_batch_in_parts_has_the_gradients_of_the_whole(self):
        rng = np.random.default_rng(41)
        for sizes, rows in (([7, 3], 1), ([20, 16, 5], 3), ([20, 16, 16, 5], 10), ([40, 32, 24, 1], 997)):
            network = trainer.Network(sizes, rng)
            network.biases = [rng.standard_normal(value.shape).astype(np.float32) for value in network.biases]
            inputs = rng.standard_normal((rows, sizes[0])).astype(np.float32)
            slope = rng.standard_normal((rows, sizes[-1])).astype(np.float32)
            before = inputs.copy(), slope.copy()

            # Written out: what goes back through a layer is what its positive outputs pass on.
            layers, gradient = [inputs.astype(np.float64)], slope.astype(np.float64)
            for weights, bias in zip(network.weights[:-1], network.biases):
                layers.append(np.maximum(layers[-1] @ weights.T + bias, 0.0))
            whole = []
            for weights, layer in zip(network.weights[::-1], layers[::-1]):
                whole.append((gradient.T @ layer, gradient.sum(axis=0)))
                gradient = (gradient @ weights) * (layer > 0.0)
            whole = [weights for weights, _ in whole[::-1]] + [bias for _, bias in whole[::-1]]

            def learn(part):
                return network.backward(network.forward(inputs[part]), slope[part]), float(len(part))

            gradients, seen = trainer.add_parts(learn, np.arange(rows))
            self.assertEqual(seen, rows)
            for found, wanted in zip(gradients, whole, strict=True):
                np.testing.assert_allclose(found, wanted, rtol=1e-4, atol=1e-4)
            for given, kept in zip((inputs, slope), before):
                np.testing.assert_array_equal(given, kept)

    def test_parts_do_not_depend_on_threads_or_on_which_is_done_first(self):
        # In 32 bits the sum of these depends on their order.
        values = np.array([1e8, 1.0, -1e8, 1.0], np.float32)
        self.assertNotEqual(sum(values), sum(values[::-1]))

        def learn(pause):
            def work(rows, others):
                time.sleep(pause[rows[0]] if len(rows) else 0.0)
                return [values[rows].sum(keepdims=True)], np.array([len(rows), len(others)])
            return work

        found = []
        for threads in (1, 2, 8):
            for pause in ([0.0, 0.01, 0.02, 0.03], [0.03, 0.02, 0.01, 0.0]):
                with mock.patch.object(trainer, 'THREADS', threads):
                    (total,), counts = trainer.add_parts(learn(pause), np.arange(4), np.arange(9))
                    self.assertEqual(trainer.spread(lambda item: time.sleep(pause[item]) or item, range(4)),
                                     [0, 1, 2, 3])
                self.assertEqual(list(counts), [4, 9])
                found.append(float(total[0]))
        self.assertEqual(found, [float(sum(values))] * len(found))

    def test_work_that_spreads_more_work_ends(self):
        with mock.patch.object(trainer, 'THREADS', 2):
            found = trainer.spread(lambda item: trainer.spread(lambda other: (item, other), range(3)), range(4))
        self.assertEqual(found, [[(item, other) for other in range(3)] for item in range(4)])

    def test_samples_are_read_without_mapping_the_file(self):
        samples = numbered_samples(1, 50)
        with self.folder() as directory:
            path = Path(directory, 'a.bbtrain')
            path.write_bytes(training_bytes(samples))
            file = trainer.TrainingFile(path)
            np.testing.assert_array_equal(file.read(np.array([3, 3, 49])), samples[[3, 3, 49]])
            # A stretch that the file is too short for ends with it.
            np.testing.assert_array_equal(file.read([5, 45], 10), samples[[*range(5, 15), *range(45, 50)]])
            self.assertNotIn('samples', vars(file))
            np.testing.assert_array_equal(file.samples, samples)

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

    def fit(self, counts, **options):
        """The scale of a flag set in counts[i] rows of file i, and what the fit prints."""
        with self.folder() as directory:
            files = flag_files(directory, counts, **options)
            messages = []
            standardize = trainer.Standardizer.fit(files, trainer.file_blocks(files, range(len(files))),
                                                   messages.append)
        self.assertRegex(messages.pop(0), UNKNOWN_WEAPONS_LINE)
        return standardize.scale[300], messages

    def test_rare_flags_are_ignored(self):
        self.assertEqual((trainer.RARE_FLAG_ROWS, trainer.RARE_FLAG_FILES), (1000, 3))
        name = trainer.feature_names()[300]
        scale, messages = self.fit([333, 333, 333, 0])
        self.assertEqual(scale, 0.0)
        self.assertEqual(messages, ['flags ignored, set in fewer than 1000 training rows or 3 training recordings:',
                                    f'  {name}: 999 rows, 3 recordings'])
        scale, messages = self.fit([334, 333, 333, 0])
        self.assertGreater(scale, 0.0)
        self.assertEqual(messages, [])

    def test_flags_of_few_recordings_are_ignored(self):
        scale, messages = self.fit([600, 599, 0, 0])
        self.assertEqual(scale, 0.0)
        self.assertRegex(messages[-1], r': 1199 rows, 2 recordings$')
        # Rows are counted by recording wherever the blocks and the batches of the fit end.
        with mock.patch.object(trainer, 'BLOCK_ROWS', 64), mock.patch.object(trainer, 'SHUFFLE_BLOCKS', 3):
            self.assertRegex(self.fit([500, 499, 0, 0])[1][-1], r': 999 rows, 2 recordings$')
            self.assertGreater(self.fit([599, 599, 1, 0])[0], 0.0)

    def test_only_training_recordings_count_for_flags(self):
        with self.folder() as directory:
            files = flag_files(directory, [500, 500, 500])
            fitted = trainer.Standardizer.fit(files, trainer.file_blocks(files, [0, 1]), lambda message: None)
            self.assertEqual(fitted.scale[300], 0.0)
            messages = []
            _, standardize, _ = trainer.train(
                files, hidden=[4], epochs=1, batch=256, learning_rate=1e-3, validation=0.2, previous_dropout=0.3,
                patience=1, seed=0, log=messages.append, held_files={2})
            self.assertEqual(standardize.scale[300], 0.0)
            self.assertTrue(any('1000 rows, 2 recordings' in message for message in messages), messages)

    def test_rare_numbers_are_not_flags(self):
        for value in (0.5, 2.0, -1.0):
            with self.folder() as directory:
                files = flag_files(directory, [2, 0, 0, 0])
                samples = np.array(files[0].samples)
                samples['features'][1, 300] = value
                # Windows writes no file anew that is still mapped.
                del files
                gc.collect()
                Path(directory, '0.bbtrain').write_bytes(training_bytes(samples))
                files = trainer.open_files([directory], log=lambda message: None)
                messages = []
                standardize = trainer.Standardizer.fit(files, trainer.file_blocks(files, range(4)), messages.append)
                self.assertGreater(standardize.scale[300], 0.0, value)
                self.assertEqual(len(messages), 1, messages)

    def test_flags_never_set_are_named(self):
        scale, messages = self.fit([0, 0, 0])
        self.assertEqual(scale, 0.0)
        self.assertEqual(messages, [f'always 0 in training, so ignored: {trainer.feature_names()[300]}'])

    def test_unknown_weapons_are_ignored_however_often_they_are_set(self):
        names = trainer.feature_names()
        unknown = [f'enemy{slot}.weapon0' for slot in range(5)] + [f'mate{slot}.weapon0' for slot in range(4)]
        # Their neighbours, and the player's own empty hands, count as any flag does.
        known = ['enemy0.ducking', 'enemy0.weapon1', 'enemy4.weapon5', 'mate0.weapon1', 'self.weapon0']
        rng = np.random.default_rng(13)
        # Often, too rarely for any flag, and never: they are named once, and in one place.
        for count in (500, 5, 0):
            with self.folder() as directory:
                for index in range(4):
                    samples = rule_samples(rng, 600)
                    for name in unknown:
                        set_rows(samples, names.index(name), count)
                    for name in known:
                        set_rows(samples, names.index(name), 500)
                    Path(directory, f'{index}.bbtrain').write_bytes(training_bytes(samples))
                files = trainer.open_files([directory], log=lambda message: None)
                messages = []
                standardize = trainer.Standardizer.fit(files, trainer.file_blocks(files, range(4)), messages.append)
            scale = dict(zip(names, standardize.scale))
            self.assertEqual({name: scale[name] for name in unknown}, dict.fromkeys(unknown, 0.0))
            for name in known:
                self.assertGreater(scale[name], 0.0, name)
            self.assertEqual(len(messages), 1, messages)
            self.assertIn(', '.join(f'{name} {4 * count}' for name in unknown), messages[0])

    def test_exported_model_ignores_rare_flags(self):
        with self.folder() as directory:
            flag_files(directory, [0, 40, 40, 40, 0, 0])
            output = Path(directory, 'policy.bbmodel')
            messages = io.StringIO()
            with redirect_stdout(messages):
                self.assertEqual(trainer.main(['--output', str(output), '--epochs', '2', '--hidden', '8',
                                               '--', str(directory)]), 0)
            self.assertIn(trainer.feature_names()[300], messages.getvalue())
            network, standardize = trainer.read_model(output)
            features = np.array(trainer.TrainingFile(Path(directory, '0.bbtrain')).samples['features'][:32])
            unset = network.forward(standardize(features))[-1]
            features[:, 300] = 1
            np.testing.assert_array_equal(network.forward(standardize(features))[-1], unset)
            features[:, 0] += 1
            self.assertFalse(np.array_equal(network.forward(standardize(features))[-1], unset))

    def test_feature_names_follow_the_server(self):
        names = trainer.feature_names()
        self.assertEqual((len(names), len(set(names))), (trainer.FEATURE_COUNT, trainer.FEATURE_COUNT))
        self.assertEqual(names[trainer.PREVIOUS_ACTION_OFFSET], 'previous.known')
        self.assertEqual(names[trainer.PREVIOUS_ACTION_OFFSET + trainer.PREVIOUS_ACTION_FEATURES], 'ray.eye0')
        source = Path(__file__).resolve().parents[2] / 'src/botbrain/features.cpp'
        function = source.read_text(encoding='utf-8').split('const char *FeatureName(int index) {')[1].split('\n}\n')[0]
        lists = [re.findall(r'"(\w+)"', part)
                 for part in re.findall(r'const char \*name\s*:\s*\{(.*?)\}', function, re.S)]
        self.assertGreater(len(lists), 5)
        ends = [name.split('.')[1] for name in names]
        for words in lists:
            self.assertTrue(any(ends[start:start + len(words)] == words for start in range(len(ends))), words)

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

    def test_batches_without_draws_keep_their_order(self):
        """The order and the use of the generator before maps could be balanced."""
        with self.folder() as directory, mock.patch.object(trainer, 'BLOCK_ROWS', 16), \
                mock.patch.object(trainer, 'SHUFFLE_BLOCKS', 4):
            files = write_maps(directory, [('a', 200), ('b', 70)])
            blocks = trainer.file_blocks(files, [0, 1])
            # Shuffling throws some draws away, which can hide a draw too many: several seeds.
            for seed in range(8):
                rng, reference = np.random.default_rng(seed), np.random.default_rng(seed)
                order = [blocks[index] for index in reference.permutation(len(blocks))]
                expected = []
                for group in range(0, len(order), 4):
                    rows = np.concatenate([[(index, row) for row in range(start, stop)]
                                           for index, start, stop in order[group:group + 4]])
                    expected.append(rows[reference.permutation(len(rows))])
                seen = [rows_of(features) for features, _ in trainer.batches(files, blocks, 10, rng)]
                np.testing.assert_array_equal(np.concatenate(seen), np.concatenate(expected))
                self.assertEqual(rng.random(), reference.random())

    def test_training_without_balance_leaves_the_generator_alone(self):
        original = trainer.batches
        with self.folder() as directory:
            for index in range(5):
                Path(directory, f'{index}.bbtrain').write_bytes(
                    training_bytes(rule_samples(np.random.default_rng(index), 60)))
            files = trainer.open_files([directory], log=lambda message: None)
            for seed in range(3):
                states = []

                def spy(files, blocks, batch, rng=None, *others):
                    if rng is not None:
                        states.append(rng.bit_generator.state)
                    return original(files, blocks, batch, rng, *others)

                with mock.patch.object(trainer, 'batches', spy):
                    # Without a learning rate the weights stay as they were drawn.
                    network, _, _ = trainer.train(files, hidden=[8], epochs=1, batch=64, learning_rate=0.0,
                                                  validation=0.2, previous_dropout=0.3, patience=1, seed=seed,
                                                  log=lambda message: None)
                reference = np.random.default_rng(seed)
                drawn = trainer.Network([trainer.FEATURE_COUNT, 8, trainer.OUTPUT_COUNT], reference)
                trainer.Network([trainer.FEATURE_COUNT, trainer.OUTPUT_COUNT], reference)  # The prior's.
                for weights, expected in zip(network.weights, drawn.weights):
                    np.testing.assert_array_equal(weights, expected)
                self.assertEqual(states, [reference.bit_generator.state])

    def test_balanced_maps_get_their_shares(self):
        with self.folder() as directory:
            # A quarter of the largest map's time doubles the rate; a 64th would
            # make it eight times as high, and four is the limit.
            counts = [6400, 1600, 100]
            files = write_maps(directory, zip(['large', 'middle', 'small'], counts))
            blocks = trainer.file_blocks(files, range(3))
            draws = trainer.balance_blocks(files, blocks, log=lambda message: None)
            epoch = sum(counts)
            scale = epoch / (6400 + 2 * 1600 + 4 * 100)
            np.testing.assert_allclose([draws[blocks.index((index, 0, min(count, trainer.BLOCK_ROWS)))]
                                        for index, count in enumerate(counts)], [scale, 2 * scale, 4 * scale])

            rng = np.random.default_rng(5)
            drawn = [np.zeros(count) for count in counts]
            epochs = 40
            for _ in range(epochs):
                rows = np.concatenate([rows_of(features)
                                       for features, _ in trainer.batches(files, blocks, 1000, rng, draws)])
                # An epoch keeps its size, and each map its share of it.
                self.assertEqual(len(rows), epoch)
                for index, share in enumerate((0.64, 0.32, 0.04)):
                    times = np.bincount(rows[rows[:, 0] == index, 1], minlength=counts[index])
                    self.assertLessEqual(abs(times.sum() - share * epoch), 1)
                    # Evenly within a recording: counts differ by one at most.
                    self.assertLessEqual(times.max() - times.min(), 1)
                    drawn[index] += times
            for index, factor in enumerate((1, 2, 4)):
                tenths = [part.mean() / epochs for part in np.array_split(drawn[index], 10)]
                np.testing.assert_allclose(tenths, factor * scale, rtol=0.06)

    def test_shares_are_printed(self):
        hour = round(3600 / trainer.DECISION_SECONDS)
        files = [SimpleNamespace(map_name=name, count=hours * hour)
                 for name, hours in (('small', 1), ('large', 64), ('middle', 16))]
        messages = []
        trainer.balance_blocks(files, trainer.file_blocks(files, range(3)), log=messages.append)
        self.assertEqual(messages, [
            f'balanced maps: an epoch draws {81 * hour} samples, as many as there are',
            '  large    64.00 h, share  79.0 % ->  64.0 %, each sample 0.81 times an epoch',
            '  middle   16.00 h, share  19.8 % ->  32.0 %, each sample 1.62 times an epoch',
            '  small     1.00 h, share   1.2 % ->   4.0 %, each sample 3.24 times an epoch'])

    def test_balanced_buffers_mix_the_files(self):
        with self.folder() as directory, mock.patch.object(trainer, 'BLOCK_ROWS', 16), \
                mock.patch.object(trainer, 'SHUFFLE_BLOCKS', 20):
            files = write_maps(directory, [('large', 640)] * 10 + [('small', 160)])
            blocks = trainer.file_blocks(files, range(11))
            draws = trainer.balance_blocks(files, blocks, log=lambda message: None)
            order = trainer.balanced_order(blocks, np.array(draws), np.random.default_rng(9))
            # Ten files in file order would leave one or two of them in each buffer.
            for start in range(0, len(order) - 20, 20):
                buffer = {part[0] for part in order[start:start + 20]}
                self.assertGreaterEqual(len(buffer - {10}), 5, start)

    def test_every_block_gets_its_draws_over_the_epochs(self):
        blocks = [(index, 0, count) for index, count in enumerate([1, 3, 2, 1, 5] * 8)]
        rows = np.array([stop for _, _, stop in blocks])
        # As balance_blocks gives them: the draws of one epoch add up to all samples.
        draws = np.where(np.arange(len(blocks)) % 2, 2.3, 0.7)
        draws *= rows.sum() / (rows * draws).sum()
        rng = np.random.default_rng(10)
        drawn = np.zeros(len(blocks))
        epochs = 3000
        for _ in range(epochs):
            order = trainer.balanced_order(blocks, draws, rng)
            counts = [part[3] if len(part) > 3 else part[2] for part in order]
            self.assertEqual(sum(counts), rows.sum())
            np.add.at(drawn, [part[0] for part in order], counts)
        np.testing.assert_allclose(drawn / epochs, rows * draws, atol=0.05)

    def test_a_large_epoch_keeps_its_size(self):
        """Running sums of many blocks are not whole numbers; the epoch is, whatever is drawn."""
        rng = np.random.default_rng(11)
        files = [SimpleNamespace(map_name=f'map{min(index // 100, 20)}', count=int(count))
                 for index, count in enumerate(rng.integers(5000, 50000, 2600))]
        blocks = trainer.file_blocks(files, range(len(files)))
        draws = np.array(trainer.balance_blocks(files, blocks, log=lambda message: None))
        for offset in (0.0, 0.5, np.nextafter(1.0, 0.0)):
            fixed = SimpleNamespace(random=lambda count=None: offset if count is None else np.zeros(count))
            order = trainer.balanced_order(blocks, draws, fixed)
            self.assertEqual(sum(part[3] if len(part) > 3 else part[2] - part[1] for part in order),
                             trainer.block_rows(blocks))

    def test_balanced_copies_lie_in_different_buffers(self):
        with self.folder() as directory, mock.patch.object(trainer, 'BLOCK_ROWS', 16), \
                mock.patch.object(trainer, 'SHUFFLE_BLOCKS', 4):
            files = write_maps(directory, [('large', 3200), ('small', 150), ('other', 40)])
            blocks = trainer.file_blocks(files, range(3))
            draws = trainer.balance_blocks(files, blocks, log=lambda message: None)
            self.assertGreater(max(draws), 3.0)
            rng = np.random.default_rng(8)
            for _ in range(20):
                # One batch is one buffer here.
                for features, _ in trainer.batches(files, blocks, 16 * 4, rng, draws):
                    rows = rows_of(features)
                    self.assertEqual(len(np.unique(rows, axis=0)), len(rows))

    def test_names_of_one_map_count_together(self):
        with self.folder() as directory:
            files = write_maps(directory, [('de_big', 1600), ('DE_big', 1600), ('mill_a', 100), ('mill_b', 100),
                                           ('Mill_C', 200), ('yard', 400)])
            blocks = trainer.file_blocks(files, range(6))
            draws = trainer.balance_blocks(files, blocks, same_maps=[('MILL_a', 'mill_b'), ('mill_c', 'mill_a')],
                                           log=lambda message: None)
            # Spelling never makes another map, and the three mills hold as much as the yard.
            np.testing.assert_allclose(np.array(draws) / draws[0], [1, 1, 8 ** 0.5, 8 ** 0.5, 8 ** 0.5, 8 ** 0.5])
            # A name between two others joins them, also when all its recordings validate.
            draws = trainer.balance_blocks(files, blocks, same_maps=[('mill_a', 'held'), ('held', 'yard')],
                                           log=lambda message: None)
            np.testing.assert_allclose(np.array(draws)[[2, 5]] / draws[0], [(3200 / 500) ** 0.5] * 2)

    def test_balance_option_changes_training_only(self):
        rng = np.random.default_rng(12)
        with self.folder() as directory:
            train_folder = Path(directory, 'train')
            valid_folder = Path(directory, 'valid')
            train_folder.mkdir()
            valid_folder.mkdir()
            for name, count in (('large', 800), ('small', 50)):
                Path(train_folder, f'{name}.bbtrain').write_bytes(
                    training_bytes(rule_samples(rng, count), map_name=name))
            # The validation files' time counts for no map.
            Path(valid_folder, 'held.bbtrain').write_bytes(training_bytes(rule_samples(rng, 900), map_name='small'))

            def run(*options):
                output = Path(directory, 'policy.bbmodel')
                messages = io.StringIO()
                with redirect_stdout(messages):
                    self.assertEqual(trainer.main(['--output', str(output), '--epochs', '2', '--hidden', '8', *options,
                                                   '--validation-inputs', str(valid_folder), '--',
                                                   str(train_folder)]), 0)
                return messages.getvalue(), output.read_bytes()

            plain, plain_model = run()
            balanced, balanced_model = run('--balance-maps')
            self.assertNotIn('small', plain)
            self.assertRegex(balanced, r'small .*\b5\.9 %.*\b20\.0 %')
            self.assertLess(balanced.index('20.0 %'), balanced.index('epoch 1'))
            self.assertNotEqual(plain_model, balanced_model)

            def prior(text):
                return next(line for line in text.splitlines() if line.startswith('prior only'))

            self.assertEqual(prior(plain), prior(balanced))
            # The last improvement's validation loss is the plain loss of the held file.
            network, standardize = trainer.read_model(Path(directory, 'policy.bbmodel'))
            files = trainer.open_files([valid_folder], log=lambda message: None)
            held = trainer.evaluate(network, standardize, files, trainer.file_blocks(files, [0]))
            self.assertIn(f'validation {trainer.describe(held)}', balanced)

            self.assertRegex(run('--balance-maps', '--same-map', 'large=small')[0], r'large=small .*\b100\.0 %')
            self.assertRegex(run('--balance-maps', '--same-map', ' Large = small ')[0], r'large=small .*\b100\.0 %')
            # A name that only validation files have is no mistake.
            Path(valid_folder, 'other.bbtrain').write_bytes(training_bytes(rule_samples(rng, 30), map_name='other'))
            self.assertRegex(run('--balance-maps', '--same-map', 'small=other')[0], r'small .*\b20\.0 %')

            for options, message in ((['--same-map', 'large=small'], 'needs --balance-maps'),
                                     (['--balance-maps', '--same-map', 'large'], 'takes two names'),
                                     (['--balance-maps', '--same-map', 'large= '], 'takes two names'),
                                     (['--balance-maps', '--same-map', 'large=smal'], 'smal.*large, other, small')):
                errors = io.StringIO()
                # Mistakes are told before all the files are read.
                with self.assertRaises(SystemExit), redirect_stderr(errors), \
                        mock.patch.object(trainer.TrainingFile, 'digest', side_effect=AssertionError('read a file')):
                    run(*options)
                self.assertRegex(errors.getvalue(), message)
            with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
                trainer.main(['--evaluate', str(Path(directory, 'policy.bbmodel')), '--balance-maps',
                              str(valid_folder)])


if __name__ == '__main__':
    unittest.main()
