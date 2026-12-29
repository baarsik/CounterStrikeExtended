"""Check the correction of finished models on made-up ones, also as the server reads them."""
from contextlib import redirect_stderr, redirect_stdout
import errno
import io
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_correct as correction
import botbrain_train as trainer

np = trainer.np
ROOT = Path(__file__).resolve().parents[2]
SLOTS = [f'enemy{slot}' for slot in range(5)] + [f'mate{slot}' for slot in range(4)]
ROWS = 40
# Reads a model and rows of features, and writes the outputs of every row, as the server computes them.
PROBE = r'''
#include "model.h"

#include <fstream>
#include <iostream>
#include <iterator>

// Of features.cpp, which needs the maps; only the choice of actions calls it.
void cse::botbrain::RateBinRange(int, float &, float &) {}

int main(int, char **arguments) {
    std::ifstream file(arguments[1], std::ios::binary);
    const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    cse::botbrain::Model model;
    std::string error;
    if (!model.Load(data.data(), data.size(), error)) {
        std::cerr << error;
        return 1;
    }

    std::ifstream rows(arguments[2], std::ios::binary);
    std::ofstream results(arguments[3], std::ios::binary);
    cse::botbrain::Features features;
    cse::botbrain::Outputs outputs;
    while (rows.read(reinterpret_cast<char *>(features.data()), sizeof(features))) {
        model.Evaluate(features, outputs);
        results.write(reinterpret_cast<const char *>(outputs.data()), sizeof(outputs));
    }

    return 0;
}
'''


@unittest.skipIf(np is None, 'numpy is not installed')
class CorrectTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.model = self.folder / 'policy.bbmodel'
        self.output = self.folder / 'corrected.bbmodel'
        self.index = {name: index for index, name in enumerate(trainer.feature_names())}
        rng = np.random.default_rng(5)
        # Means far from 0 and scales of all sizes, as the rifles of teammates have them.
        self.network = trainer.Network([trainer.FEATURE_COUNT, 24, trainer.OUTPUT_COUNT], rng)
        self.network.weights[-1] *= 40
        self.standardize = trainer.Standardizer(rng.uniform(0.1, 0.6, trainer.FEATURE_COUNT),
                                                rng.uniform(1.0, 10.0, trainer.FEATURE_COUNT))
        self.write()
        self.rows = rng.uniform(-1.0, 1.0, (ROWS, trainer.FEATURE_COUNT)).astype(np.float32)
        for slot in SLOTS:
            self.rows[:, self.index[f'{slot}.weapon0']:self.index[f'{slot}.weapon9'] + 1] = 0

    def write(self):
        trainer.write_model(self.model, self.network, self.standardize,
                            SimpleNamespace(decision_seconds=trainer.DECISION_SECONDS, rate_edges=trainer.RATE_EDGES))

    def showing(self, slot, weapon):
        rows = self.rows.copy()
        rows[:, self.index[f'{slot}.weapon{weapon}']] = 1
        return rows

    def outputs(self, path, rows):
        network, standardize = trainer.read_model(path)
        return network.forward(standardize(rows))[-1]

    def run_tool(self, *options):
        messages = io.StringIO()
        with redirect_stdout(messages):
            self.assertEqual(correction.main([str(self.model), str(self.output), *options]), 0)
        return messages.getvalue()

    def fail_tool(self, *arguments):
        errors = io.StringIO()
        with self.assertRaises(SystemExit) as raised, redirect_stderr(errors), redirect_stdout(io.StringIO()):
            correction.main(list(map(str, arguments)))
        self.assertNotEqual(raised.exception.code, 0)
        return errors.getvalue()

    def check(self, expected_weapon):
        """An unknown weapon gives what the expected one gives in the model as it was, or what no
        weapon at all does (None); everything else stays."""
        for slot in SLOTS:
            unknown = self.showing(slot, 0)
            wanted = self.rows if expected_weapon is None else self.showing(slot, expected_weapon)
            self.assertGreater(abs(self.outputs(self.model, unknown) - self.outputs(self.model, wanted)).max(), 0.1)
            np.testing.assert_allclose(self.outputs(self.output, unknown), self.outputs(self.model, wanted),
                                       atol=1e-3, err_msg=slot)
            for weapon in range(1, 10):
                shown = self.showing(slot, weapon)
                np.testing.assert_allclose(self.outputs(self.output, shown), self.outputs(self.model, shown),
                                           atol=1e-3, err_msg=slot)
        np.testing.assert_allclose(self.outputs(self.output, self.rows), self.outputs(self.model, self.rows),
                                   atol=1e-3)

    def test_an_unknown_weapon_is_taken_for_a_rifle(self):
        text = self.run_tool()
        self.assertIn('taken for a rifle: ' + ', '.join(f'{slot}.weapon0' for slot in SLOTS), text)
        self.check(correction.RIFLE)

    def test_an_unknown_weapon_can_be_ignored(self):
        self.assertIn('ignored: enemy0.weapon0', self.run_tool('--ignore'))
        self.check(None)
        _, standardize = trainer.read_model(self.output)
        ignored = {name for name, index in self.index.items() if standardize.scale[index] == 0.0}
        self.assertEqual(ignored, {f'{slot}.weapon0' for slot in SLOTS})

    def test_the_rifle_is_the_servers(self):
        source = (ROOT / 'src/botbrain/features.cpp').read_text(encoding='utf-8')
        categories = re.findall(r'\bWeapon\w+', source.split('enum WeaponCategory : int {')[1].split('}')[0])
        self.assertEqual(categories[0], 'WeaponNone')
        self.assertEqual(categories[correction.RIFLE], 'WeaponRifle')

    def test_scales_that_agree_are_no_correction(self):
        # Rare flags all have the largest scale, so the unknown weapon's is often the rifle's.
        scale = self.standardize.scale
        for slot in SLOTS:
            scale[self.index[f'{slot}.weapon0']] = scale[self.index[f'{slot}.weapon5']]
        self.write()
        self.run_tool()
        self.check(correction.RIFLE)

    def ignore_in_training(self, *names):
        self.standardize.scale[[self.index[name] for name in names]] = 0.0
        self.write()

    def test_flags_ignored_in_training_become_rifles(self):
        self.ignore_in_training(*(f'{slot}.weapon0' for slot in SLOTS))
        text = self.run_tool()
        self.assertIn('taken for a rifle: ' + ', '.join(f'{slot}.weapon0' for slot in SLOTS), text)
        self.check(correction.RIFLE)
        # The flags gave nothing before, so there is nothing to make up for: only their own numbers change.
        (before, was), (after, now) = trainer.read_model(self.model), trainer.read_model(self.output)
        np.testing.assert_array_equal(after.biases[0], before.biases[0])
        others = np.setdiff1d(np.arange(trainer.FEATURE_COUNT), trainer.unknown_weapon_flags())
        for old, new in ((was.mean, now.mean), (was.scale, now.scale), (before.weights[0].T, after.weights[0].T)):
            np.testing.assert_array_equal(new[others], old[others])
        np.testing.assert_array_equal(self.outputs(self.output, self.rows), self.outputs(self.model, self.rows))

    def test_slots_whose_rifle_is_ignored_stay_ignored(self):
        self.ignore_in_training('enemy4.weapon5', 'enemy4.weapon0', 'enemy3.weapon5')
        text = self.run_tool()
        self.assertRegex(text, r'(?m)^left ignored, as the rifle of the slot is: enemy4\.weapon0$')
        self.assertRegex(text, r'(?m)^ignored, as the rifle of the slot is: enemy3\.weapon0$')
        self.assertNotRegex(text, r'(?m)^taken for a rifle: .*enemy[34]')
        for slot in ('enemy3', 'enemy4'):
            np.testing.assert_allclose(self.outputs(self.output, self.showing(slot, 0)),
                                       self.outputs(self.model, self.rows), atol=1e-3)
        index = self.index['enemy4.weapon0']
        (before, was), (after, now) = trainer.read_model(self.model), trainer.read_model(self.output)
        self.assertEqual((now.mean[index], now.scale[index]), (was.mean[index], 0.0))
        np.testing.assert_array_equal(after.weights[0][:, index], before.weights[0][:, index])

    def test_a_corrected_model_is_not_corrected_again(self):
        self.ignore_in_training('enemy2.weapon0', 'enemy4.weapon5', 'enemy4.weapon0')
        self.run_tool()
        again = self.folder / 'again.bbmodel'
        self.assertRegex(self.fail_tool(self.output, again), 'nothing to correct.*corrected already')
        # Nor is one that learned from play since: its own weights for the flag stay.
        network, standardize = trainer.read_model(self.output)
        network.weights[0][:, self.index['enemy0.weapon0']] += 0.5
        self.network, self.standardize = network, standardize
        self.write()
        self.assertRegex(self.fail_tool(self.model, again), 'nothing to correct.*corrected already')
        self.assertFalse(again.exists())

    def test_an_ignoring_model_can_still_take_the_rifle(self):
        self.run_tool('--ignore')
        ignoring = self.folder / 'ignoring.bbmodel'
        self.output.rename(ignoring)
        self.assertRegex(self.fail_tool('--ignore', ignoring, self.output), 'nothing to correct')
        with redirect_stdout(io.StringIO()):
            correction.main([str(ignoring), str(self.output)])
        self.check(correction.RIFLE)

    def test_files_are_never_overwritten(self):
        before = self.model.read_bytes()
        self.assertIn('File exists', self.fail_tool(self.model, self.model))
        self.output.write_bytes(b'mine')
        self.assertIn('File exists', self.fail_tool(self.model, self.output))
        self.assertEqual(self.output.read_bytes(), b'mine')
        self.output.unlink()
        self.run_tool()
        self.assertEqual(self.model.read_bytes(), before)

    def test_a_write_that_fails_leaves_no_file(self):
        for failure in (OSError(errno.ENOSPC, 'No space left on device'), KeyboardInterrupt()):
            class FullDisk(io.FileIO):
                def write(self, data):
                    super().write(data[:len(data) // 2])
                    raise failure

            with mock.patch.object(correction, 'open', FullDisk, create=True), redirect_stdout(io.StringIO()), \
                    redirect_stderr(io.StringIO()) as errors:
                with self.assertRaises((SystemExit, KeyboardInterrupt)) as raised:
                    correction.main([str(self.model), str(self.output)])
            if isinstance(failure, OSError):
                self.assertNotEqual(raised.exception.code, 0)
                self.assertIn('No space left', errors.getvalue())
            self.assertFalse(self.output.exists())
        # A file that was there before is not what failed.
        self.output.write_bytes(b'mine')
        self.fail_tool(self.model, self.output)
        self.assertEqual(self.output.read_bytes(), b'mine')
        self.output.unlink()
        self.run_tool()

    def test_broken_models_write_nothing(self):
        self.model.write_bytes(self.model.read_bytes()[:-4])
        self.fail_tool(self.model, self.output)
        self.assertIn('No such file', self.fail_tool(self.folder / 'none.bbmodel', self.output))
        self.assertFalse(self.output.exists())

    @unittest.skipIf(sys.platform == 'win32', 'compiles with c++')
    def test_the_server_reads_the_same(self):
        (self.folder / 'probe.cpp').write_text(PROBE)
        probe = self.folder / 'probe'
        built = subprocess.run(['c++', '-std=c++17', '-O1', '-I' + str(ROOT / 'src/botbrain'),
                                '-I' + str(ROOT / 'src/botbrain/include'), '-I' + str(ROOT / 'src'),
                                str(self.folder / 'probe.cpp'), str(ROOT / 'src/botbrain/model.cpp'),
                                str(ROOT / 'src/botbrain/turn_network.cpp'), str(ROOT / 'src/botbrain/places.cpp'),
                                str(ROOT / 'src/botbrain/scaled_network.cpp'),
                                '-o', str(probe)], text=True, capture_output=True)
        self.assertEqual(built.returncode, 0, built.stderr)
        rows = np.concatenate([self.rows, *(self.showing(slot, 0) for slot in SLOTS)])
        (self.folder / 'rows').write_bytes(rows.astype('<f4').tobytes())
        for options in ([], ['--ignore']):
            self.output.unlink(missing_ok=True)
            self.run_tool(*options)
            results = self.folder / 'results'
            subprocess.run([str(probe), str(self.output), str(self.folder / 'rows'), str(results)], check=True)
            served = np.fromfile(results, '<f4').reshape(len(rows), -1)
            np.testing.assert_allclose(served, self.outputs(self.output, rows), atol=1e-3)


if __name__ == '__main__':
    unittest.main()
