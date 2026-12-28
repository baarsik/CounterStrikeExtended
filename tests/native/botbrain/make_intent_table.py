#!/usr/bin/env python3
"""Prints the table of intent_tests.cpp: what tools/botbrain_intent.py makes of the test's made-up networks and
features with the test's random numbers. Run it again when the class Looks of that tool or botbrain_hand.py changes.

    python3 tests/native/botbrain/make_intent_table.py > tests/native/botbrain/intent_table.h
"""
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import botbrain_hand as hands  # noqa: E402
import botbrain_intent as intent  # noqa: E402
import botbrain_sights as sights  # noqa: E402

np = intent.np
DECISIONS, PLACE_DECISIONS, SECONDS, HIDDEN = 40, 24, 1.0 / 32.0, 8
INTENT_OFFSET = intent.INTENT_KNOWN - 1
# Unlike a file of version 1 in every setting, so that leaving any out shows.
SETTINGS = intent.Settings(temperature=0.6, spread=0.4, expect=2.5, near_yaw=4.0, near_pitch=6.0, pull=9.0, draws=5)
# The chance that an enemy comes from which on the second network counts in full, in files that tell it.
SURE = 1.0
# The parabola of a turn's time, then the edges between the tenths of turns about it.
LAW = (0.02, 0.25, -3.0, *(0.1 * (edge - 4) for edge in range(9)))
# Those that go to one place: with enough draws and pull to get there, and away from it again.
PLACE_SETTINGS = SETTINGS._replace(pull=30.0, draws=32)
CERTAIN, NEVER, OFTEN = 40.0, -12.0, 2.0
# The settings of the made-up sights, then the room and the made-up map of it.
SIGHT_SETTINGS = 0.5, 0.5, 200.0, 2.0, 12.0, 8.0
ROOM_CRC, PILLAR = 0x12345678, 32.0
SIGHT_POINTS, SIGHT_CELLS, SIGHT_LEVELS, SIGHT_PLACES = 40, 8, 2, 12
# So many draws of a hand make a row of its table.
HAND_DRAWS = 30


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


def made_up_file(random, version, chance=False, mapless=False):
    """As MadeUpFile in intent_tests.cpp; with a chance the second network tells how likely an enemy comes at all, and
    mapless it has none of the sights of version 4."""
    def values(count, scale, middle=0.0):
        return ((random.random(count).astype(np.float32) - np.float32(0.5)) * np.float32(scale)
                + np.float32(middle)).astype('<f4')
    data = intent.MAGIC + struct.pack('<8I', version, intent.bt.FEATURE_VERSION, intent.INPUTS,
                                      intent.OUTPUTS, intent.CANDIDATE_COUNT, intent.YAW_BINS, intent.PITCH_BINS,
                                      intent.TURN_BINS)
    data += np.array(LAW, '<f4').tobytes()
    if version > 1:
        names = intent.FILE_SETTINGS if version >= intent.SURE_VERSION else intent.OLD_FILE_SETTINGS
        settings = SETTINGS._replace(sure=SURE if chance else 0.0)
        data += np.array([getattr(settings, name) for name in names], '<f4').tobytes()

    def network(inputs, outputs, stays_short=0.0):
        made = values(inputs, 0.2).tobytes() + values(inputs, 1.0, 1.0).tobytes()
        made += struct.pack('<3I', 2, inputs, HIDDEN)
        made += values(inputs * HIDDEN, 0.2).tobytes() + values(HIDDEN, 1.0).tobytes()
        made += struct.pack('<2I', HIDDEN, outputs)
        made += values(HIDDEN * outputs, 2.0).tobytes()
        bias = values(outputs, 2.0)
        bias[-1] += np.float32(stays_short)
        return made + bias.tobytes()

    # Where the chance is asked for, an enemy comes only now and then, so that it shows.
    for stays_short in (3.0, 0.0 if chance else 3.0):
        data += network(intent.INPUTS, intent.OUTPUTS, stays_short)
    if version > 2:
        data += network(hands.INPUTS, hands.BINS) + network(hands.INPUTS + hands.BINS, hands.BINS)
    if version > 3 and mapless:
        data += struct.pack('<I', 0)
    elif version > 3:
        data += struct.pack('<I6f', 1, *SIGHT_SETTINGS) + network(intent.INPUTS + sights.INPUTS, sights.BINS)
        data += struct.pack('<I', ROOM_CRC)
        for _ in range(sights.TEAMS):
            data += struct.pack('<I', SIGHT_POINTS)
            for _ in range(SIGHT_POINTS):
                data += np.array([random.uniform() * 900.0 - 450.0, random.uniform() * 900.0 - 450.0,
                                  random.uniform() * 180.0 + 20.0, random.uniform() * 3.0], '<f4').tobytes()
            data += struct.pack('<I', SIGHT_CELLS ** 2 * SIGHT_LEVELS)
            for x in range(SIGHT_CELLS):
                for y in range(SIGHT_CELLS):
                    for z in range(SIGHT_LEVELS):
                        counts = np.maximum(random.random(sights.SOURCES * sights.BINS) * 200.0 - 180.0, 0.0)
                        data += struct.pack('<3i', x - SIGHT_CELLS // 2, y - SIGHT_CELLS // 2, z)
                        data += counts.astype(np.uint8).tobytes()
    return data


class Room:
    """The sight lines of RoomMap in map_fixture.h, between places in the room."""
    @staticmethod
    def clear(starts, ends):
        way = ends[:, :2] - starts[:, :2]
        way = np.where(np.abs(way) < 1e-9, 1e-9, way)
        sides = np.stack([(-PILLAR - starts[:, :2]) / way, (PILLAR - starts[:, :2]) / way])
        enters, leaves = sides.min(axis=0).max(axis=1), sides.max(axis=0).min(axis=1)
        return ~((enters <= leaves) & (leaves >= 0.0) & (enters <= 1.0))


def sight_place(step):
    """As SightPlace in intent_tests.cpp: a way round the pillar, now and then stopping; standing eyes."""
    angle = 0.31 * step
    origin = np.array([[173.0 * np.cos(angle), 141.0 * np.sin(angle), 37.0 + 5.0 * step]])
    velocity = np.array([[-240.0 * np.sin(angle), 200.0 * np.cos(angle), 9.0]]) * (step % 4 != 3)
    return step % 2, origin, origin + (0.0, 0.0, 17.0), velocity


def read_sights(chance=False):
    """The made-up file with sights, what tells them, and the random numbers after it."""
    random = Random(1)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'table.bbintent'
        path.write_bytes(made_up_file(random, 4, chance))
        read = intent.read_intent(path)
    return read, sights.Seer(read.watch.maps[0], Room), random


def told_sights():
    """What is known at some places: of each ring its sums along and across the world and its last value, then the
    weight and the pitches in all directions."""
    _, seer, _ = read_sights()
    angle = np.radians(intent.SIGHT_MIDDLES)
    rows = []
    for step in range(SIGHT_PLACES):
        known = seer.tell(*sight_place(step))
        rings = known.rings.reshape(-1, sights.RING).astype(np.float64)
        rows.append([value for ring in rings for value in ((ring[:-1] * np.cos(angle)).sum(),
                                                           (ring[:-1] * np.sin(angle)).sum(), ring[-1])]
                    + [known.weight.sum(), known.pitch.sum() / 100.0])
    return rows


def decide_with_sights(chance=False):
    """The looks of the made-up file with sights on that way."""
    read, seer, random = read_sights(chance)
    base = random.random(intent.bt.FEATURE_COUNT)
    known = [seer.tell(*sight_place(step)) for step in range(DECISIONS)]
    return go(read.looker, read.expecter, read.settings, DECISIONS, lambda step: made_up_features(base, step),
              read.watch, sights.Known(*(np.stack(part, axis=1) for part in zip(*known))))[0]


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


def go(looker, expecter, settings, decisions, features_at, watch=None, known=None):
    """What looks come to after each decision, and the outputs at the last."""
    yaw, pitch = np.array([170.0]), np.array([5.0])
    count = intent.CANDIDATE_COUNT
    tracks = SimpleNamespace(
        count=1, yaw=yaw[:, None], pitch=pitch[:, None], past=np.full((1, 3, 2), np.nan), past_lengths=np.zeros((1, 2)),
        age=np.zeros(1), gaps=np.full((1, decisions), SECONDS), yaws=np.zeros((1, decisions, count)),
        pitches=np.zeros((1, decisions, count)), distances=np.zeros((1, decisions, count)),
        present=np.zeros((1, decisions, count), bool), sights=known)
    looks = intent.Looks(tracks, looker, expecter, settings, 1.0, Random(2), watch)
    rows = []
    for step in range(decisions):
        features = features_at(step)
        found = intent.find_candidates(features, yaw, pitch)
        for name, values in zip(('yaws', 'pitches', 'distances', 'present'), found):
            getattr(tracks, name)[:, step] = values
        row = looks.rows(step, yaw, pitch)
        outputs = [model.outputs(features, row)[0] for model in (looker, expecter)]
        wanted = looks.advance(step, features, row, yaw, pitch)
        yaw, pitch = wanted[:, 0], wanted[:, 1]
        rows.append((yaw[0], pitch[0], *looks.target[0], looks.elapsed[0], looks.duration[0], looks.age[0],
                     looks.lengths[0, 0]))
    return rows, outputs


def decide(version, chance=False, mapless=False):
    """The looks of a made-up file of this version, and the outputs at the last decision."""
    random = Random(1)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'table.bbintent'
        path.write_bytes(made_up_file(random, version, chance, mapless))
        looker, expecter, settings, *_ = intent.read_intent(path)
    base = random.random(intent.bt.FEATURE_COUNT)
    return go(looker, expecter, settings, DECISIONS, lambda step: made_up_features(base, step))


def hand_rates():
    """As TestHandAsTheTool in intent_tests.cpp: what a made-up hand draws for turns that have nothing to do with
    each other, remembering its own rates or, now and then, that something else held the view. Every row is the sum
    of some draws, so that the table stays short but memories get as long as they last."""
    random, draws = Random(1), Random(2)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'table.bbintent'
        path.write_bytes(made_up_file(random, 3))
        hand = intent.read_intent(path).hand
    memory, rows = hands.Hands(1), []
    for _ in range(DECISIONS * HAND_DRAWS):
        yaw, pitch, since, until, size, speed, forward, left, own = random.random(9)
        turning = hands.Turning(np.array([[yaw - 0.5, pitch - 0.5]]) * 60.0, np.array([since]),
                                np.array([max(until - 0.2, 0.0) * 2.0]), np.array([size * 60.0]),
                                np.array([[speed, forward - 0.5, left - 0.5]]) * hands.SPEED_UNITS)
        rates = hand.draw(hands.hand_inputs(memory, turning), draws)
        memory.moved(rates if own < 0.8 else np.array([[1.0, -1.0]]))
        rows.append(rates[0])
    return np.reshape(rows, (DECISIONS, HAND_DRAWS, 2)).sum(axis=1)


def constant(outputs):
    """A network that says the same of everything."""
    network = intent.bt.Network([], None)
    network.weights.append(np.zeros((intent.OUTPUTS, intent.INPUTS), np.float32))
    network.biases.append(np.array([outputs.get(index, 0.0) for index in range(intent.OUTPUTS)], np.float32))
    standardize = intent.bt.Standardizer(np.zeros(intent.INPUTS, np.float32), np.ones(intent.INPUTS, np.float32))
    law = np.array(LAW, np.float32).astype(np.float64)
    return intent.LookModel(network, standardize, intent.TurnLaw(law[:3], law[3:]))


def decide_place(expected, looks):
    """As TestPlacesAsTheTool in intent_tests.cpp: the looks with an enemy certain to come out at one place of the
    outputs and, by the pitch bins, level, among a threat place and an enemy out of sight."""
    features = np.zeros((1, intent.bt.FEATURE_COUNT), np.float16)
    enemy = intent.SLOTS[1]
    features[0, [intent.THREATS, intent.THREATS + 1, intent.THREATS + 2]] = 1.0, 45.0 / 180.0, 11.25 / 90.0
    features[0, [enemy, enemy + 8, enemy + 9]] = 1.0, -67.5 / 180.0, -5.625 / 90.0
    expecter = constant({expected: CERTAIN, intent.COMPONENTS + 7: CERTAIN})
    return go(constant(looks), expecter, PLACE_SETTINGS, PLACE_DECISIONS, lambda step: features)[0]


def print_looks(name, rows):
    print(f'constexpr float {name}[{len(rows)}][{len(rows[0])}] = {{')
    for row in rows:
        print('    { ' + ', '.join(f'{value:.6f}f' for value in row) + ' },')
    print('};\n')


def main():
    print('#pragma once\n\n// Made by make_intent_table.py; do not edit it.\n')
    print('// The view wanted, the look\'s target, the seconds since its turn began, those the turn takes and')
    print('// those the look and the one before were held, after each decision.')
    for name, version in (('WantedFirstLooks', 1), ('WantedLooks', 2)):
        rows, outputs = decide(version)
        print_looks(name, rows)
    print('// The same where enemies count by the chance that one comes, from a file without sights.')
    print_looks('WantedChanceLooks', decide(intent.SURE_VERSION, True, True)[0])
    print('// The same where an enemy is certain to come out at the second enemy out of sight, in a bare direction, and')
    print('// at the first threat place, whose height is not that of the pitch bins.')
    anywhere, at_threat = {intent.OUTPUTS - 1: NEVER}, {22: CERTAIN, intent.OUTPUTS - 1: OFTEN}
    for name, expected, looks in (('WantedEnemyLooks', intent.YAW_BINS + intent.ENEMY + 1, anywhere),
                                  ('WantedBareLooks', 27, anywhere),
                                  ('WantedHeightLooks', intent.YAW_BINS, at_threat)):
        print_looks(name, decide_place(expected, looks))
    print('// What a map with made-up sights tells at some places: of each ring the sums along and across the world')
    print('// and its last value, then all weights and a hundredth of all pitches.')
    print_looks('WantedSights', told_sights())
    print('// The looks of a file with sights on a way through that map, as the others.')
    print_looks('WantedSightLooks', decide_with_sights())
    print('// The same where enemies count by the chance that one comes.')
    print_looks('WantedChanceSightLooks', decide_with_sights(True))
    print('// Sums of the yaw and the pitch rates that a hand draws, some draws to a row.')
    print_looks('WantedHandRates', hand_rates())
    for name, values in zip(('LookOutputs', 'EnemyOutputs'), outputs):
        print(f'// What the network of {"looks" if name == "LookOutputs" else "enemies"} says at the last decision.')
        print(f'constexpr float {name}[{len(values)}] = {{')
        for start in range(0, len(values), 8):
            print('    ' + ', '.join(f'{value:.6f}f' for value in values[start:start + 8]) + ',')
        print('};' + ('\n' if name == 'LookOutputs' else ''))


if __name__ == '__main__':
    main()
