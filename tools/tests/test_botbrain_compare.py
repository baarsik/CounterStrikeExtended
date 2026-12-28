"""Check the comparison of bot brain models on made-up losses and recordings."""
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_compare as compare
import botbrain_train as trainer
from test_botbrain_train import rule_samples, training_bytes

np = trainer.np


@unittest.skipIf(np is None, 'numpy is not installed')
class PairedDifferenceTest(unittest.TestCase):
    def test_student_quantiles(self):
        # Two-sided 95 % points of the usual tables.
        for freedom, expected in ((1, 12.706), (2, 4.303), (3, 3.182), (4, 2.776), (10, 2.228), (33, 2.035),
                                  (100, 1.984)):
            self.assertAlmostEqual(compare.student_quantile(freedom), expected, places=3)

    def test_equal_recordings_give_the_textbook_range(self):
        base = np.full(5, 4.0)
        extra = np.array([0.04, 0.08, -0.02, 0.06, 0.04])
        difference = compare.paired_difference(np.full(5, 100), base, base + extra, list('abcde'))
        self.assertAlmostEqual(difference.percent, 100 * extra.mean() / 4)
        self.assertAlmostEqual(difference.half_range, 100 * 2.7764 * extra.std(ddof=1) / 5 ** 0.5 / 4, places=4)
        self.assertEqual(difference.matches, 5)

    def test_long_recordings_count_more(self):
        difference = compare.paired_difference(np.array([300, 100]), np.array([2.0, 4.0]), np.array([2.2, 4.0]), 'ab')
        self.assertAlmostEqual(difference.percent, 100 * (300 * 0.2) / (300 * 2 + 100 * 4))

    def test_the_error_is_taken_over_matches(self):
        rows, base = np.full(6, 100), np.full(6, 4.0)
        other = base + np.array([0.1, 0.1, 0.1, 0.0, 0.0, 0.0])
        apart = compare.paired_difference(rows, base, other, list('abcdef'))
        # Three players of one match err together, so they are one observation.
        together = compare.paired_difference(rows, base, other, list('aaabbb'))
        self.assertEqual((apart.matches, together.matches), (6, 2))
        self.assertAlmostEqual(apart.percent, together.percent)
        self.assertGreater(together.half_range, 5 * apart.half_range)
        # Two matches of 1.25 and 0 %: half their distance, times the quantile of one degree of freedom.
        self.assertAlmostEqual(together.half_range, 12.7062 * 2.5 / 2, places=3)

    def test_a_steady_factor_has_no_range_and_one_match_has_none(self):
        base = np.array([2.0, 3.0, 7.0])
        steady = compare.paired_difference(np.array([10, 50, 20]), base, 1.01 * base, 'abc')
        self.assertAlmostEqual(steady.percent, 1.0)
        self.assertAlmostEqual(steady.half_range, 0.0)
        self.assertIsNone(compare.paired_difference(np.array([10, 50]), base[:2], base[:2] + 1, 'aa').half_range)


@unittest.skipIf(np is None, 'numpy is not installed')
class CompareTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.recordings = self.folder / 'held'
        self.recordings.mkdir()
        rng = np.random.default_rng(3)
        # name, map, samples, match
        self.made = [('aa01', 'de_one', 300, 'm1'), ('aa02', 'De_One', 200, 'm1'), ('ab03', 'de_one', 250, 'm2'),
                     ('bb04', 'de_two', 150, 'm3'), ('bb05', 'de_two', 350, 'm4')]
        for name, map_name, count, _ in self.made:
            samples = rule_samples(rng, count)
            (self.recordings / f'{name}.bbtrain').write_bytes(training_bytes(samples, map_name=map_name))
        self.matches = self.folder / 'split.tsv'
        self.matches.write_text('sha1\tmap\tmatch\n' + ''.join(f'{name}\t{place}\t{match}\n'
                                                               for name, place, _, match in self.made))
        self.models = []
        for index in range(2):
            network = trainer.Network([trainer.FEATURE_COUNT, 6, trainer.OUTPUT_COUNT], rng)
            network.weights[-1] *= 40
            standardize = trainer.Standardizer(np.zeros(trainer.FEATURE_COUNT), np.ones(trainer.FEATURE_COUNT))
            self.models.append(self.folder / f'model{index}.bbmodel')
            trainer.write_model(self.models[-1], network, standardize, trainer.TrainingFile(
                self.recordings / 'aa01.bbtrain'))

    def run_tool(self, *options, models=None):
        messages = io.StringIO()
        with redirect_stdout(messages):
            self.assertEqual(compare.main(['--models', *map(str, models or self.models), *options, '--',
                                           str(self.recordings)]), 0)
        return messages.getvalue()

    def fail_tool(self, *options):
        errors = io.StringIO()
        with self.assertRaises(SystemExit), redirect_stderr(errors), redirect_stdout(io.StringIO()):
            compare.main(['--models', *map(str, self.models), *options, '--', str(self.recordings)])
        return errors.getvalue()

    def test_losses_are_the_trainers(self):
        table = self.folder / 'losses.tsv'
        text = self.run_tool('--matches', str(self.matches), '--table', str(table))
        rows = [line.split('\t') for line in table.read_text().splitlines()]
        self.assertEqual(rows[0], ['recording', 'map', 'match', 'samples', 'with previous 1', 'without previous 1',
                                   'with previous 2', 'without previous 2'])
        self.assertEqual([row[0] for row in rows[1:]], [name for name, _, _, _ in self.made])
        losses = {}
        for row, (name, place, count, match) in zip(rows[1:], self.made):
            self.assertEqual(row[1:4], [place.lower(), match, str(count)])
            files = trainer.open_files([self.recordings / f'{name}.bbtrain'])
            for index, model in enumerate(self.models):
                parts = trainer.report(*trainer.read_model(model), files, trainer.file_blocks(files, [0]))
                expected = [sum(part.values()) for part in parts]
                np.testing.assert_allclose([float(value) for value in row[4 + 2 * index:6 + 2 * index]], expected,
                                           rtol=1e-5)
                losses.setdefault(name, []).append(expected)
        # The map's losses are over its samples, whatever the spelling of its name.
        counts = np.array([300, 200, 250])
        # By model, then with and without the previous decision.
        means = np.tensordot(counts, [losses[name] for name in ('aa01', 'aa02', 'ab03')], 1) / counts.sum()
        with_previous, without = 100 * (means[1] / means[0] - 1)
        line = next(line for line in text.splitlines() if line.startswith('de_one'))
        self.assertRegex(line, r'^de_one +3 +2 ')
        self.assertRegex(line, re.escape(f'{means[0, 1]:.4f}') + ' +' + re.escape(f'{means[1, 1]:.4f}')
                         + ' +' + re.escape(f'{without:+.2f} +- ') + r'\S+ +' + re.escape(f'{with_previous:+.2f} +- '))
        self.assertRegex(text, r'\nall +5 +4 ')

    def test_a_model_against_itself_differs_nowhere(self):
        text = self.run_tool('--matches', str(self.matches), models=[self.models[0]] * 2)
        self.assertIn('the same contents', text)
        for line in text.splitlines():
            if line.startswith(('de_', 'all ')):
                self.assertEqual(line.count('+0.00 +- 0.00'), 2, line)

    def test_every_model_is_compared_with_the_first(self):
        text = self.run_tool('--matches', str(self.matches), models=[*self.models, self.models[0]])
        self.assertIn('model 2 against model 1', text)
        self.assertIn('model 3 against model 1', text)
        self.assertNotIn('model 3 against model 2', text)
        self.assertRegex(text.split('model 3 against model 1')[1], r'\nall .*\+0\.00 \+- 0\.00 +\+0\.00 \+- 0\.00')

    def test_recordings_can_be_left_out(self):
        text = self.run_tool('--matches', str(self.matches), '--leave-out', 'bb05')
        whole, without = text.split('without bb05')
        self.assertRegex(whole, r'\nde_two +2 +2 ')
        self.assertRegex(whole, r'\nall +5 +4 ')
        self.assertRegex(without, r'\nde_two +1 +1 .* \+- \?')
        self.assertRegex(without, r'\nall +4 +3 ')
        # Other maps are as they were.
        self.assertNotIn('\nde_one', without.split('highest')[0])
        self.assertRegex(self.fail_tool('--leave-out', 'b'), 'b fits 2 recordings')
        self.assertRegex(self.fail_tool('--leave-out', 'cc'), 'cc fits 0 recordings')

    def test_the_worst_recordings_are_named(self):
        table = self.folder / 'losses.tsv'
        text = self.run_tool('--matches', str(self.matches), '--worst', '2', '--table', str(table))
        highest = {}
        for line in table.read_text().splitlines()[1:]:
            name, *_, without_first, _, without_second = line.split('\t')
            highest[name] = max(float(without_first), float(without_second))
        worst = text.split('highest losses')[1].splitlines()[2:]
        self.assertEqual([line.split()[0] for line in worst], sorted(highest, key=highest.get, reverse=True)[:2])

    def test_losses_that_are_not_finite_end_with_an_error(self):
        broken = self.recordings / 'ab03.bbtrain'
        samples = np.array(trainer.TrainingFile(broken).samples)
        samples['features'][7, 0] = np.nan
        broken.write_bytes(training_bytes(samples, map_name='de_one'))
        # A bias past the largest number breaks every recording, of the second model only.
        network, standardize = trainer.read_model(self.models[1])
        network.biases[-1][trainer.OUTPUT_YAW] = np.inf
        overflowing = self.folder / 'overflowing.bbmodel'
        trainer.write_model(overflowing, network, standardize, trainer.TrainingFile(broken))
        table = self.folder / 'losses.tsv'
        for models, expected in ((self.models, {'ab03': 'model 1, model 2'}),
                                 ([self.models[0], overflowing],
                                  {name: 'model 1, model 2' if name == 'ab03' else 'model 2'
                                   for name, _, _, _ in self.made})):
            table.unlink(missing_ok=True)
            messages, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(messages), redirect_stderr(errors), np.errstate(all='ignore'):
                code = compare.main(['--models', *map(str, models), '--table', str(table), '--worst', '1', '--',
                                     str(self.recordings)])
            self.assertEqual(code, 1)
            named = dict(re.findall(r'^  (\w+): (.*)$', errors.getvalue(), re.M))
            self.assertEqual(named, expected)
            # The table shows them all, and no numbers follow that a broken loss went into.
            self.assertEqual(len(table.read_text().splitlines()), 1 + len(self.made))
            self.assertIn('nan', table.read_text())
            self.assertNotIn('against model 1', messages.getvalue())

    def test_one_infinite_loss_is_enough(self):
        for mode in (compare.WITH, compare.WITHOUT):
            losses = np.ones((2, len(self.made), len(compare.MODES)))
            losses[1, 3, mode] = np.inf
            errors = io.StringIO()
            with mock.patch.object(compare, 'score', return_value=losses), redirect_stderr(errors), \
                    redirect_stdout(io.StringIO()):
                self.assertEqual(compare.main(['--models', *map(str, self.models), '--', str(self.recordings)]), 1)
            self.assertRegex(errors.getvalue(), r'\n  bb04: model 2\n$')

    def test_matches_are_needed_or_told(self):
        self.matches.write_text('sha1\tmatch\naa01\tm1\n')
        self.assertRegex(self.fail_tool('--matches', str(self.matches)), 'no match for 4 recordings: aa02')
        self.matches.write_text('name\tplace\naa01\tm1\n')
        self.assertRegex(self.fail_tool('--matches', str(self.matches)), 'columns sha1 and match')
        text = self.run_tool()
        self.assertIn('every recording counts as a match of its own', text)
        self.assertRegex(text, r'\nall +5 +5 ')


if __name__ == '__main__':
    unittest.main()
