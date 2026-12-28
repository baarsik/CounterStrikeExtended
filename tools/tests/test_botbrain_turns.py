"""Check the converter of networks that draw whole turns: what it reads, what it writes and what it refuses."""
from contextlib import redirect_stderr
import io
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import botbrain_train as trainer  # noqa: E402

if trainer.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_turns as turns  # noqa: E402

np = trainer.np
WIDTH, PITCH_WIDTH = 5, 3
KNOWN = turns.input_count(turns.Settings())


def shapes(inputs, width=WIDTH, pitch_width=PITCH_WIDTH):
    """The parts of the trainers' file, in its order."""
    return [(width, inputs), (width,), (width, width), (width,), (width, width), (width,), (pitch_width, width),
            (pitch_width,), (pitch_width, 37), (87, width), (87,), (37, pitch_width), (37,)]


class TurnsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.weights, self.standardize = self.folder / 'weights.f32', self.folder / 'std.f32'
        rng = np.random.default_rng(1)
        self.parts = [rng.normal(size=shape).astype('<f4') for shape in shapes(KNOWN)]
        self.std = rng.uniform(0.5, 1.5, 2 * trainer.FEATURE_COUNT).astype('<f4')
        self.write()

    def write(self, parts=None):
        self.weights.write_bytes(b''.join(part.tobytes() for part in parts or self.parts))
        self.standardize.write_bytes(self.std.tobytes())

    def read(self):
        return turns.read_weights(self.weights, self.standardize, width=WIDTH, pitch_width=PITCH_WIDTH)

    def test_what_the_file_holds(self):
        data = turns.serialize(self.read())
        self.assertEqual(data[:8], b'BBMODEL\0')
        self.assertEqual(struct.unpack_from('<6I', data, 8), (2, 256, trainer.FEATURE_VERSION, 434, 37, 6))
        seconds, layers, outputs, edges = struct.unpack_from('<f3I', data, 32)
        self.assertEqual((np.float32(seconds), layers, outputs, edges), (np.float32(0.04), 4, 87, 18))
        self.assertEqual(struct.unpack_from('<18f', data, 48), trainer.RATE_EDGES)
        self.assertEqual(struct.unpack_from('<2I12f', data, 120), (3, 12, *turns.AIM_EDGES))
        self.assertEqual(data[176:256], bytes(80))
        self.assertEqual(data[256:256 + self.std.nbytes], self.std.tobytes())
        offset, sizes = 256 + self.std.nbytes, []
        while offset < len(data):
            inputs, width = struct.unpack_from('<2I', data, offset)
            sizes.append((inputs, width))
            offset += 8 + 4 * (inputs + 1) * width
        self.assertEqual(offset, len(data))
        self.assertEqual(sizes, [(706, 5), (5, 5), (5, 5), (5, 87), (5 + 37, 3), (3, 37)])

    def test_the_library_reads_the_same_layout(self):
        source = (ROOT / 'src/botbrain/turn_network.h').read_text(encoding='utf-8')
        for name, value in (('TurnModelFileVersion', turns.MODEL_VERSION), ('TurnModelHeaderBytes', turns.HEADER_BYTES),
                            ('MaxPastTurns', turns.MAX_PAST_TURNS), ('MaxAimEdges', turns.MAX_AIM_EDGES),
                            ('MaxPitchWidth', turns.MAX_PITCH_WIDTH)):
            self.assertEqual(int(re.search(rf'\b{name} = (\d+);', source)[1]), value, name)

    def test_spare_inputs_are_left_out(self):
        plain = turns.serialize(self.read())
        spare = np.full((WIDTH, 5), 7.0, '<f4')
        self.write([np.concatenate([self.parts[0], spare], 1), *self.parts[1:]])
        self.assertEqual(turns.serialize(self.read()), plain)

    def test_logits_are_the_trainers(self):
        # The trainers' own arithmetic, a row at a time.
        rng = np.random.default_rng(2)
        features = rng.normal(size=(6, 434)).astype(np.float32)
        features[:, turns.ENEMY] = (1, 1, 1, 0, 1, 1)
        features[:, turns.ENEMY_YAW] = np.array((0.2, -0.3, 200.0, 1.0, -7.0, 0.0)) / 180
        features[:, turns.ENEMY_PITCH] = np.array((-0.2, 2.0, -50.0, 1.0, 0.6, 130.0)) / 90
        past = rng.integers(0, 37, (6, 6))
        past[0], past[1, 2:], past[2, 4:] = -1, -1, -1
        yaw = rng.integers(0, 37, 6)
        found = turns.evaluate(self.read(), features, past, yaw)
        first, first_bias, second, second_bias, third, third_bias = self.parts[:6]
        told, told_bias, from_yaw, output, output_bias, pitch, pitch_bias = self.parts[6:]
        aims = ((12, 12), (11, 16), (24, 2), None, (5, 14), (12, 24))
        for row in range(6):
            inputs = np.zeros(706)
            inputs[:434] = np.clip((features[row] - self.std[:434]) * self.std[434:], -30, 30)
            for turn in range(3):
                if past[row, 2 * turn] >= 0:
                    inputs[[434 + 74 * turn + past[row, 2 * turn], 471 + 74 * turn + past[row, 2 * turn + 1]]] = 1
            if aims[row]:
                inputs[[656 + aims[row][0], 681 + aims[row][1]]] = 1
            values = inputs
            for weights, bias in ((first, first_bias), (second, second_bias), (third, third_bias)):
                values = np.maximum(weights @ values + bias, 0)
            logits = output @ values + output_bias
            logits[37:74] += pitch @ np.maximum(told @ values + told_bias + from_yaw[:, yaw[row]], 0) + pitch_bias
            np.testing.assert_allclose(found[row], logits, atol=1e-3, rtol=1e-4)

    def test_refused(self):
        def refuses(pattern):
            with self.assertRaisesRegex(ValueError, pattern):
                self.read()

        whole = self.weights.read_bytes()
        self.weights.write_bytes(whole[:-4])
        refuses('not the weights')
        self.weights.write_bytes(whole[:-1])
        refuses('32-bit floats')
        self.write([self.parts[0][:, :-1], *self.parts[1:]])
        refuses('not the weights')
        self.write([*self.parts[:-1], np.full(37, np.nan, '<f4')])
        refuses('not finite')
        self.write()
        self.standardize.write_bytes(self.std[:-1].tobytes())
        refuses('mean and scale')

    def test_command(self):
        output = self.folder / 'policy.bbmodel'
        with redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(turns.main([str(self.weights), str(self.standardize), '--output', str(output)]), 1)
        self.assertIn('not the weights', errors.getvalue())
        self.assertFalse(output.exists())
        self.weights.write_bytes(b''.join(bytes(4 * int(np.prod(shape))) for shape in shapes(KNOWN, 512, 64)))
        self.assertEqual(turns.main([str(self.weights), str(self.standardize), '--output', str(output)]), 0)
        self.assertEqual(output.read_bytes(),
                         turns.serialize(turns.read_weights(self.weights, self.standardize)))
        self.assertEqual([path.name for path in self.folder.glob('*.partial')], [])


if __name__ == '__main__':
    unittest.main()
