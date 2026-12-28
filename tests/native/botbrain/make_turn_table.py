#!/usr/bin/env python3
"""Prints the table of turn_network_tests.cpp: what tools/botbrain_turns.py makes of the weights and the features that
the test makes up, in the trainers' own arithmetic. Run it again when that tool changes.

    python3 tests/native/botbrain/make_turn_table.py > tests/native/botbrain/turn_table.h
"""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import botbrain_turns as turns  # noqa: E402

np = turns.np
WIDTH, PITCH_WIDTH = 12, 6
# The nearest enemy's angles in degrees at each row, on either side of a bin's edge, and how many turns are known.
YAWS = 0.0, -0.2, 0.3, -3.2, 45.0, -170.0, 1.2, 9.0
PITCHES = 0.1, -0.6, 2.0, 5.0, -12.0, 80.0, -1.2, 0.0
KNOWN_TURNS = 0, 1, 2, 3, 3, 3, 3, 3
# A network that is told speeds and sums too, and how many turns are known at each row there; their rates are up to
# half of this either way.
TOLD = turns.Settings(seconds=0.03125, speeds=8, sums=(4, 8, 16))
KNOWN_SPEEDS = 0, 1, 2, 3, 5, 8, 12, 16
RATE_SCALE = 800.0
# At this row there is no enemy.
NOBODY = 6
# One feature in so many is scaled beyond the trainers' limit.
LARGE_EVERY, LARGE_SCALE = 50, 100.0


class Random:
    """The generator of src/botbrain/model.cpp."""

    def __init__(self, seed):
        self.state = seed

    def next(self):
        mask = (1 << 64) - 1
        self.state = (self.state + 0x9E3779B97F4A7C15) & mask
        value = self.state
        value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & mask
        value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & mask
        return value ^ (value >> 31)

    def values(self, count, scale):
        drawn = np.array([(self.next() >> 40) / float(1 << 24) for _ in range(count)], np.float32)
        return (drawn - np.float32(0.5)) * np.float32(scale)


def made_up_network(random, settings):
    """As MadeUpNetwork in turn_network_tests.cpp, by way of the trainers' files."""
    known = turns.input_count(settings)
    bins, outputs = turns.bt.RATE_BIN_COUNT, turns.bt.OUTPUT_COUNT
    mean = random.values(turns.bt.FEATURE_COUNT, 0.2)
    scale = random.values(turns.bt.FEATURE_COUNT, 1.0) + np.float32(1.0)
    scale[::LARGE_EVERY] = LARGE_SCALE
    sizes = [(known, WIDTH), (WIDTH, WIDTH), (WIDTH, WIDTH), (WIDTH, outputs), (WIDTH + bins, PITCH_WIDTH),
             (PITCH_WIDTH, bins)]
    layers = []
    for inputs, width in sizes:
        weights = random.values(inputs * width, 1.0).reshape(width, inputs)
        layers.append((weights, random.values(width, 1.0)))
    hidden, (output, told, pitch) = layers[:3], layers[3:]
    parts = [part for layer in hidden for part in layer]
    parts += [told[0][:, :WIDTH], told[1], told[0][:, WIDTH:], *output, *pitch]
    with tempfile.TemporaryDirectory() as folder:
        weights, standardize = Path(folder) / 'weights.f32', Path(folder) / 'std.f32'
        weights.write_bytes(b''.join(part.astype('<f4').tobytes() for part in parts))
        standardize.write_bytes(np.concatenate([mean, scale]).astype('<f4').tobytes())
        return turns.read_weights(weights, standardize, settings, width=WIDTH, pitch_width=PITCH_WIDTH)


def digest(data):
    """FNV-1a, as Digest in turn_network_tests.cpp."""
    value = 0xCBF29CE484222325
    for byte in data:
        value = ((value ^ byte) * 0x100000001B3) & ((1 << 64) - 1)
    return value


def print_table(name, settings, known_turns):
    network = made_up_network(Random(1), settings)
    random, count = Random(2), len(YAWS)
    features = random.values(count * turns.bt.FEATURE_COUNT, 2.0).reshape(count, -1)
    features[:, turns.ENEMY] = 1.0
    features[NOBODY, turns.ENEMY] = 0.0
    features[:, turns.ENEMY_YAW] = np.array(YAWS, np.float32) / np.float32(180)
    features[:, turns.ENEMY_PITCH] = np.array(PITCHES, np.float32) / np.float32(90)
    bins = turns.bt.RATE_BIN_COUNT
    drawn = np.array([[random.next() % bins for _ in range(2 * turns.PAST_TURNS + 1)] for _ in range(count)])
    past = drawn[:, :-1].copy()
    turned = np.zeros((count, turns.MAX_PAST_TURNS, 3), np.float32)
    turned[:, :, :2] = random.values(count * turns.MAX_PAST_TURNS * 2, RATE_SCALE).reshape(count, -1, 2)
    turned[:, :, 2] = settings.seconds
    for row, known in enumerate(known_turns):
        past[row, 2 * known:] = -1
        turned[row, known:] = 0
    logits = turns.evaluate(network, features, past, drawn[:, -1], turned)
    print('\n// The digest of the file that tools/botbrain_turns.py writes.')
    print(f'constexpr std::uint64_t {name}FileDigest = 0x{digest(turns.serialize(network)):016X}ull;\n')
    print('// The logits at each row, those of the pitch with the yaw drawn.')
    print(f'constexpr float {name}Logits[{logits.shape[0]}][{logits.shape[1]}] = {{')
    for row in logits:
        print('    {')
        for start in range(0, len(row), 8):
            print('        ' + ', '.join(f'{value:.6f}f' for value in row[start:start + 8]) + ',')
        print('    },')
    print('};')


def main():
    print('#pragma once\n\n// Made by make_turn_table.py; do not edit it.\n\n#include <cstdint>')
    print_table('Turn', turns.Settings(), KNOWN_TURNS)
    print('\n// The same with speeds and sums.')
    print_table('Told', TOLD, KNOWN_SPEEDS)


if __name__ == '__main__':
    main()
