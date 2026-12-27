#!/usr/bin/env python3
"""Prints the table of intent_tests.cpp: what tools/botbrain_intent.py makes of the test's made-up networks and
features with the test's random numbers. Run it again when the class Looks of that tool changes.

    python3 tests/native/botbrain/make_intent_table.py > tests/native/botbrain/intent_table.h
"""
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import botbrain_intent as intent  # noqa: E402

np = intent.np
DECISIONS, SECONDS, HIDDEN = 40, 1.0 / 32.0, 8
INTENT_OFFSET = intent.INTENT_KNOWN - 1


class Random:
    """The generator of src/botbrain/model.cpp and the normal draws of intent.cpp, in the tool's order."""

    def __init__(self, seed):
        self.state = seed

    def uniform(self):
        mask = (1 << 64) - 1
        self.state = (self.state + 0x9E3779B97F4A7C15) & mask
        value = self.state
        value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & mask
        value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & mask
        return ((value ^ (value >> 31)) >> 40) / float(1 << 24)

    def random(self, shape):
        return np.array([self.uniform() for _ in range(int(np.prod(shape)))]).reshape(shape)

    def standard_normal(self, count):
        return np.array([np.sqrt(-2.0 * np.log(1.0 - self.uniform())) * np.cos(2.0 * np.pi * self.uniform())
                         for _ in range(count)])


def made_up_file(random):
    """As MadeUpFile in intent_tests.cpp."""
    def values(count, scale, middle=0.0):
        return ((random.random(count).astype(np.float32) - np.float32(0.5)) * np.float32(scale)
                + np.float32(middle)).astype('<f4')
    data = intent.MAGIC + struct.pack('<8I', intent.FILE_VERSION, intent.bt.FEATURE_VERSION, intent.INPUTS,
                                      intent.OUTPUTS, intent.CANDIDATE_COUNT, intent.YAW_BINS, intent.PITCH_BINS,
                                      intent.TURN_BINS)
    law = [0.02, 0.25, -3.0, *(0.1 * (edge - 4) for edge in range(9))]
    data += np.array(law, '<f4').tobytes()
    for _ in range(2):
        data += values(intent.INPUTS, 0.2).tobytes() + values(intent.INPUTS, 1.0, 1.0).tobytes()
        data += struct.pack('<3I', 2, intent.INPUTS, HIDDEN)
        data += values(intent.INPUTS * HIDDEN, 0.2).tobytes() + values(HIDDEN, 1.0).tobytes()
        data += struct.pack('<2I', HIDDEN, intent.OUTPUTS)
        data += values(HIDDEN * intent.OUTPUTS, 2.0).tobytes()
        bias = values(intent.OUTPUTS, 2.0)
        bias[-1] += np.float32(3.0)
        data += bias.tobytes()
    return data


def made_up_features(base, step):
    """As MadeUpFeatures in intent_tests.cpp."""
    features = np.floor(base * 512.0) / 256.0 - 1.0
    features[INTENT_OFFSET + 1::2] += step / 512.0
    slots, places = intent.SLOTS, intent.THREATS + intent.THREAT_FEATURES * np.arange(intent.THREAT_COUNT)
    features[places] = 0.5, 0.25, 0.0
    features[intent.INTENT_KNOWN] = 1.0
    features[slots[:2]], features[slots[:2] + 1] = 1.0, (0.0, 1.0)
    features[slots[intent.ENEMIES]] = 1.0
    return features.astype(np.float16)[None]


def main():
    random = Random(1)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'table.bbintent'
        path.write_bytes(made_up_file(random))
        looker, expecter = intent.read_intent(path)
    base = random.random(intent.bt.FEATURE_COUNT)
    yaw, pitch = np.array([170.0]), np.array([5.0])
    count = intent.CANDIDATE_COUNT
    tracks = SimpleNamespace(
        count=1, yaw=yaw[:, None], pitch=pitch[:, None], past=np.full((1, 3, 2), np.nan), past_lengths=np.zeros((1, 2)),
        age=np.zeros(1), gaps=np.full((1, DECISIONS), SECONDS), yaws=np.zeros((1, DECISIONS, count)),
        pitches=np.zeros((1, DECISIONS, count)), distances=np.zeros((1, DECISIONS, count)),
        present=np.zeros((1, DECISIONS, count), bool))
    looks = intent.Looks(tracks, looker, expecter, intent.Settings(), 1.0, Random(2))
    rows = []
    for step in range(DECISIONS):
        features = made_up_features(base, step)
        found = intent.find_candidates(features, yaw, pitch)
        for name, values in zip(('yaws', 'pitches', 'distances', 'present'), found):
            getattr(tracks, name)[:, step] = values
        row = looks.rows(step, yaw, pitch)
        outputs = [model.outputs(features, row)[0] for model in (looker, expecter)]
        wanted = looks.advance(step, features, row, yaw, pitch)
        yaw, pitch = wanted[:, 0], wanted[:, 1]
        rows.append((yaw[0], pitch[0], *looks.target[0], looks.elapsed[0], looks.duration[0], looks.age[0],
                     looks.lengths[0, 0]))
    print('#pragma once\n\n// Made by make_intent_table.py; do not edit it.\n')
    print('// The view wanted, the look\'s target, the seconds since its turn began, those the turn takes and')
    print('// those the look and the one before were held, after each decision.')
    print(f'constexpr float WantedLooks[{DECISIONS}][{len(rows[0])}] = {{')
    for row in rows:
        print('    { ' + ', '.join(f'{value:.6f}f' for value in row) + ' },')
    print('};\n')
    for name, values in zip(('LookOutputs', 'EnemyOutputs'), outputs):
        print(f'// What the network of {"looks" if name == "LookOutputs" else "enemies"} says at the last decision.')
        print(f'constexpr float {name}[{len(values)}] = {{')
        for start in range(0, len(values), 8):
            print('    ' + ', '.join(f'{value:.6f}f' for value in values[start:start + 8]) + ',')
        print('};' + ('\n' if name == 'LookOutputs' else ''))


if __name__ == '__main__':
    main()
