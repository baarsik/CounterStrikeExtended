"""Check the converter of networks that draw whole turns: what it reads, what it writes and what it refuses."""
from contextlib import redirect_stderr
import io
import math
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

import botbrain_places as places  # noqa: E402
import botbrain_turns as turns  # noqa: E402

np = trainer.np
WIDTH, PITCH_WIDTH = 5, 3
KNOWN = turns.input_count(turns.Settings())
TOLD = turns.Settings(seconds=0.03125, speeds=8, sums=(4, 8, 16))
PLACED = TOLD._replace(places=True)
SHAPE_WIDTH = 4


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

    def read(self, settings=turns.Settings()):
        return turns.read_weights(self.weights, self.standardize, settings, width=WIDTH, pitch_width=PITCH_WIDTH)

    def told(self):
        """A network that is told speeds and sums too, and the weights of those inputs."""
        further = np.random.default_rng(3).normal(size=(WIDTH, 22)).astype('<f4')
        self.write([np.concatenate([self.parts[0], further], 1), *self.parts[1:]])
        return self.read(TOLD), further

    def write_shape(self):
        """The networks of a place's shape as the trainers keep them, and their layers."""
        rng, path, layers = np.random.default_rng(4), self.folder / 'shape.bin', []
        data = struct.pack('<2i', 20, SHAPE_WIDTH)
        for _ in range(2):
            first, second = rng.normal(size=(20, SHAPE_WIDTH)), rng.normal(size=(SHAPE_WIDTH, SHAPE_WIDTH))
            biases, last = rng.normal(size=(2, SHAPE_WIDTH)), rng.normal(size=SHAPE_WIDTH)
            for part in (first, biases[0], second, biases[1], last):
                data += part.astype('<f4').tobytes()
            layers.append([(first.T, biases[0]), (second.T, biases[1]), (last[None], np.zeros(1))])
        path.write_bytes(data)
        return path, layers

    def test_places_habits_and_a_plan_in_the_file(self):
        further = np.random.default_rng(5).normal(size=(WIDTH, 52)).astype('<f4')
        self.write([np.concatenate([self.parts[0], further], 1), *self.parts[1:]])
        path, layers = self.write_shape()
        shape = places.read_shape(path)
        for found, wanted in zip(sum(shape, []), sum(layers, [])):
            np.testing.assert_array_equal(found[0], wanted[0].astype('<f4'))
            np.testing.assert_array_equal(found[1], wanted[1].astype('<f4'))
        rows = np.arange(6, dtype='<f4')
        (self.folder / 'habits.f32').write_bytes(rows.tobytes())
        plan = np.arange(15, dtype='<f4') / 4
        (self.folder / 'plan.f32').write_bytes(plan.tobytes())
        network = self.read(PLACED)._replace(shape=shape)
        bare = turns.serialize(network)
        self.assertEqual(struct.unpack_from('<9I', bare, 176), (8, 3, 4, 8, 16, 30, 0, 0, 0))
        network = network._replace(habits=turns.read_habits(self.folder / 'habits.f32', [14, 300]),
                                   plan=turns.read_plan(self.folder / 'plan.f32'))
        data = turns.serialize(network)
        self.assertEqual(struct.unpack_from('<11I', data, 176), (8, 3, 4, 8, 16, 30, 2, 14, 300, 3, 15))
        self.assertEqual(data[220:256], bytes(36))
        # The networks of the shape follow the others, then the habits and the plan.
        self.assertEqual(data[256:len(bare)], bare[256:])
        self.assertEqual(data[len(bare):], rows.tobytes() + plan.tobytes())
        offset = len(bare)
        for inputs, width in ((SHAPE_WIDTH, 1), (SHAPE_WIDTH, SHAPE_WIDTH), (20, SHAPE_WIDTH)) * 2:
            offset -= 8 + 4 * (inputs + 1) * width
            self.assertEqual(struct.unpack_from('<2I', bare, offset), (inputs, width))
        for habits, why in ((turns.Habits((14, 14), rows.reshape(3, 2)), 'habits'),
                            (turns.Habits((14, 434), rows.reshape(3, 2)), 'habits'),
                            (turns.Habits(tuple(range(9)), np.zeros((1, 9))), 'habits'),
                            (turns.Habits((14, 300), np.zeros((0, 2))), 'habits')):
            with self.assertRaisesRegex(ValueError, why):
                turns.serialize(network._replace(habits=habits))
        with self.assertRaisesRegex(ValueError, 'shape'):
            turns.serialize(network._replace(shape=None))
        for read, wrong in ((lambda: turns.read_habits(self.folder / 'habits.f32', [1, 2, 3, 4]), 'rows of 4 habits'),
                            (lambda: turns.read_plan(self.folder / 'habits.f32'), 'numbers of a plan'),
                            (lambda: places.read_shape(self.folder / 'habits.f32'), 'shape')):
            with self.assertRaisesRegex(ValueError, wrong):
                read()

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
                            ('MaxPitchWidth', turns.MAX_PITCH_WIDTH), ('MaxTurnSums', turns.MAX_TURN_SUMS),
                            ('MaxHabits', turns.MAX_HABITS), ('MaxHabitRows', turns.MAX_HABIT_ROWS)):
            self.assertEqual(int(re.search(rf'\b{name} = (\d+);', source)[1]), value, name)

    def test_speeds_and_sums_in_the_file(self):
        plain = turns.serialize(self.read())
        network, further = self.told()
        data = turns.serialize(network)
        self.assertEqual(struct.unpack_from('<f', data, 32)[0], 0.03125)
        self.assertEqual(data[36:176], plain[36:176])
        self.assertEqual(struct.unpack_from('<5I', data, 176), (8, 3, 4, 8, 16))
        self.assertEqual(data[196:256], bytes(60))
        first = 256 + self.std.nbytes
        self.assertEqual(struct.unpack_from('<2I', data, first), (728, WIDTH))
        weights = np.frombuffer(data, '<f4', 728 * WIDTH, first + 8).reshape(WIDTH, 728)
        np.testing.assert_array_equal(weights[:, 706:], further)

    def test_inputs_nobody_named_are_refused(self):
        self.told()
        with self.assertRaisesRegex(ValueError, 'of 706 inputs but of 728: the speeds, the sums or the places'):
            self.read()
        self.write()
        with self.assertRaisesRegex(ValueError, 'of 728 inputs but of 706'):
            self.read(TOLD)

    def test_settings_that_the_library_refuses(self):
        network = self.told()[0]
        for change, why in (({'speeds': 17}, 'number of speeds'), ({'speeds': -1}, 'number of speeds'),
                            ({'sums': tuple(range(1, 10))}, 'number of speeds or sums'), ({'sums': (4, 4)}, 'rise'),
                            ({'sums': (0, 4)}, 'rise'), ({'sums': (4, 17)}, 'rise'), ({'seconds': 0.0}, 'time'),
                            ({'seconds': 0.0626}, 'time'),
                            ({'aim_edges': tuple(range(1, 32)), 'sums': (1, 2)}, 'room')):
            with self.assertRaisesRegex(ValueError, why, msg=change):
                turns.serialize(network._replace(settings=network.settings._replace(**change)))

    def test_speeds_and_sums_are_the_trainers(self):
        network = self.told()[0]
        turned = np.zeros((2, 16, 3), np.float32)
        # Three turns are known in the first row; in the second one sixteenth of a second went by with each.
        turned[0, :3] = (40, -5, 0.03125), (-800, 0, 0.03125), (10, 10, 0.03125)
        turned[1] = (16, -16, 0.0625)
        found = turns.inputs(network, np.zeros((2, 434), np.float32), np.full((2, 6), -1), turned)[:, 706:]

        def told(degrees):
            return np.float16(math.copysign(math.log1p(abs(degrees) / 5) / 2, degrees))

        way = (40 - 800 + 10) / 32, (-5 + 10) / 32
        expected = [told(40), told(-800), told(10), *[0] * 5, told(-5), 0, told(10), *[0] * 5,
                    *[told(2 * way[angle]) for _ in range(3) for angle in range(2)]]
        np.testing.assert_array_equal(found[0], np.array(expected, np.float32))
        expected = [told(16)] * 8 + [told(-16)] * 8 + [told(8), told(-8), told(16), told(-16), told(32), told(-32)]
        np.testing.assert_array_equal(found[1], np.array(expected, np.float32))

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
        self.weights.write_bytes(b''.join(bytes(4 * int(np.prod(shape))) for shape in shapes(728, 512, 64)))
        self.assertEqual(turns.main([str(self.weights), str(self.standardize), '--output', str(output), '--seconds',
                                     '0.03125', '--speeds', '8', '--sums', '4', '8', '16']), 0)
        self.assertEqual(output.read_bytes(),
                         turns.serialize(turns.read_weights(self.weights, self.standardize, TOLD)))
        # One told of places, with habits.
        self.weights.write_bytes(b''.join(bytes(4 * int(np.prod(shape))) for shape in shapes(758, 512, 64)))
        shape = self.write_shape()[0]
        (self.folder / 'habits.f32').write_bytes(np.arange(4, dtype='<f4').tobytes())
        self.assertEqual(turns.main([str(self.weights), str(self.standardize), '--output', str(output), '--seconds',
                                     '0.03125', '--speeds', '8', '--sums', '4', '8', '16', '--shape', str(shape),
                                     '--habits', str(self.folder / 'habits.f32'), '--habit-features', '14', '300']), 0)
        network = turns.read_weights(self.weights, self.standardize, PLACED)
        habits = turns.Habits((14, 300), np.arange(4, dtype='<f4').reshape(2, 2))
        self.assertEqual(output.read_bytes(),
                         turns.serialize(network._replace(shape=places.read_shape(shape), habits=habits)))
        with redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(turns.main([str(self.weights), str(self.standardize), '--output', str(output),
                                         '--habit-features', '14']), 1)


if __name__ == '__main__':
    unittest.main()
