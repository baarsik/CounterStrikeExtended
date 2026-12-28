#!/usr/bin/env python3
"""Learn from people where to look next, for how long, and how fast to turn there.

A policy that draws every decision anew has looks with no purpose that lasts.
This cuts people's views in demos (.bbtrain) into looks and the turns between
them, and trains two small networks: one tells when a look is left, where the
next one goes and how long the turn takes; the other tells where an enemy will
come into sight, from wherever the view is, and how likely one comes at all, and
learns from bots' games too.
A third part, the hand of botbrain_hand.py, turns the view to a look and holds
it there as people do. On maps whose sights botbrain_sights.py learned, another
network that is told those says where an enemy will come into sight.
The replay lets the looks, a policy, or a policy that follows the looks steer
the view along recorded ways, without a game, and counts what its view does
next to the recorded one. The ways are those of people (.bbtrain) or of bots
in games (.bbroll).

    python3 tools/botbrain_intent.py labels demos/valid
    python3 tools/botbrain_intent.py train --output looks.bbintent --professionals demos/train --public demos/public \\
        --bots self-play/
    python3 tools/botbrain_intent.py hand --model old.bbintent --output looks.bbintent demos/train
    python3 tools/botbrain_intent.py sights --model old.bbintent --output looks.bbintent --maps cstrike/maps \\
        --people demos/train --bots self-play/
    python3 tools/botbrain_intent.py chance --model old.bbintent --output looks.bbintent --professionals demos/train \\
        --public demos/public --bots self-play/
    python3 tools/botbrain_intent.py evaluate --model looks.bbintent demos/valid
    python3 tools/botbrain_intent.py replay --model looks.bbintent --policy bot.bbmodel --rein 0.3 -- demos/valid

docs/bot-brain.md describes the method, its limits and what came of it.
"""
import argparse
from functools import lru_cache
from multiprocessing import get_context
from pathlib import Path
import struct
import sys
import time
from typing import NamedTuple

# The tools beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_hand as hands  # noqa: E402
import botbrain_rl as rl  # noqa: E402
import botbrain_sights as sights  # noqa: E402
import botbrain_train as bt  # noqa: E402

np = bt.np
if np is None:
    raise SystemExit('numpy is required')

MAGIC = b'BBINTENT'
FILE_VERSION = 4

# A look stays within this many degrees both ways for this long; less is part of a turn. Looks this near each other
# with a shorter gap are one: the hand corrected. With 0.3 s glances were lost: looks then went back and forth half as
# often (2 wide swings answered in 10 min on bots' ways, 5 with 0.12), and first sights were 0.6 degrees farther off.
LOOK_DEGREES = 5.0
LOOK_SECONDS = 0.12
CORRECTION_SECONDS = 0.12
# Longer steps between decisions, as at a death, end a stretch.
BREAK_SECONDS = 0.25
SHORTEST_STRETCH = 30
AGE_LIMIT = 6.0

# Offsets in the features, as in src/botbrain/features.cpp.
VELOCITY_FORWARD, VELOCITY_LEFT, SPEED, ON_GROUND, PITCH, YAW_SIN, YAW_COS = 0, 1, 3, 4, 45, 46, 47
SPEED_UNITS = 250.0
PITCH_DEGREES = 90.0
YAW_DEGREES = 180.0
FINE_DEGREES = 10.0
RATE_DEGREES = 360.0
DISTANCE_UNITS = 1024.0
MAP_UNITS = 4096.0
MEMORY_SECONDS = 5.0
EYE_RAYS, WAIST_RAYS, DROPS = (73, 16), (89, 16), (107, 8)
GOALS, GOAL_COUNT, GOAL_FEATURES = 116, 4, 8
INTENT_KNOWN, INTENT_WAY, INTENT_GOAL = 149, 151, 154
ENEMIES, MATES = 5, 4
SLOTS = rl.PLAYER_OFFSET + rl.PLAYER_SLOT_FEATURES * np.arange(ENEMIES + MATES)
THREATS, THREAT_COUNT, THREAT_FEATURES = 410, 3, 8
VIEW_HALF_WIDTH, VIEW_HALF_HEIGHT = 50.0, 40.0
PREVIOUS = bt.PREVIOUS_ACTION_OFFSET
PREVIOUS_YAW, PREVIOUS_PITCH, HOLD_TURN = PREVIOUS + 2, PREVIOUS + 3, PREVIOUS + 17

# What a look may go to besides a bare direction.
CANDIDATES = ('threat 1', 'threat 2', 'threat 3', 'enemy 1', 'enemy 2', 'way', 'goal', 'velocity', 'last look',
              'look before', 'mate')
CANDIDATE_COUNT = len(CANDIDATES)
ENEMY, WAY, GOAL, VELOCITY, LAST, BEFORE, MATE = 3, 5, 6, 7, 8, 9, 10
# Those whose height is known.
HAS_PITCH = np.array([name.split()[0] in ('threat', 'enemy', 'last', 'look', 'mate') for name in CANDIDATES])

# The next look's direction is a mixture: even over each of 36 bins of 10 degrees from the view, and around each
# candidate: near it with its height, near it, and about it, both with a height from the pitch bins.
YAW_BINS = 36
YAW_BIN = 360.0 / YAW_BINS
NEAR_DEGREES, ABOUT_DEGREES, NEAR_PITCH_DEGREES = 2.0, 7.0, 2.5
KINDS = 3
COMPONENTS = YAW_BINS + KINDS * CANDIDATE_COUNT
# The components that bring their own height.
OWN_PITCH = np.zeros(COMPONENTS, bool)
OWN_PITCH[YAW_BINS:YAW_BINS + CANDIDATE_COUNT] = True
PITCH_EDGES = np.array([-89.0, -40, -25, -15, -10, -6, -3, -1, 1, 3, 6, 10, 15, 25, 40, 89])
PITCH_BINS = len(PITCH_EDGES) - 1
# A look drawn in an outermost pitch bin goes here: people hardly look higher or lower.
STEEPEST_LOOK = 45.0
# How much longer or shorter than usual for its angle a turn takes, in tenths of all turns.
TURN_BINS = 10
OUTPUTS = COMPONENTS + PITCH_BINS + TURN_BINS + 1
TURN_TAIL = 0.35
SHORTEST_TURN = 0.03

LOOK_INPUTS = 5 + 4 * 2 + 1
CANDIDATE_INPUTS = 6
INPUTS = bt.FEATURE_COUNT + LOOK_INPUTS + CANDIDATE_INPUTS * (CANDIDATE_COUNT - 2)

ROW = np.dtype([('age', 'f4'), ('gap', 'f4'), ('lengths', 'f4', (2,)), ('view_pitch', 'f4'), ('public', 'f4'),
                ('yaws', 'f4', (CANDIDATE_COUNT,)), ('pitches', 'f4', (CANDIDATE_COUNT,)),
                ('distances', 'f4', (CANDIDATE_COUNT,)), ('present', '?', (CANDIDATE_COUNT,)),
                # What is learned: the next look from the view, how long the turn took, and the row's weights in
                # where, how fast, leaving and staying (seconds).
                ('yaw', 'f4'), ('pitch', 'f4'), ('turn', 'f4'), ('goes', 'f4'), ('turns', 'f4'), ('leaves', 'f4'),
                ('stays', 'f4'), ('file', 'i4')])
WEIGHTS = ('goes', 'turns', 'leaves', 'stays')


def wrap(degrees):
    return (degrees + 180.0) % 360.0 - 180.0


def bearing(forward, left):
    return np.degrees(np.arctan2(np.asarray(left, np.float64), np.asarray(forward, np.float64)))


class Look(NamedTuple):
    arrive: int  # its first row
    leave: int  # the first row that turns on to the next look, or one past the last row
    yaw: float
    pitch: float


def steady_spans(yaw, pitch, times):
    """First and last rows of the spans in which the view stays within LOOK_DEGREES for LOOK_SECONDS."""
    yaw, pitch, times = yaw.tolist(), pitch.tolist(), times.tolist()
    spans = []
    start = 0
    box = (yaw[0], yaw[0], pitch[0], pitch[0])

    def grown(box, row):
        left, right, up, down = box
        grown_box = (min(left, yaw[row]), max(right, yaw[row]), min(up, pitch[row]), max(down, pitch[row]))
        fits = grown_box[1] - grown_box[0] <= LOOK_DEGREES and grown_box[3] - grown_box[2] <= LOOK_DEGREES
        return grown_box if fits else None

    for row in range(1, len(yaw)):
        wider = grown(box, row)
        if wider is not None:
            box = wider
            continue
        ended = times[row - 1] - times[start] >= LOOK_SECONDS
        if ended:
            spans.append((start, row - 1))
        start = row
        box = (yaw[row], yaw[row], pitch[row], pitch[row])
        # The rows just before may belong to the new span.
        while not ended and start > 0 and not (spans and start - 1 <= spans[-1][1]):
            wider = grown(box, start - 1)
            if wider is None:
                break
            box = wider
            start -= 1
    if times[-1] - times[start] >= LOOK_SECONDS:
        spans.append((start, len(yaw) - 1))
    return spans


def find_looks(yaw, pitch, times):
    """The looks of a stretch; yaw without jumps at 180 degrees."""
    looks = []
    for first, last in steady_spans(yaw, pitch, times):
        middle = (float(np.median(yaw[first:last + 1])), float(np.median(pitch[first:last + 1])))
        if (looks and np.hypot(middle[0] - looks[-1][2], middle[1] - looks[-1][3]) < LOOK_DEGREES
                and times[first] - times[looks[-1][1]] < CORRECTION_SECONDS):
            looks[-1][1] = last
            continue
        looks.append([first, last, *middle])
    yaw_steps, pitch_steps = np.append(np.diff(yaw), 0.0), np.append(np.diff(pitch), 0.0)
    slowest = 0.02
    for look, after in zip(looks, looks[1:]):
        yaw_way, pitch_way = after[2] - look[2], after[3] - look[3]
        toward = (yaw_steps * np.sign(yaw_way) if abs(yaw_way) >= abs(pitch_way) else pitch_steps * np.sign(pitch_way))
        row = look[1]
        while row > look[0] + 2 and toward[row - 1] > slowest:
            row -= 1
        look[1] = row if toward[row] > 0.0 else row + 1
    if looks:
        looks[-1][1] += 1
    return [Look(*look) for look in looks]


def turned(features, yaw, pitch):
    """Features as seen with the view turned so many degrees to the left and down. All but the rays and drops are
    exact; those are read between their neighbours."""
    features = features.copy()
    cosine = np.cos(np.radians(yaw)).astype(np.float32)[:, None]
    sine = np.sin(np.radians(yaw)).astype(np.float32)[:, None]
    goals = GOALS + GOAL_FEATURES * np.arange(GOAL_COUNT)
    forward = np.concatenate([[VELOCITY_FORWARD], goals + 2, goals + 5, [INTENT_WAY, INTENT_GOAL], SLOTS + 4,
                              SLOTS + 12])
    ahead, left = features[:, forward], features[:, forward + 1]
    features[:, forward] = ahead * cosine + left * sine
    features[:, forward + 1] = left * cosine - ahead * sine
    features[:, PITCH] = np.clip(features[:, PITCH] + pitch / PITCH_DEGREES, -1.0, 1.0)
    old_sine, old_cosine = features[:, YAW_SIN].copy(), features[:, YAW_COS].copy()
    features[:, YAW_SIN] = old_sine * cosine[:, 0] + old_cosine * sine[:, 0]
    features[:, YAW_COS] = old_cosine * cosine[:, 0] - old_sine * sine[:, 0]
    rows = np.arange(len(features))[:, None]
    for start, count in (EYE_RAYS, WAIST_RAYS, DROPS):
        steps = yaw * count / 360.0
        whole = np.floor(steps).astype(int)
        share = (steps - whole)[:, None].astype(np.float32)
        ring = features[:, start:start + count]
        columns = (whole[:, None] + np.arange(count)) % count
        features[:, start:start + count] = (ring[rows, columns] * (1.0 - share)
                                            + ring[rows, (columns + 1) % count] * share)
    aims = [(slot + 8, slot, slot + 2) for slot in SLOTS]
    aims += [(THREATS + THREAT_FEATURES * place + 1, THREATS + THREAT_FEATURES * place, None)
             for place in range(THREAT_COUNT)]
    for aim, known, in_view in aims:
        there = features[:, known] > 0.0
        side = wrap(features[:, aim] * YAW_DEGREES - yaw)
        height = features[:, aim + 1] * PITCH_DEGREES - pitch
        for column, value in ((aim, side / YAW_DEGREES), (aim + 1, np.clip(height / PITCH_DEGREES, -1.0, 1.0)),
                              (aim + 2, np.clip(side / FINE_DEGREES, -1.0, 1.0)),
                              (aim + 3, np.clip(height / FINE_DEGREES, -1.0, 1.0))):
            features[:, column] = np.where(there, value, 0.0)
        if in_view is not None:
            features[:, in_view] = ((features[:, known + 1] > 0.0) & (np.abs(side) <= VIEW_HALF_WIDTH)
                                    & (np.abs(height) <= VIEW_HALF_HEIGHT))
    return features


def find_candidates(features, yaw, pitch):
    """World directions, heights, distances and presence of the candidates of recorded rows, the looks before left
    out."""
    shape = (len(features), CANDIDATE_COUNT)
    yaws, pitches, distances = (np.zeros(shape, np.float32) for _ in range(3))
    present = np.zeros(shape, bool)

    def column(index):
        return features[:, index].astype(np.float32)

    def aimed(candidate, there, aim, distance):
        present[:, candidate] = there
        yaws[:, candidate] = yaw + column(aim) * YAW_DEGREES
        pitches[:, candidate] = pitch + column(aim + 1) * PITCH_DEGREES
        distances[:, candidate] = distance * DISTANCE_UNITS

    for place in range(THREAT_COUNT):
        base = THREATS + THREAT_FEATURES * place
        aimed(place, column(base) > 0.0, base + 1, column(base + 5))
    for index in range(2):
        slot = SLOTS[index]
        aimed(ENEMY + index, (column(slot) > 0.0) & (column(slot + 1) == 0.0), slot + 8, column(slot + 7))
    slot = SLOTS[ENEMIES]
    aimed(MATE, column(slot) > 0.0, slot + 8, column(slot + 7))
    known = column(INTENT_KNOWN) > 0.0
    for candidate, start, least, unit in ((WAY, INTENT_WAY, 0.5, 100.0), (GOAL, INTENT_GOAL, 0.025, MAP_UNITS),
                                          (VELOCITY, VELOCITY_FORWARD, 0.2, 100.0)):
        length = np.hypot(column(start), column(start + 1))
        present[:, candidate] = (length > least) & (known if candidate != VELOCITY else True)
        yaws[:, candidate] = yaw + bearing(column(start), column(start + 1))
        distances[:, candidate] = np.minimum(length, 1.0) * unit
    return yaws, pitches, distances, present


class Rollout:
    """A file of bots' decisions (.bbroll), read when it is asked for, as many do not fit in memory."""

    def __init__(self, path):
        self.path = path

    @property
    def samples(self):
        records = rl.map_rollout(self.path)
        return np.asarray(records)[np.lexsort((records['time'], records['episode']))]


def open_recordings(paths, log=print):
    """People's (.bbtrain) and bots' (.bbroll) recordings, folders for all in them."""
    people, bots = [], []
    for path in map(Path, paths):
        found = sorted([*path.glob('*.bbtrain'), *path.glob('*.bbroll')]) if path.is_dir() else [path]
        for file in found:
            (bots if file.suffix == '.bbroll' else people).append(file)
    return (bt.open_files(people, log) if people else []) + [Rollout(path) for path in bots]


def split_lives(samples):
    """The rows of each stretch of decisions without a break."""
    times = samples['time'].astype(np.float64)
    steps = np.diff(times)
    breaks = np.flatnonzero((np.diff(samples['episode'].astype(np.int64)) != 0) | (steps > BREAK_SECONDS)
                            | (steps <= 0.0)) + 1
    return [part for part in np.split(np.arange(len(samples)), breaks) if len(part) >= SHORTEST_STRETCH]


def views(features):
    """World directions and heights the features were seen from."""
    yaw = np.degrees(np.arctan2(features[:, YAW_SIN].astype(np.float64), features[:, YAW_COS].astype(np.float64)))
    return yaw, features[:, PITCH].astype(np.float64) * PITCH_DEGREES


class Stretch(NamedTuple):
    """Consecutive decisions of one life."""
    samples: np.ndarray
    yaw: np.ndarray  # without jumps
    pitch: np.ndarray
    times: np.ndarray
    in_sight: np.ndarray
    looks: list


def read_stretches(file, rows=None):
    samples = np.array(file.samples[:rows])
    if not len(samples):
        return
    for part in split_lives(samples):
        rows_of = samples[part[0]:part[-1] + 1]
        features = rows_of['features']
        yaw, pitch = views(features)
        yaw = np.degrees(np.unwrap(np.radians(yaw)))
        moments = rows_of['time'].astype(np.float64)
        yield Stretch(rows_of, yaw, pitch, moments, (features[:, SLOTS[:ENEMIES] + 1] > 0.0).any(axis=1),
                      find_looks(yaw, pitch, moments))


def look_length(look, times):
    return min(times[min(look.leave, len(times) - 1)] - times[look.arrive], AGE_LIMIT)


def look_rows(files, public, keep, rng, rows=None):
    """Features and ROWs at which people left a look, and a share keep of the decisions at which they stayed."""
    kept_features, kept_rows = [], []
    for number, file in enumerate(files):
        for stretch in read_stretches(file, rows):
            times, looks, in_sight = stretch.times, stretch.looks, stretch.in_sight
            yaws, pitches, distances, present = find_candidates(stretch.samples['features'], stretch.yaw,
                                                                stretch.pitch)
            gaps = np.append(np.diff(times), bt.DECISION_SECONDS)
            for order, look in enumerate(looks):
                quiet = np.arange(look.arrive, look.leave)
                quiet = quiet[~in_sight[quiet]]
                chosen = quiet[rng.random(len(quiet)) < keep]
                leaves = order + 1 < len(looks) and not in_sight[look.leave]
                index = np.append(chosen, look.leave) if leaves else chosen
                if not len(index):
                    continue
                row = np.zeros(len(index), ROW)
                row['age'], row['gap'] = times[index] - times[look.arrive], gaps[index]
                row['stays'] = gaps[index] / keep
                row['view_pitch'], row['public'], row['file'] = stretch.pitch[index], public, number
                row['yaws'], row['pitches'] = yaws[index], pitches[index]
                row['distances'], row['present'] = distances[index], present[index]
                for back in range(1, min(order, 2) + 1):
                    past = looks[order - back]
                    row['yaws'][:, LAST + back - 1], row['pitches'][:, LAST + back - 1] = past.yaw, past.pitch
                    row['present'][:, LAST + back - 1] = True
                    row['lengths'][:, back - 1] = look_length(past, times)
                row['yaws'] = wrap(row['yaws'] - stretch.yaw[index][:, None])
                if leaves:
                    after = looks[order + 1]
                    row['leaves'][-1], row['stays'][-1] = 1.0, gaps[look.leave]
                    if not in_sight[look.leave:after.arrive + 1].any():
                        row['goes'][-1] = row['turns'][-1] = 1.0
                        row['yaw'][-1], row['pitch'][-1] = after.yaw - stretch.yaw[look.leave], after.pitch
                        row['turn'][-1] = times[after.arrive] - times[look.leave]
                kept_features.append(stretch.samples['features'][index])
                kept_rows.append(row)
    if not kept_rows:
        raise SystemExit('No looks in these recordings')
    return np.concatenate(kept_features), np.concatenate(kept_rows)


# An enemy's place counts as one to look at this long before he comes into sight there, if he was out of it for so long.
EXPECT_SECONDS, UNSEEN_SECONDS = 3.0, 0.5


def sight_rows(files, each, rng):
    """Features and ROWs of up to so many decisions before every time an enemy came into sight, the way to look then
    being to where he did. Of several enemies the one nearest to the view counts."""
    kept_features, kept_rows = [], []
    for number, file in enumerate(files):
        samples = file.samples
        slots = SLOTS[:ENEMIES]
        for life in split_lives(samples):
            in_sight = (samples['features'][life[0]:life[-1] + 1][:, slots + 1] > 0.0).any(axis=1)
            times = samples['time'][life].astype(np.float64)
            for sight in np.flatnonzero(in_sight[1:] & ~in_sight[:-1]) + 1:
                seen = np.flatnonzero(in_sight[:sight])
                quiet = np.arange(seen[-1] + 1 if len(seen) else 0, sight)
                if times[sight] - times[quiet[0]] < UNSEEN_SECONDS:
                    continue
                quiet = quiet[times[sight] - times[quiet] <= EXPECT_SECONDS]
                chosen = np.sort(rng.choice(quiet, min(each, len(quiet)), replace=False))
                then = samples['features'][life[sight]][None].astype(np.float64)
                (then_yaw,), (then_pitch,) = views(then)
                side = np.where(then[0, slots + 1] > 0.0, then[0, slots + 8] * YAW_DEGREES, np.inf)
                nearest = np.abs(side).argmin()
                features = samples['features'][life[chosen]]
                yaw, pitch = views(features)
                row = np.zeros(len(chosen), ROW)
                yaws, row['pitches'], row['distances'], row['present'] = find_candidates(features, yaw, pitch)
                row['yaws'] = wrap(yaws - yaw[:, None])
                row['view_pitch'], row['file'], row['gap'] = pitch, number, bt.DECISION_SECONDS
                row['yaw'] = wrap(then_yaw + side[nearest] - yaw)
                row['pitch'] = then_pitch + then[0, slots[nearest] + 9] * PITCH_DEGREES
                # Neither the time of the turn nor that of leaving is learned from these.
                row['goes'] = row['leaves'] = row['stays'] = 1.0
                kept_features.append(np.array(features))
                kept_rows.append(row)
    if not kept_rows:
        raise SystemExit('No enemy comes into sight in these recordings')
    return np.concatenate(kept_features), np.concatenate(kept_rows)


def chance_rows(files, keep, rng):
    """Features and ROWs of a share keep of the decisions with no enemy in sight. A row's 'leaves' is 1 if one comes
    into sight within EXPECT_SECONDS. The time before a round is among them, when none does."""
    kept_features, kept_rows = [], []
    for number, file in enumerate(files):
        samples = file.samples
        for life in split_lives(samples):
            part = samples[life[0]:life[-1] + 1]
            in_sight = (part['features'][:, SLOTS[:ENEMIES] + 1] > 0.0).any(axis=1)
            times = part['time'].astype(np.float64)
            sights = np.append(times[in_sight], np.inf)
            coming = sights[np.searchsorted(np.flatnonzero(in_sight), np.arange(len(part)))] - times
            # Nobody knows what would have come after the end of a life.
            known = (coming <= EXPECT_SECONDS) | (times + EXPECT_SECONDS <= times[-1])
            chosen = np.flatnonzero(~in_sight & known & (rng.random(len(part)) < keep))
            if not len(chosen):
                continue
            features = np.array(part['features'][chosen])
            yaw, pitch = views(features)
            row = np.zeros(len(chosen), ROW)
            yaws, row['pitches'], row['distances'], row['present'] = find_candidates(features, yaw, pitch)
            row['yaws'] = wrap(yaws - yaw[:, None])
            row['view_pitch'], row['file'], row['gap'] = pitch, number, bt.DECISION_SECONDS
            row['leaves'], row['stays'] = coming[chosen] <= EXPECT_SECONDS, 1.0
            kept_features.append(features)
            kept_rows.append(row)
    if not kept_rows:
        raise SystemExit('No quiet time in these recordings')
    return np.concatenate(kept_features), np.concatenate(kept_rows)


def network_inputs(features, rows):
    """The features without the decision before, which would tell that the view turns, then the looks so far and the
    candidates."""
    features = np.array(features, np.float32)
    features[:, bt.PREVIOUS] = 0.0
    age = rows['age']
    columns = [np.minimum(age, AGE_LIMIT) / 2.0, np.exp(-age / 0.3), np.exp(-age), rows['lengths'][:, 0] / 2.0,
               rows['lengths'][:, 1] / 2.0, rows['public']]
    for candidate in range(CANDIDATE_COUNT):
        there = rows['present'][:, candidate].astype(np.float32)
        side = rows['yaws'][:, candidate]
        height = there * HAS_PITCH[candidate] * (rows['pitches'][:, candidate] - rows['view_pitch']) / 20.0
        around = [there * np.sin(np.radians(side)), there * np.cos(np.radians(side))]
        if candidate in (LAST, BEFORE):
            columns += [*around, there * np.abs(side) / 90.0, height]
        else:
            columns += [there, *around, there * np.tanh(side / 10.0), height,
                        there * np.minimum(rows['distances'][:, candidate], 3000.0) / 1000.0]
    return np.concatenate([features, np.stack(columns, axis=1).astype(np.float32)], axis=1)


# The inputs that tell of the looks so far: a network that says where enemies come from must not go by them.
HISTORY = np.concatenate([bt.FEATURE_COUNT + np.arange(6),
                          bt.FEATURE_COUNT + 6 + CANDIDATE_INPUTS * LAST + np.arange(8)])


def usable_components(rows):
    present = rows['present']
    return np.concatenate([np.ones((len(rows), YAW_BINS), bool), present & HAS_PITCH, present, present], axis=1)


def normal_cdf(x):
    """Within 1e-7 (Abramowitz and Stegun, 26.2.17)."""
    k = 1.0 / (1.0 + 0.2316419 * np.abs(x))
    series = k * (0.319381530 + k * (-0.356563782 + k * (1.781477937 + k * (-1.821255978 + k * 1.330274429))))
    tail = np.exp(-0.5 * x * x) / np.sqrt(2.0 * np.pi) * series
    return np.where(x >= 0.0, 1.0 - tail, tail)


def mass_around(rows, middle, half):
    """Every component's share within half degrees of a direction from the view."""
    masses = np.zeros((len(rows), COMPONENTS))
    bin_middles = -180.0 + YAW_BIN * (np.arange(YAW_BINS) + 0.5)
    apart = np.abs(wrap(middle[:, None] - bin_middles))
    masses[:, :YAW_BINS] = np.clip(YAW_BIN / 2.0 + half - apart, 0.0, min(YAW_BIN, 2.0 * half)) / YAW_BIN
    offset = wrap(middle[:, None] - rows['yaws'])
    for kind, spread in enumerate((NEAR_DEGREES, NEAR_DEGREES, ABOUT_DEGREES)):
        start = YAW_BINS + kind * CANDIDATE_COUNT
        masses[:, start:start + CANDIDATE_COUNT] = (normal_cdf((offset + half) / spread)
                                                    - normal_cdf((offset - half) / spread))
    return masses


def heights_around(rows, height_shares, height, half):
    """Every component's share within half degrees of a height, by its own or by the shares of the pitch bins."""
    inside = np.minimum(height[:, None] + half, PITCH_EDGES[1:]) - np.maximum(height[:, None] - half, PITCH_EDGES[:-1])
    drawn = (height_shares * np.clip(inside, 0.0, None) / np.diff(PITCH_EDGES)).sum(axis=1)
    masses = np.repeat(drawn[:, None], COMPONENTS, axis=1)
    offset = height[:, None] - rows['pitches']
    masses[:, OWN_PITCH] = (normal_cdf((offset + half) / NEAR_PITCH_DEGREES)
                            - normal_cdf((offset - half) / NEAR_PITCH_DEGREES))
    return masses


def component_densities(rows):
    """Every component's density at the next look: over yaw, and over pitch for those with their own height."""
    def normal(offset, spread):
        return np.exp(-0.5 * (offset / spread) ** 2) / (spread * np.sqrt(2.0 * np.pi))
    offset = wrap(rows['yaw'][:, None] - rows['yaws'])
    near, about = normal(offset, NEAR_DEGREES), normal(offset, ABOUT_DEGREES)
    height = normal(rows['pitch'][:, None] - rows['pitches'], NEAR_PITCH_DEGREES)
    bins = np.zeros((len(rows), YAW_BINS))
    bins[np.arange(len(rows)), yaw_bin(rows['yaw'])] = 1.0 / YAW_BIN
    return np.concatenate([bins, near * height, near, about], axis=1)


def yaw_bin(yaw):
    return ((wrap(yaw) + 180.0) // YAW_BIN).astype(int) % YAW_BINS


def softmax(logits):
    return np.exp(bt.log_softmax(np.asarray(logits, np.float64)))


def split_outputs(outputs):
    return np.split(outputs, [COMPONENTS, COMPONENTS + PITCH_BINS, COMPONENTS + PITCH_BINS + TURN_BINS], axis=1)


def component_shares(outputs, rows):
    return softmax(np.where(usable_components(rows), outputs[:, :COMPONENTS], -1e9))


class TurnLaw(NamedTuple):
    """The usual time of a turn by its angle, and the edges of the bins of how far people are off it, in logarithms."""
    curve: np.ndarray
    edges: np.ndarray

    @staticmethod
    def difficulty(angle):
        return np.log2(1.0 + angle / 4.0)

    @classmethod
    def fit(cls, rows):
        rows = rows[rows['turns'] > 0.0]
        logs = np.log(np.maximum(rows['turn'].astype(np.float64), SHORTEST_TURN))
        difficulty = cls.difficulty(turn_angle(rows).astype(np.float64))
        # A parabola, or less when all turns are alike.
        curve = np.zeros(3)
        degree = min(2, len(np.unique(np.round(difficulty, 2))) - 1)
        curve[2 - degree:] = np.polyfit(difficulty, logs, degree)
        return cls(curve, np.quantile(logs - np.polyval(curve, difficulty), np.arange(1, TURN_BINS) / TURN_BINS))

    def bins(self, rows):
        logs = np.log(np.maximum(rows['turn'], SHORTEST_TURN))
        return np.digitize(logs - np.polyval(self.curve, self.difficulty(turn_angle(rows))), self.edges)

    def seconds(self, bins, angle, uniform):
        edges = np.concatenate([[self.edges[0] - TURN_TAIL], self.edges, [self.edges[-1] + TURN_TAIL]])
        off = edges[bins] + (edges[bins + 1] - edges[bins]) * uniform
        return np.exp(np.polyval(self.curve, self.difficulty(angle)) + off)


def turn_angle(rows):
    return np.hypot(rows['yaw'], rows['pitch'] - rows['view_pitch'])


def look_losses(outputs, rows, law):
    """The gradient of the mean loss with respect to the outputs, and each part's losses: 'where' in density over yaw
    and pitch, 'yaw' that of the bin of 10 degrees, 'fast' for the turn's time, 'leave' for staying and leaving."""
    where, heights, speeds, leave = split_outputs(outputs.astype(np.float64))
    gradients = [np.zeros_like(part) for part in (where, heights, speeds, leave)]
    going = np.flatnonzero(rows['goes'] > 0.0)
    gone = rows[going]
    index = np.arange(len(going))
    usable = usable_components(gone)
    shares = softmax(np.where(usable, where[going], -1e9))
    pitch_shares = softmax(heights[going])
    pitch_bin = np.clip(np.digitize(gone['pitch'], PITCH_EDGES) - 1, 0, PITCH_BINS - 1)
    pitch_density = pitch_shares[index, pitch_bin] / np.diff(PITCH_EDGES)[pitch_bin]
    parts = shares * component_densities(gone) * np.where(OWN_PITCH, 1.0, pitch_density[:, None])
    density = parts.sum(axis=1) + 1e-12
    responsible = parts / density[:, None]
    weight = gone['goes'][:, None]
    gradients[0][going] = (shares - responsible) * usable * weight
    pitch_shares[index, pitch_bin] -= 1.0
    gradients[1][going] = pitch_shares * responsible[:, ~OWN_PITCH].sum(axis=1, keepdims=True) * weight
    speed_shares = softmax(speeds[going])
    speed_bin = law.bins(gone)
    fast = -np.log(speed_shares[index, speed_bin])
    speed_shares[index, speed_bin] -= 1.0
    gradients[2][going] = speed_shares * gone['turns'][:, None]
    # Leaving is a chance a second, so that decisions of any length learn and give the same.
    log_rate = np.clip(leave[:, 0], *LEAVING_BOUNDS)
    expected = np.exp(log_rate) * rows['stays']
    gradients[3][:, 0] = expected - rows['leaves']
    bin_middle = -180.0 + YAW_BIN * (yaw_bin(gone['yaw']) + 0.5)
    losses = {'yaw': -np.log((shares * mass_around(gone, bin_middle, YAW_BIN / 2.0)).sum(axis=1) + 1e-12),
              'where': -np.log(density), 'fast': fast, 'leave': expected - rows['leaves'] * log_rate, 'going': going}
    return np.concatenate(gradients, axis=1).astype(np.float32) / len(rows), losses


class LookModel:
    def __init__(self, network, standardize, law):
        self.network, self.standardize, self.law = network, standardize, law

    def outputs(self, features, rows):
        return self.network.forward(self.standardize(network_inputs(features, rows)))[-1]


class Training(NamedTuple):
    hidden: tuple = (256, 256)
    epochs: int = 3
    batch: int = 512
    learning_rate: float = 1e-3
    dropout: float = 0.1


def from_other_views(features, rows, rng):
    """Half of the rows as seen with the view turned aside, most of them by some ten degrees and some by any angle."""
    count = len(rows)
    aside = np.where(rng.random(count) < 0.3, rng.uniform(-180.0, 180.0, count), rng.normal(0.0, 30.0, count))
    aside = np.where(rng.random(count) < 0.5, aside, 0.0)
    rows = rows.copy()
    rows['yaws'], rows['yaw'] = wrap(rows['yaws'] - aside[:, None]), wrap(rows['yaw'] - aside)
    return turned(np.asarray(features, np.float32), aside, np.zeros(count)), rows


def fit(features, rows, law, training, rng, any_view=False):
    """A network trained on rows whose weights say how much each counts. With any_view it learns to say the same of a
    place from wherever the view is, and whatever the looks before were."""
    def pick(chosen):
        return (from_other_views(features[chosen], rows[chosen], rng) if any_view
                else (features[chosen], rows[chosen]))

    inputs = network_inputs(*pick(rng.choice(len(rows), min(len(rows), 60000), replace=False)))
    spread = inputs.std(axis=0)
    scale = np.where(spread < 1e-6, 0.0, 1.0 / np.maximum(spread, 0.1))
    if any_view:
        scale[HISTORY] = 0.0
    standardize = bt.Standardizer(inputs.mean(axis=0).astype(np.float32), scale.astype(np.float32))
    network = bt.Network([INPUTS, *training.hidden, OUTPUTS], rng)
    model = LookModel(network, standardize, law)
    optimizer = rl.Adam(network.parameters(), training.learning_rate)
    batches = max(1, len(rows) // training.batch)
    steps, step, warm_up = training.epochs * batches, 0, 200
    for _ in range(training.epochs):
        for chosen in np.array_split(rng.permutation(len(rows)), batches):
            step += 1
            cooling = 0.5 * (1.0 + np.cos(np.pi * step / steps)) + 0.02
            optimizer.rate = training.learning_rate * min(1.0, step / warm_up) * cooling
            seen, answers = pick(chosen)
            inputs = standardize(network_inputs(seen, answers))
            inputs = inputs * (rng.random(inputs.shape, np.float32) >= training.dropout)
            activations = network.forward(inputs)
            gradient, _ = look_losses(activations[-1], answers, law)
            optimizer.update(network.backward(activations, gradient), 1.0)
    if any_view:
        # It never learned what to say of the looks before.
        past = YAW_BINS + (CANDIDATE_COUNT * np.arange(KINDS)[:, None] + (LAST, BEFORE)).ravel()
        network.weights[-1][past], network.biases[-1][past] = 0.0, NEVER_LOGIT
    return model


# The bounds of a logarithm of a rate a second at which looks are left.
LEAVING_BOUNDS = (-12.0, 4.0)


class Stays(NamedTuple):
    """What a network makes of rows before its last layer, with a column of ones, and how often and long their looks
    were left and stayed in, by weight."""
    known: np.ndarray
    leaves: np.ndarray
    stays: np.ndarray


def find_stays(model, features, rows, batch=8192):
    known = np.ones((len(rows), model.network.weights[-1].shape[1] + 1), np.float32)
    for start in range(0, len(rows), batch):
        part = slice(start, start + batch)
        inputs = model.standardize(network_inputs(features[part], rows[part]))
        known[part, :-1] = model.network.forward(inputs)[-2]
    return Stays(known, rows['leaves'].astype(np.float64), rows['stays'].astype(np.float64))


def fit_leaving(model, groups, steps=12, batch=65536):
    """Learns again when a look is left, by the last layer's weights of it; where the next look goes and how fast stay
    as they are. groups holds a list of Stays for each kind of people, which all count alike. What is learned at the
    looks' own views leaves at ASTRAY_RATE wherever the look is not the person's, and by it bots that stood left a look
    nearly twice as often as people do. Returns the mean losses before and after."""
    shares = [1.0 / sum(part.leaves.sum() for part in parts) / len(groups) for parts in groups]
    pieces = [(part.known[start:start + batch], share * part.leaves[start:start + batch],
               share * part.stays[start:start + batch])
              for parts, share in zip(groups, shares) for part in parts for start in range(0, len(part.leaves), batch)]

    def loss(weights):
        total = 0.0
        for known, leaves, stays in pieces:
            log_rate = np.clip(known @ weights, *LEAVING_BOUNDS)
            total += (np.exp(log_rate) * stays - leaves * log_rate).sum()
        return total

    weights = np.append(model.network.weights[-1][-1], model.network.biases[-1][-1]).astype(np.float64)
    before = now = loss(weights)
    for _ in range(steps):
        # So little on the diagonal that it only keeps the equations solvable.
        slope, curve = np.zeros(len(weights)), 1e-6 * np.eye(len(weights))
        for known, leaves, stays in pieces:
            expected = np.exp(np.clip(known @ weights, *LEAVING_BOUNDS)) * stays
            slope += known.T @ (expected - leaves)
            curve += (known * np.sqrt(expected).astype(np.float32)[:, None]).T @ (
                known * np.sqrt(expected).astype(np.float32)[:, None])
        way, share = np.linalg.solve(curve, slope), 1.0
        while share > 1e-3 and loss(weights - share * way) >= now:
            share *= 0.5
        if share <= 1e-3:
            break
        weights = weights - share * way
        now = loss(weights)
    model.network.weights[-1][-1], model.network.biases[-1][-1] = weights[:-1], weights[-1]
    return before, now


def sigmoid(logits):
    return 1.0 / (1.0 + np.exp(-np.asarray(logits, np.float64)))


class ChanceTraining(NamedTuple):
    hidden: int = 64
    epochs: int = 8
    batch: int = 512
    learning_rate: float = 1e-3
    dropout: float = 0.1


def fit_chance(standardize, layers, groups, rng, training=ChanceTraining()):
    """A network of so many layers that tells from inputs standardized so the chance that an enemy comes into sight
    within EXPECT_SECONDS, as a logit. groups are pairs of chance_rows(), which all count alike."""
    inputs = np.concatenate([standardize(network_inputs(*group)) for group in groups])
    comes = np.concatenate([rows['leaves'] for _, rows in groups])
    weights = np.concatenate([np.full(len(rows), len(inputs) / len(groups) / len(rows), np.float32)
                              for _, rows in groups])
    network = bt.Network([inputs.shape[1], *[training.hidden] * (layers - 1), 1], rng)
    optimizer = rl.Adam(network.parameters(), training.learning_rate)
    batches = max(1, len(inputs) // training.batch)
    steps, step, warm_up = training.epochs * batches, 0, 200
    for _ in range(training.epochs):
        for chosen in np.array_split(rng.permutation(len(inputs)), batches):
            step += 1
            cooling = 0.5 * (1.0 + np.cos(np.pi * step / steps)) + 0.02
            optimizer.rate = training.learning_rate * min(1.0, step / warm_up) * cooling
            kept = rng.random((len(chosen), inputs.shape[1]), np.float32) >= training.dropout
            activations = network.forward(inputs[chosen] * kept)
            off = (sigmoid(activations[-1][:, 0]) - comes[chosen]) * weights[chosen] / len(chosen)
            optimizer.update(network.backward(activations, off[:, None].astype(np.float32)), 1.0)
    return network


def say_chance(network, chance):
    """The network with another of as many layers beside it, which gives its last output; all others stay as they
    are."""
    joined = bt.Network([], None)
    last = len(network.weights) - 1
    for layer, parts in enumerate(zip(network.weights, chance.weights)):
        own, added = parts
        # Both are told the same, then each goes on from its own.
        columns = own.shape[1] + (added.shape[1] if layer else 0)
        rows = len(own) + (len(added) if layer < last else 0)
        weights = np.zeros((rows, columns), np.float32)
        weights[:len(own), :own.shape[1]] = own
        bias = np.zeros(rows, np.float32)
        bias[:len(own)] = network.biases[layer]
        weights[-len(added):] = 0.0
        weights[-len(added):, -added.shape[1]:] = added
        bias[-len(added):] = chance.biases[layer]
        joined.weights.append(weights)
        joined.biases.append(bias)
    return joined


# Shares of quiet decisions read to learn that chance: professionals, public players and bots.
CHANCE_SHARES = (0.05, 0.1, 0.05)


def learn_chance(expecter, professionals, public, bots, rng, log=print):
    """Teaches the network of expected enemies how likely one comes into sight at all. It learned where from the last
    seconds before first sights alone, so of the time before a round it says something but knows nothing. Its other
    outputs stay as they are."""
    groups = [chance_rows(files, share, rng)
              for files, share in zip((professionals, public, bots), CHANCE_SHARES) if files]
    chance = fit_chance(expecter.standardize, len(expecter.network.weights), groups, rng)
    expecter.network = say_chance(expecter.network, chance)
    log(f'{sum(len(rows) for _, rows in groups)} decisions with no enemy in sight learned')


# The logit of what a network must not say.
NEVER_LOGIT = -30.0


class Joined:
    """Arrays read as one, without the copy that joining them takes."""

    def __init__(self, parts):
        self.parts = parts
        self.ends = np.cumsum([len(part) for part in parts])

    def __getitem__(self, index):
        owners = np.searchsorted(self.ends, index, side='right')
        taken = np.empty((len(index), *self.parts[0].shape[1:]), self.parts[0].dtype)
        for owner in np.unique(owners):
            mine = owners == owner
            part = self.parts[owner]
            taken[mine] = part[index[mine] - (self.ends[owner] - len(part))]
        return taken


def balanced(groups):
    """Groups of (features, rows, weight) as one, every group's leaves counting by its weight, the mean row near 1."""
    scaled = []
    for _, rows, weight in groups:
        rows = rows.copy()
        share = weight / max(float(rows['leaves'].sum()), 1e-9)
        for name in WEIGHTS:
            rows[name] *= share
        scaled.append(rows)
    rows = np.concatenate(scaled)
    # About the share of leaves among the rows read, so that learning is as fast for any mix of groups.
    level = 0.3 * len(rows) / sum(weight for _, _, weight in groups)
    for name in WEIGHTS:
        rows[name] *= level
    return Joined([features for features, _, _ in groups]), rows


def evaluate(model, features, rows, batch=8192):
    """Mean losses, and their spread over the recordings."""
    collected = {name: [] for name in ('yaw', 'where', 'fast', 'leave')}
    files = {name: [] for name in collected}
    leaves = []
    for start in range(0, len(rows), batch):
        part = rows[start:start + batch]
        _, losses = look_losses(model.outputs(features[start:start + batch], part), part, model.law)
        for name in collected:
            collected[name].append(losses[name])
            files[name].append(part['file'] if name == 'leave' else part['file'][losses['going']])
        leaves.append(part['leaves'])
    result = {}
    rng = np.random.default_rng(0)
    for name in collected:
        values, owners = np.concatenate(collected[name]), np.concatenate(files[name])
        # Staying and leaving is counted for each look, not each decision.
        counts = np.concatenate(leaves) if name == 'leave' else np.ones(len(values))
        size = owners.max() + 1
        sums, totals = np.bincount(owners, values, size), np.bincount(owners, counts, size)
        draws = rng.integers(0, size, (400, size))
        result[name] = (sums.sum() / totals.sum(), (sums[draws].sum(axis=1) / totals[draws].sum(axis=1)).std())
    return result


class Tracks:
    """Quiet ways people went, side by side: up to an enemy coming into sight, or a piece of the time between."""
    LONGEST, SHORTEST_SECONDS = 460, 4.0
    # On a server a bot has no look until this long after it saw an enemy.
    PAUSE_SECONDS = 1.5

    def __init__(self, files, limit, rng, rows=None):
        found = []
        for number, file in enumerate(files):
            for stretch in read_stretches(file, rows):
                changes = np.flatnonzero(np.diff(np.concatenate([[1], stretch.in_sight, [1]]).astype(int)))
                for start, end in zip(changes[::2], changes[1::2]):
                    sight = end < len(stretch.times)
                    if start > 0:
                        start = np.searchsorted(stretch.times, stretch.times[start - 1] + self.PAUSE_SECONDS)
                        if start >= end:
                            continue
                    if stretch.times[end - 1] - stretch.times[start] < self.SHORTEST_SECONDS:
                        continue
                    if not sight and end - start > self.LONGEST:
                        end = start + self.LONGEST + int(rng.integers(0, end - start - self.LONGEST + 1))
                    found.append((sight, self._cut(stretch, max(start, end - self.LONGEST), end, sight, number)))
        order = rng.permutation(len(found))
        kept = [found[index][1] for index in order if found[index][0]][:limit]
        kept += [found[index][1] for index in order if not found[index][0]][:limit]
        if not kept:
            raise SystemExit('No quiet ways long enough in these recordings')
        self.count = len(kept)
        self.lengths = np.array([len(track['times']) for track in kept])
        self.length = self.lengths.max()
        for name in kept[0]:
            values = [track[name] for track in kept]
            if name in ('times', 'yaw', 'pitch', 'features', 'yaws', 'pitches', 'distances', 'present', 'next'):
                values = [np.concatenate([value, np.repeat(value[-1:], self.length - len(value), axis=0)])
                          for value in values]
            setattr(self, name, np.array(values))
        self.gaps = np.append(np.diff(self.times, axis=1), np.zeros((self.count, 1)), axis=1)
        self.gaps[self.gaps <= 0.0] = bt.DECISION_SECONDS

    def _cut(self, stretch, start, end, sight, number):
        span = slice(start, end)
        features, yaw, pitch = stretch.samples['features'][span], stretch.yaw[span], stretch.pitch[span]
        yaws, pitches, distances, present = find_candidates(features, yaw, pitch)
        looks, times = stretch.looks, stretch.times
        order = max([k for k, look in enumerate(looks) if look.arrive <= start], default=-1)
        past = [looks[order - back] if order >= back else None for back in range(3)]
        directions = np.array([[look.yaw, look.pitch] if look else [np.nan, np.nan] for look in past])
        # What the person looks at, or turns to.
        next_look = np.stack([yaw, pitch], axis=1)
        if looks:
            index = np.searchsorted([look.leave for look in looks], np.arange(start, end), side='right')
            next_look = np.array([[look.yaw, look.pitch] for look in looks])[np.minimum(index, len(looks) - 1)]
        first_angle = np.nan
        if sight:
            features_then = stretch.samples['features'][end].astype(np.float64)
            slots = SLOTS[:ENEMIES][features_then[SLOTS[:ENEMIES] + 1] > 0.0]
            slot = slots[np.abs(features_then[slots + 8]).argmin()]
            first_angle = stretch.yaw[end] + features_then[slot + 8] * YAW_DEGREES
        return {'times': times[span], 'yaw': yaw, 'pitch': pitch, 'features': features, 'yaws': yaws,
                'pitches': pitches, 'distances': distances, 'present': present, 'next': next_look,
                'past': directions, 'age': max(times[start] - times[past[0].arrive], 0.0) if past[0] else 0.0,
                'past_lengths': np.array([look_length(look, times) if look else 0.0 for look in past[1:]]),
                'first': first_angle, 'file': number}


# A height window that takes in every height.
ANY_HEIGHT = 1000.0


class Settings(NamedTuple):
    """How drawn looks are used; a file holds all but expect_leaving. Chosen in replays on bots' ways: anything near
    these did as well there."""
    temperature: float = 0.7
    # The part of NEAR_DEGREES, ABOUT_DEGREES and NEAR_PITCH_DEGREES by which a drawn look misses the place it goes to.
    spread: float = 0.5
    # How much the chance that an enemy comes into sight there weighs in where to look, and in how long.
    expect: float = 3.0
    expect_leaving: float = 1.0
    # In where to look, that chance is the one within so many degrees to either side, and up and down.
    near_yaw: float = 5.0
    # At any height: with 10 degrees up and down the draws nearest an enemy's height won, and bots looked as good as
    # never at the floor or up stairs. In games first sights came no farther off without.
    near_pitch: float = ANY_HEIGHT
    # How much sooner, a second, a look is left for a place where an enemy is certain rather than out of the question.
    pull: float = 12.0
    draws: int = 32
    # The chance that an enemy comes into sight at all within EXPECT_SECONDS from which on the second network counts in
    # full; below it, in proportion. 0: always in full, as with files before version 4 and before learn_chance().
    sure: float = 0.0


# What files that learned the chance get. In a round enemies are likelier than this nine times in ten, before one hardly
# ever. With 0.03 and more the median first sight was 0.4 degrees farther off on bots' ways.
SURE = 0.01


# What files of version 1 were used with.
FIRST_SETTINGS = Settings(spread=1.0, expect=1.0, near_yaw=10.0, near_pitch=ANY_HEIGHT, pull=0.0, draws=8)
FILE_SETTINGS = ('temperature', 'spread', 'expect', 'near_yaw', 'near_pitch', 'pull', 'draws', 'sure')
# Files of versions 2 and 3 end with the draws.
OLD_FILE_SETTINGS = FILE_SETTINGS[:-1]
# Those that a replay can be given.
REPLAY_SETTINGS = tuple(name for name in FILE_SETTINGS if name != 'draws')
SURE_VERSION = 4


def draw_classes(logits, rng):
    sums = np.cumsum(np.exp(logits - logits.max(axis=1, keepdims=True)), axis=1)
    return (rng.random((len(logits), 1)) * sums[:, -1:] > sums).sum(axis=1).clip(0, logits.shape[1] - 1)


def draw_direction(where, heights, rows, rng, part=1.0):
    """A direction from the view, a height, and the candidate it goes to or -1, missing it by a part of the usual."""
    count = len(rows)
    index = np.arange(count)
    component = draw_classes(np.where(usable_components(rows), where, -1e9), rng)
    kind, candidate = np.divmod(np.maximum(component - YAW_BINS, 0), CANDIDATE_COUNT)
    to_candidate = component >= YAW_BINS
    spread = np.where(kind == KINDS - 1, ABOUT_DEGREES, NEAR_DEGREES) * part
    yaw = np.where(to_candidate, rows['yaws'][index, candidate] + rng.standard_normal(count) * spread,
                   -180.0 + (component + rng.random(count)) * YAW_BIN)
    pitch_bin = draw_classes(heights, rng)
    pitch = PITCH_EDGES[pitch_bin] + np.diff(PITCH_EDGES)[pitch_bin] * rng.random(count)
    pitch = np.where(pitch_bin == 0, -STEEPEST_LOOK, np.where(pitch_bin == PITCH_BINS - 1, STEEPEST_LOOK, pitch))
    pitch = np.where(to_candidate & (kind == 0),
                     rows['pitches'][index, candidate] + rng.standard_normal(count) * NEAR_PITCH_DEGREES * part,
                     pitch)
    return wrap(yaw), np.clip(pitch, -80.0, 80.0), np.where(to_candidate, candidate, -1)


def progress(share):
    """The part of a turn done after a share of its time: people's hands start and stop smoothly."""
    share = np.clip(share, 0.0, 1.0)
    return share ** 3 * (10.0 - 15.0 * share + 6.0 * share ** 2)


SIGHT_MIDDLES = -180.0 + sights.BIN_DEGREES * (np.arange(sights.BINS) + 0.5)


def sights_near(shares, side, half):
    """The part of shares, by bins of directions from the view, within so many degrees of a direction."""
    inside = 0.5 * sights.BIN_DEGREES + half - np.abs(wrap(side[:, None] - SIGHT_MIDDLES))
    return (shares * np.clip(inside, 0.0, min(sights.BIN_DEGREES, 2.0 * half))).sum(axis=1) / sights.BIN_DEGREES


class SightUse(NamedTuple):
    """How looks are drawn on a map whose sights are known; chosen in replays on bots' ways. Without patience and reach
    the view goes back and forth between places that are about as likely."""
    # The part of the draws that go where an enemy is expected rather than where people look.
    share: float = 0.5
    # The seconds of a look after which most of the pull of another place has set in.
    patience: float = 0.8
    # A place so many degrees from the view counts for less by e, as it takes a turn to get there; 0 for no less.
    reach: float = 140.0
    # Instead of the Settings of these names, which hold on other maps.
    expect: float = 5.0
    pull: float = 48.0
    draws: int = 64

    def reached(self, side):
        """How much places in these directions from the view count next to one straight ahead."""
        return np.exp(-np.abs(side) / self.reach) if self.reach else np.ones_like(side)


class Watch(NamedTuple):
    """The network that says where an enemy will come into sight, told what is known of the map."""
    network: bt.Network
    standardize: bt.Standardizer
    # The SightMap of each map it can be used on.
    maps: list
    use: SightUse = SightUse()

    def shares(self, inputs, known, yaw):
        """The chance of each direction from views that know this, by the inputs of the other networks."""
        told = np.concatenate([inputs, sights.turn_rings(known.rings, yaw)], axis=1)
        return softmax(self.network.forward(self.standardize(told))[-1].astype(np.float64))


class Looks:
    """The looks of many tracks, each going on until it is left. target is the end of each: a direction and a height."""
    ARRIVED_DEGREES, LATEST_SECONDS = 4.0, 0.6
    EXPECT_DEGREES, LEAST_ELSEWHERE = 10.0, 0.2
    FOLLOW_DEGREES = 8.0

    def __init__(self, tracks, looker, expecter, settings, public, rng, watch=None):
        """With a Watch the tracks need sights: a sights.Known of (tracks, decisions)."""
        self.watch = watch
        if watch is not None:
            settings = settings._replace(expect=watch.use.expect, pull=watch.use.pull, draws=watch.use.draws)
        self.tracks, self.looker, self.expecter = tracks, looker, expecter
        self.settings, self.public, self.rng = settings, public, rng
        count = tracks.count
        view = np.stack([tracks.yaw[:, 0], tracks.pitch[:, 0]], axis=1)
        now = tracks.past[:, 0]
        near = np.abs(np.nan_to_num(now, nan=1e9) - view).max(axis=1) < LOOK_DEGREES
        self.target = np.where(near[:, None], now, view)
        self.past, self.lengths = tracks.past[:, 1:].copy(), tracks.past_lengths.copy()
        self.age = tracks.age.astype(np.float64).copy()
        self.start, self.elapsed, self.duration = view.copy(), np.full(count, 9.0), np.full(count, 0.1)
        self.followed, self.last_direction = np.full(count, -1), np.zeros(count)

    def rows(self, step, yaw, pitch):
        tracks = self.tracks
        rows = np.zeros(tracks.count, ROW)
        rows['age'], rows['gap'], rows['lengths'] = self.age, tracks.gaps[:, step], self.lengths
        rows['view_pitch'], rows['public'] = pitch, self.public
        for name in ('pitches', 'distances', 'present'):
            rows[name] = getattr(tracks, name)[:, step]
        directions = tracks.yaws[:, step].copy()
        directions[:, LAST:LAST + 2] = np.nan_to_num(self.past[:, :, 0])
        rows['yaws'] = wrap(directions - yaw[:, None])
        rows['pitches'][:, LAST:LAST + 2] = np.nan_to_num(self.past[:, :, 1])
        rows['present'][:, LAST:LAST + 2] = ~np.isnan(self.past[:, :, 0])
        return rows

    def follow(self, step):
        """A place that is looked at moves as one walks."""
        index = np.arange(self.tracks.count)
        there = (self.followed >= 0) & self.tracks.present[index, step, self.followed]
        direction = self.tracks.yaws[index, step, self.followed]
        moved = wrap(direction - self.last_direction)
        there &= np.abs(moved) < self.FOLLOW_DEGREES
        self.target[there, 0] += moved[there]
        self.last_direction = np.where(there, direction, self.last_direction)

    def advance(self, step, features, rows, yaw, pitch):
        """Lets looks end and begin, and returns where the view should be at the next decision."""
        settings, rng, gap = self.settings, self.rng, self.tracks.gaps[:, step]
        self.follow(step)
        where, heights, speeds, leave = split_outputs(self.looker.outputs(features, rows).astype(np.float64))
        rate = np.exp(np.clip(leave[:, 0], *LEAVING_BOUNDS))
        expected = expected_heights = None
        counts = np.ones(len(rows))
        if self.expecter is not None and (settings.expect or settings.expect_leaving):
            outputs = self.expecter.outputs(features, rows)
            expected, expected_heights = component_shares(outputs, rows), softmax(split_outputs(outputs)[1])
            if settings.sure:
                counts = np.minimum(sigmoid(outputs[:, -1]) / settings.sure, 1.0)
            here = (expected * mass_around(rows, np.zeros(len(rows)), self.EXPECT_DEGREES)).sum(axis=1)
            sighted = None
            if self.watch is not None:
                known = sights.Known(*(value[:, step] for value in self.tracks.sights))
                sighted = self.watch.shares(network_inputs(features, rows), known, yaw)
                here = sights_near(sighted, np.zeros(len(rows)), self.EXPECT_DEGREES)
            elsewhere = np.maximum(self.LEAST_ELSEWHERE, 1.0 - here) / (1.0 - self.LEAST_ELSEWHERE)
            rate = rate * np.clip(elsewhere ** settings.expect_leaving, 0.1, 3.0) ** counts
            if settings.pull:
                rate += settings.pull * counts * (self._better_elsewhere(rows, expected) if sighted is None
                                                  else self._drawn_elsewhere(sighted, here))
        off = np.hypot(wrap(self.target[:, 0] - yaw), self.target[:, 1] - pitch)
        ready = (self.elapsed >= self.duration) & ((off < self.ARRIVED_DEGREES)
                                                   | (self.elapsed > self.duration + self.LATEST_SECONDS))
        going = np.flatnonzero(ready & (rng.random(len(rows)) < -np.expm1(-rate * gap)))
        if len(going):
            self._go(going, step, rows[going], where[going] / settings.temperature, heights[going], speeds[going],
                     None if expected is None else (expected[going], expected_heights[going], counts[going]), yaw,
                     pitch, None if expected is None or sighted is None
                     else (sighted[going], sights.Known(*(value[going] for value in known))))
        done = progress((self.elapsed + gap) / self.duration)[:, None]
        wanted = self.start + (self.target - self.start) * done
        self.elapsed += gap
        self.age = np.where(self.elapsed > self.duration, self.age + gap, 0.0)
        return wanted

    def _better_elsewhere(self, rows, expected):
        """How much likelier than where the view is an enemy comes into sight at the likeliest of the threat places,
        the enemies out of sight and the middle of the likeliest bin."""
        def near(side):
            return (expected * mass_around(rows, side, self.EXPECT_DEGREES)).sum(axis=1)
        here = near(np.zeros(len(rows)))
        best = np.maximum(here, near(-180.0 + YAW_BIN * (expected[:, :YAW_BINS].argmax(axis=1) + 0.5)))
        for candidate in range(WAY):
            there = np.where(rows['present'][:, candidate], near(rows['yaws'][:, candidate].astype(np.float64)), 0.0)
            best = np.maximum(best, there)
        return best - here

    def _drawn_elsewhere(self, sighted, here):
        """The same by sights, at the middle of any bin, as far as the Watch lets it draw a look that has lasted so
        long."""
        use = self.watch.use
        near = [sights_near(sighted, np.full(len(here), middle), self.EXPECT_DEGREES) * use.reached(middle)
                for middle in SIGHT_MIDDLES]
        better = np.maximum(np.max(near, axis=0) - here, 0.0)
        return better * -np.expm1(-self.age / use.patience) if use.patience else better

    def _draw(self, rows, where, heights, yaw, sighted, counts):
        """A drawn look; with sights a share of them go where those expect an enemy, at the height of enemies there, and
        less than that where an enemy hardly comes."""
        side, height, candidate = draw_direction(where, heights, rows, self.rng, self.settings.spread)
        if sighted is None:
            return side, height, candidate
        shares, known = sighted
        goes = self.rng.random(len(rows)) < self.watch.use.share * counts
        sums = np.cumsum(shares, axis=1)
        chosen = (self.rng.random(len(rows))[:, None] * sums[:, -1:] > sums).sum(axis=1).clip(0, sights.BINS - 1)
        there = wrap(-180.0 + (chosen + self.rng.random(len(rows))) * sights.BIN_DEGREES)
        level = sights.pitch_at(known, wrap(yaw + there))
        return (np.where(goes, there, side), np.where(goes & ~np.isnan(level), level, height),
                np.where(goes, -1, candidate))

    def _go(self, going, step, rows, where, heights, speeds, expected, yaw, pitch, sighted=None):
        rng, settings = self.rng, self.settings
        counts = 1.0 if expected is None else expected[2]
        side, height, candidate = self._draw(rows, where, heights, yaw[going], sighted, counts)
        if expected is not None and settings.expect:
            def worth(side, height):
                around = expected[0] * mass_around(rows, side, settings.near_yaw)
                near = (around * heights_around(rows, expected[1], height, settings.near_pitch)).sum(axis=1)
                if sighted is not None:
                    # Sights say nothing of heights: the part at this one is the other network's.
                    any_height = around.sum(axis=1)
                    near = np.where(any_height > 0.0, near / np.maximum(any_height, 1e-30), 0.0)
                    near = near * sights_near(sighted[0], side, settings.near_yaw) * self.watch.use.reached(side)
                return np.maximum(near, 1e-3) ** (settings.expect * counts)
            # One of several draws, by what each is worth.
            total = worth(side, height)
            for _ in range(settings.draws - 1):
                other = self._draw(rows, where, heights, yaw[going], sighted, counts)
                value = worth(*other[:2])
                total += value
                take = rng.random(len(going)) * total < value
                side, height, candidate = (np.where(take, new, old)
                                           for new, old in zip(other, (side, height, candidate)))
        self.past[going, 1], self.past[going, 0] = self.past[going, 0], self.target[going]
        self.lengths[going, 1], self.lengths[going, 0] = (self.lengths[going, 0],
                                                         np.minimum(self.age[going], AGE_LIMIT))
        self.start[going] = np.stack([yaw[going], pitch[going]], axis=1)
        self.target[going] = np.stack([yaw[going] + side, height], axis=1)
        self.followed[going] = np.where((candidate == LAST) | (candidate == BEFORE), -1, candidate)
        self.last_direction[going] = self.tracks.yaws[going, step, candidate]
        self.elapsed[going] = self.age[going] = 0.0
        self.duration[going] = self.looker.law.seconds(draw_classes(speeds, rng),
                                                       np.hypot(side, height - pitch[going]), rng.random(len(going)))


class PersonLooks(Looks):
    """The recorded person's own looks: no looks can be better, so what a replay loses with them it loses elsewhere.
    They go on to the next as the person begins to turn there, also when that is to the enemy about to appear."""

    def advance(self, step, features, rows, yaw, pitch):
        self.target = self.tracks.next[:, step].copy()
        return self.target


# Looks left as often as the learned ones, but going to any of the 36 directions and candidates alike.
RANDOM_LOOKS = Settings(temperature=1e6, expect=0.0, expect_leaving=0.0, pull=0.0)


BIN_LOW = np.concatenate([[-3200.0], -np.array(bt.RATE_EDGES[::-1]), np.array(bt.RATE_EDGES)])
BIN_HIGH = np.concatenate([-np.array(bt.RATE_EDGES[::-1]), np.array(bt.RATE_EDGES), [3200.0]])
BIN_SLOWEST = np.minimum(np.abs(BIN_LOW), np.abs(BIN_HIGH))
ZERO_BIN = bt.RATE_ZERO_BIN


def draw_rate(logits, previous, rng):
    """As SampleRate in src/botbrain/model.cpp."""
    carry = 0.7
    index = draw_classes(logits, rng)
    low, high = BIN_LOW[index], BIN_HIGH[index]
    drawn = low + (high - low) * rng.random(len(index))
    kept = (previous >= low) & (previous < high)
    return np.where(index == ZERO_BIN, 0.0, np.where(kept, carry * previous + (1.0 - carry) * drawn, drawn))


def favour(logits, error, factor, seconds):
    """As a look of Bias in src/botbrain/model.cpp: the turns toward error that do not pass it within so many seconds
    get factor times the odds, and the chance to hold still stays. No error leaves a row alone."""
    toward = ((error[:, None] > 0.0) & (BIN_LOW >= 0.0)) | ((error[:, None] < 0.0) & (BIN_HIGH <= 0.0))
    good = toward & (BIN_SLOWEST <= np.abs(error[:, None]) / seconds[:, None])
    good[:, ZERO_BIN] = False
    weights = np.exp(logits - logits.max(axis=1, keepdims=True))
    weights[:, ZERO_BIN] = 0.0
    raised = (weights * np.where(good, factor[:, None], 1.0)).sum(axis=1)
    logits += np.where(good, np.log(factor)[:, None], 0.0)
    logits[:, ZERO_BIN] += np.log(np.maximum(raised, 1e-30) / np.maximum(weights.sum(axis=1), 1e-30))


def apply_rules(logits, features, turned_lately):
    """The rules for the view of src/botbrain/bot.cpp that the features suffice for: threat (16), lost (64) and spin
    (512). Whether an enemy can have reached a place or a teammate covers it is not in the features."""
    count = len(features)
    index = np.arange(count)
    slots = SLOTS[:ENEMIES]
    known = (features[:, slots] > 0.0).any(axis=1)
    side, height = np.zeros(count), np.zeros(count)
    factor, seconds, hold = np.ones(count), np.full(count, 0.25), np.ones(count)
    way = bearing(features[:, VELOCITY_FORWARD], features[:, VELOCITY_LEFT])
    best = np.full(count, np.inf)
    for place in range(THREAT_COUNT):
        base = THREATS + THREAT_FEATURES * place
        yaw, pitch = features[:, base + 1] * YAW_DEGREES, features[:, base + 2] * PITCH_DEGREES
        angle = np.hypot(yaw, pitch)
        behind = (features[:, SPEED] * SPEED_UNITS > 150.0) & (np.abs(wrap(yaw - way)) > 110.0)
        cost = np.where((features[:, base] >= 0.15) & ~known & ~behind & (angle <= 90.0),
                        angle - 30.0 * (features[:, base + 7] > 0.0), np.inf)
        nearer = cost < best
        best = np.minimum(best, cost)
        facing = (np.abs(yaw) < 15.0) & (np.abs(pitch) > 1.0)
        side = np.where(nearer, np.where(np.abs(yaw) > 5.0, yaw, 0.0), side)
        height = np.where(nearer, np.where((np.abs(pitch) > 5.0) | facing, pitch, 0.0), height)
        factor, hold = np.where(nearer, 4.0, factor), np.where(nearer, np.where(facing, 0.5, 1.0), hold)
    gone = (features[:, slots] > 0.0) & (features[:, slots + 1] == 0.0)
    ages = np.where(gone, features[:, slots + 3] * MEMORY_SECONDS, np.inf)
    slot, lost = slots[ages.argmin(axis=1)], ages.min(axis=1) <= 1.5
    yaw, pitch = features[index, slot + 8] * YAW_DEGREES, features[index, slot + 9] * PITCH_DEGREES
    side = np.where(lost, np.where(np.abs(yaw) > 1.0, yaw, 0.0), side)
    height = np.where(lost, np.where(np.abs(pitch) > 1.0, pitch, 0.0), height)
    factor, seconds, hold = np.where(lost, 4.0, factor), np.where(lost, 0.15, seconds), np.where(lost, 1.0, hold)
    yaw_logits, pitch_logits = logits[:, :bt.RATE_BIN_COUNT], logits[:, bt.RATE_BIN_COUNT:2 * bt.RATE_BIN_COUNT]
    favour(yaw_logits, side, factor, seconds)
    favour(pitch_logits, height, factor, seconds)
    pitch_logits[:, ZERO_BIN] += np.where(height != 0.0, np.log(hold), 0.0)
    spinning = ~known & (np.abs(turned_lately) > 150.0)
    onward = np.sign(turned_lately)[:, None] * (np.arange(bt.RATE_BIN_COUNT) - ZERO_BIN) > 0
    yaw_logits += np.where(onward & spinning[:, None], np.log(0.25), 0.0)


# A rein that grew with the miss up to a limit let only flicks to a far look go free: at 0.3 rests over 2 s were 24 % of
# resting and swings 9.6 a minute, against 31 % and 4.9 with this one (professionals; people had 30 % and 7.0).
# A turn away from the look may leave the view this far from it, where it still counts as arrived (ARRIVED_DEGREES).
REIN_NEAR_DEGREES = 4.0
# A turn toward the look may pass it by this much.
REIN_PAST_DEGREES = 3.0


def rein_in(logits, angle, goal, gap, rein):
    """Turns that go away from the look's end, or past it, by the next decision get rein times the odds. Holding still
    and turning toward it, however slowly, lose nothing. Every bin is judged by its slowest turn."""
    way = np.sign(np.arange(bt.RATE_BIN_COUNT) - ZERO_BIN)
    # The short way round: a view that strayed may be a whole turn off the person's.
    error = wrap(goal - angle)[:, None]
    turn = BIN_SLOWEST * gap[:, None]
    toward = way * np.sign(error) > 0
    away = (way != 0) & ~toward
    strays = away & (np.abs(error) + turn > REIN_NEAR_DEGREES)
    passes = toward & (turn > np.abs(error) + REIN_PAST_DEGREES)
    logits += np.where(strays | passes, np.log(rein), 0.0)


class Policy(NamedTuple):
    network: bt.Network
    standardize: bt.Standardizer
    rules: bool = True


# A look farther than this from the person's is left at this rate a second in what is learned from own views.
ASTRAY_DEGREES, ASTRAY_RATE = 8.0, 3.0


# A view farther than this from a look's end takes the shorter way there, as it is the same place again.
LONGEST_WAY = 270.0


def turning_to(looks, features, gap, yaw, pitch):
    """What a hand is told of looks that just advanced by a decision of so many seconds."""
    since = looks.elapsed - gap
    # Round the side on which the look began: told of the shorter way, a view that went half a turn past its end, or set
    # out the other way, would go on all the way round.
    side = looks.target[:, 0] - yaw
    side = np.where(np.abs(side) > LONGEST_WAY, wrap(side), side)
    way = np.stack([side, looks.target[:, 1] - pitch], axis=1)
    size = np.hypot(*(looks.target - looks.start).T)
    motion = features[:, [SPEED, VELOCITY_FORWARD, VELOCITY_LEFT]] * SPEED_UNITS
    return hands.Turning(way, since, looks.duration - since, size, motion)


def replay(tracks, rng, looks=None, policy=None, rein=1.0, collect=0.0, hand=None):
    """The views, (tracks, decisions), of a policy, of looks, or of a policy that follows looks by a rein, each living
    on its own view along the recorded ways. Without a policy a hand, if there is one, turns the view to the looks; a
    server draws its rates a decision ahead. With collect, a share of these decisions with where the person looked."""
    count = tracks.count
    yaw, pitch = tracks.yaw[:, 0].copy(), tracks.pitch[:, 0].copy()
    yaws, pitches = np.zeros((count, tracks.length)), np.zeros((count, tracks.length))
    first = tracks.features[:, 0].astype(np.float32)
    rates = [first[:, PREVIOUS_YAW] * RATE_DEGREES, first[:, PREVIOUS_PITCH] * RATE_DEGREES]
    hold = first[:, HOLD_TURN].astype(np.float64)
    sign = np.sign(np.where(np.abs(rates[0]) < bt.RATE_EDGES[0], 0.0, rates[0]))
    lately = np.zeros((count, 24))
    memory = hands.Hands(count)
    collected = []
    for step in range(tracks.length):
        yaws[:, step], pitches[:, step] = yaw, pitch
        gap = tracks.gaps[:, step]
        features = turned(tracks.features[:, step].astype(np.float32), wrap(yaw - tracks.yaw[:, step]),
                          pitch - tracks.pitch[:, step])
        if looks is not None:
            rows = looks.rows(step, yaw, pitch)
            settled = looks.elapsed >= looks.duration
            if collect:
                goals = tracks.next[:, step]
                usable = settled & (step < tracks.lengths) & (rng.random(count) < collect)
                row = rows[usable].copy()
                row['yaw'], row['pitch'] = wrap(goals[usable, 0] - yaw[usable]), goals[usable, 1]
                away = np.hypot(wrap(goals[usable, 0] - looks.target[usable, 0]),
                                goals[usable, 1] - looks.target[usable, 1])
                row['goes'] = row['leaves'] = np.where(away > ASTRAY_DEGREES, ASTRAY_RATE * gap[usable] / collect, 0.0)
                row['stays'] = gap[usable] / collect
                row['file'] = tracks.file[usable]
                collected.append((features[usable].astype(np.float16), row))
            wanted = looks.advance(step, features, rows, yaw, pitch)
        if policy is None and hand is not None:
            rates = list(hand.draw(hands.hand_inputs(memory, turning_to(looks, features, gap, yaw, pitch)), rng).T)
            memory.moved(np.stack(rates, axis=1))
        elif policy is None:
            rates = [(wanted[:, 0] - yaw) / gap, (wanted[:, 1] - pitch) / gap]
        else:
            features[:, PREVIOUS_YAW] = np.clip(rates[0] / RATE_DEGREES, -8.0, 8.0)
            features[:, PREVIOUS_PITCH] = np.clip(rates[1] / RATE_DEGREES, -8.0, 8.0)
            features[:, HOLD_TURN] = np.clip(hold, 0.0, 4.0)
            logits = policy.network.forward(policy.standardize(features))[-1].astype(np.float64)
            if policy.rules:
                apply_rules(logits, features, lately.sum(axis=1))
            views = (logits[:, :bt.RATE_BIN_COUNT], logits[:, bt.RATE_BIN_COUNT:2 * bt.RATE_BIN_COUNT])
            if looks is not None and rein < 1.0:
                # By the look's end, not by the point on the way to it that looks alone would be at.
                for view, angle, goal in zip(views, (yaw, pitch), looks.target.T):
                    rein_in(view, angle, goal, gap, rein)
            rates = [draw_rate(view, rate, rng) for view, rate in zip(views, rates)]
        new_sign = np.sign(np.where(np.abs(rates[0]) < bt.RATE_EDGES[0], 0.0, rates[0]))
        hold = np.where(new_sign == sign, hold, 0.0) + gap
        sign = new_sign
        lately = np.concatenate([lately[:, 1:], (rates[0] * gap)[:, None]], axis=1)
        yaw, pitch = yaw + rates[0] * gap, np.clip(pitch + rates[1] * gap, -89.0, 89.0)
    if not collect:
        return yaws, pitches
    return tuple(np.concatenate(part) for part in zip(*collected))


def swing_times(yaw, times, least=10.0):
    """When the view turned back after a swing of at least so many degrees."""
    turns, extreme, at, way = [], yaw[0], 0, 0.0
    for row in range(1, len(yaw)):
        if way == 0.0:
            if abs(yaw[row] - extreme) >= least:
                way, extreme, at = np.sign(yaw[row] - extreme), yaw[row], row
        elif (yaw[row] - extreme) * way > 0.0:
            extreme, at = yaw[row], row
        elif abs(yaw[row] - extreme) >= least:
            turns.append(times[at])
            way, extreme, at = -way, yaw[row], row
    return turns


# Aim twitches: so many changes of the turning direction within so many seconds, each turn of at least so many degrees.
BURST_TURNS, BURST_SECONDS, BURST_DEGREES = 5, 1.0, 1.0


def count_bursts(turns):
    """How often BURST_TURNS or more of the times at which the view turned back lie within BURST_SECONDS; a burst goes
    on as long as they do."""
    turns = np.asarray(turns, np.float64)
    if len(turns) < BURST_TURNS:
        return 0
    quick = np.flatnonzero(turns[BURST_TURNS - 1:] - turns[:1 - BURST_TURNS] <= BURST_SECONDS + 1e-6)
    # Bursts that share a turn back are one.
    return int(len(quick) > 0) + int((np.diff(quick) >= BURST_TURNS).sum())


MEASURES = ('looks a second', 'look, median s', 'look time over 2 s, %', 'resting, %', 'rests over 2 s, %',
            'back within 1 s, a min', 'swings, a min', 'twitch bursts, a min', 'turning, deg/s',
            'moving backwards, %', 'first sight, median', 'first sight within 5, %', 'first sight within 15, %',
            'first sight over 45, %', 'first sight over 90, %')


def count_tells(tracks, yaws, pitches, skip=2.0):
    """What each track's view does from skip seconds on, when it has become its own."""
    counted = []
    for number in range(tracks.count):
        times = tracks.times[number, :tracks.lengths[number]]
        begin = np.searchsorted(times, times[0] + skip)
        times = times[begin:]
        span = slice(begin, tracks.lengths[number])
        yaw, pitch = yaws[number, span], pitches[number, span]
        gaps = np.diff(times)
        resting = np.hypot(np.diff(yaw), np.diff(pitch)) / gaps < 2.0
        changes = np.flatnonzero(np.diff(np.concatenate([[0], resting, [0]]).astype(int)))
        clock = np.concatenate([[0.0], np.cumsum(gaps)])
        rests = clock[changes[1::2]] - clock[changes[::2]]
        looks = find_looks(yaw, pitch, times)
        backs = sum(np.hypot(after.yaw - before.yaw, after.pitch - before.pitch) < 10.0
                    and look_length(look, times) < 1.0 for before, look, after in zip(looks, looks[1:], looks[2:]))
        features = tracks.features[number, span].astype(np.float32)
        way = tracks.yaw[number, span] + bearing(features[:, VELOCITY_FORWARD], features[:, VELOCITY_LEFT])
        moving = (features[:, SPEED] * SPEED_UNITS > 100.0) & (features[:, ON_GROUND] > 0.0)
        backwards = moving & (np.cos(np.radians(way - yaw)) < -0.5)
        counted.append({'file': tracks.file[number], 'seconds': times[-1] - times[0], 'looks': max(len(looks) - 1, 0),
                        'lengths': [look_length(look, times) for look in looks[1:-1]], 'rest': rests.sum(),
                        'long_rest': rests[rests > 2.0].sum(), 'backs': backs,
                        'swings': int((np.diff(swing_times(yaw, times)) < 1.0).sum()),
                        'bursts': count_bursts(swing_times(yaw, times, BURST_DEGREES)),
                        'turned': np.abs(np.diff(yaw)).sum(), 'moving': moving.sum(), 'backwards': backwards.sum(),
                        'first': abs(wrap(tracks.first[number] - yaw[-1]))})
    return counted


def summarize(counted, draws=200):
    """Every measure of MEASURES and its spread over the recordings."""
    columns = {name: np.array([track[name] for track in counted], np.float64) for name in counted[0]
               if name != 'lengths'}

    def measure(chosen):
        total = {name: values[chosen].sum() for name, values in columns.items()}
        lengths = np.array([length for index in chosen for length in counted[index]['lengths']] or [np.nan])
        first = columns['first'][chosen]
        first = first[~np.isnan(first)]
        first = first if len(first) else np.array([np.nan])
        seconds = total['seconds']
        return [total['looks'] / seconds, np.median(lengths), 100.0 * lengths[lengths > 2.0].sum() / lengths.sum(),
                100.0 * total['rest'] / seconds, 100.0 * total['long_rest'] / max(total['rest'], 1e-9),
                60.0 * total['backs'] / seconds, 60.0 * total['swings'] / seconds,
                60.0 * total['bursts'] / seconds, total['turned'] / seconds,
                100.0 * total['backwards'] / max(total['moving'], 1.0), np.median(first),
                *(100.0 * np.mean(first < edge) for edge in (5.0, 15.0)),
                *(100.0 * np.mean(first > edge) for edge in (45.0, 90.0))]

    groups = [np.flatnonzero(columns['file'] == number) for number in np.unique(columns['file'])]
    rng = np.random.default_rng(0)
    drawn = [measure(np.concatenate([groups[index] for index in rng.integers(0, len(groups), len(groups))]))
             for _ in range(draws)]
    return measure(np.arange(len(counted))), np.std(drawn, axis=0)


MOST_MAPS = 256


class Intent(NamedTuple):
    looker: LookModel
    expecter: LookModel
    settings: Settings
    # How the view turns to looks and rests there; files of versions before 3 have none, and it goes by progress().
    hand: hands.HandModel = None
    # Files of versions before 4 have none, and later ones need not.
    watch: Watch = None


def write_network(stream, network, standardize):
    """Mean, scale and layers as in a .bbmodel file."""
    stream.write(standardize.mean.astype('<f4').tobytes() + standardize.scale.astype('<f4').tobytes())
    stream.write(struct.pack('<I', len(network.weights)))
    for weights, bias in zip(network.weights, network.biases):
        stream.write(struct.pack('<2I', weights.shape[1], weights.shape[0]))
        stream.write(weights.astype('<f4').tobytes() + bias.astype('<f4').tobytes())


def write_intent(path, intent):
    """Magic, version, sizes, the turn law, the FILE_SETTINGS, then the networks of looks, of expected enemies and of
    the hand's yaw and pitch rates, then the number of maps of the Watch and, if there are any, its settings, its
    network and its maps. Without a hand the file is of version 2; with one but without a Watch and with a second
    network that always counts in full it is of version 3. Both leave out what they do not hold."""
    path = Path(path)
    partial = path.with_name(path.name + '.partial')
    looker, expecter, settings, hand, watch = intent
    if (watch or settings.sure) and not hand:
        raise ValueError('looks with sights or the chance of an enemy need a hand')
    if watch and not watch.maps:
        raise ValueError('sights of no map')
    version = 2 if not hand else 4 if watch or settings.sure else 3
    names = FILE_SETTINGS if version >= SURE_VERSION else OLD_FILE_SETTINGS
    with open(partial, 'wb') as stream:
        stream.write(MAGIC + struct.pack('<8I', version, bt.FEATURE_VERSION, INPUTS, OUTPUTS, CANDIDATE_COUNT, YAW_BINS,
                                         PITCH_BINS, TURN_BINS))
        stream.write(np.concatenate([looker.law.curve, looker.law.edges]).astype('<f4').tobytes())
        stream.write(np.array([getattr(settings, name) for name in names], '<f4').tobytes())
        for model in (looker, expecter):
            write_network(stream, model.network, model.standardize)
        for network, standardize in hand.parts if hand else ():
            write_network(stream, network, standardize)
        if version > 3:
            stream.write(struct.pack('<I', len(watch.maps) if watch else 0))
        if watch:
            stream.write(struct.pack(f'<{len(watch.use)}f', *watch.use))
            write_network(stream, watch.network, watch.standardize)
            for known in watch.maps:
                sights.write_map(stream, known)
    partial.replace(path)


def read_intent(path):
    """The Intent of a file; one of version 1 holds no settings and has those it was used with."""
    data = Path(path).read_bytes()
    headers = [MAGIC + struct.pack('<8I', version, bt.FEATURE_VERSION, INPUTS, OUTPUTS, CANDIDATE_COUNT, YAW_BINS,
                                   PITCH_BINS, TURN_BINS) for version in range(1, FILE_VERSION + 1)]
    offset = len(headers[0])
    if data[:offset] not in headers:
        raise ValueError(f'{path}: not a file of looks for these features')
    version = headers.index(data[:offset]) + 1

    def take(count, kind='<f4'):
        nonlocal offset
        if offset + 4 * count > len(data):
            raise ValueError(f'{path}: truncated')
        values = np.frombuffer(data, kind, count, offset)
        offset += values.nbytes
        return values.astype(np.float32) if kind == '<f4' else [int(value) for value in values]

    def take_network(inputs, outputs):
        standardize = bt.Standardizer(take(inputs), take(inputs))
        network = bt.Network([], None)
        (layers,) = take(1, '<u4')
        if not 0 < layers <= bt.MAX_MODEL_LAYERS:
            raise ValueError(f'{path}: {layers} layers')
        for _ in range(layers):
            layer_inputs, layer_outputs = take(2, '<u4')
            if layer_inputs != inputs or not 0 < layer_outputs <= bt.MAX_MODEL_WIDTH:
                raise ValueError(f'{path}: layer sizes do not chain')
            network.weights.append(take(layer_inputs * layer_outputs).reshape(layer_outputs, layer_inputs))
            network.biases.append(take(layer_outputs))
            inputs = layer_outputs
        if inputs != outputs:
            raise ValueError(f'{path}: {inputs} outputs')
        return network, standardize

    curve = take(3).astype(np.float64)
    law = TurnLaw(curve, take(TURN_BINS - 1).astype(np.float64))
    settings = FIRST_SETTINGS
    if version > 1:
        names = FILE_SETTINGS if version >= SURE_VERSION else OLD_FILE_SETTINGS
        settings = Settings()._replace(**dict(zip(names, map(float, take(len(names))))))
        check_settings(settings, path)
        settings = settings._replace(draws=int(settings.draws))
    looker, expecter = (LookModel(*take_network(INPUTS, OUTPUTS), law) for _ in range(2))
    hand = None
    if version > 2:
        hand = hands.HandModel(take_network(hands.INPUTS, hands.BINS),
                               take_network(hands.INPUTS + hands.BINS, hands.BINS))
    watch = None
    count = take(1, '<u4')[0] if version > 3 else 0
    if count > MOST_MAPS:
        raise ValueError(f'{path}: {count} maps')
    if count:
        *use, draws = map(float, take(len(SightUse._fields)))
        use = SightUse(*use, draws=int(draws))
        if draws != use.draws:
            raise ValueError(f'{path}: a broken number of draws')
        check_sight_use(use, path)
        network = take_network(INPUTS + sights.INPUTS, sights.BINS)
        try:
            maps = [sights.read_map(take) for _ in range(count)]
        except ValueError as problem:
            raise ValueError(f'{path}: {problem}') from None
        watch = Watch(*network, maps, use)
    if offset != len(data):
        raise ValueError(f'{path}: malformed')
    return Intent(looker, expecter, settings, hand, watch)


def check_settings(settings, path):
    """Refuses what bots refuse."""
    good = (0.01 <= settings.temperature <= 100.0 and 0.0 <= settings.spread <= 10.0 and 0.0 <= settings.expect <= 10.0
            and 0.1 <= settings.near_yaw <= 180.0 and 0.1 <= settings.near_pitch <= ANY_HEIGHT
            and 0.0 <= settings.pull <= 100.0 and settings.draws in range(1, 65) and 0.0 <= settings.sure <= 1.0)
    if not good:
        raise ValueError(f'{path}: settings out of range')


def check_sight_use(use, path):
    """The same of a Watch."""
    good = (0.0 <= use.share <= 1.0 and 0.0 <= use.patience <= 10.0
            and 0.0 <= use.reach <= 10000.0 and 0.0 <= use.expect <= 10.0 and 0.0 <= use.pull <= 100.0
            and use.draws in range(1, 65))
    if not good:
        raise ValueError(f'{path}: settings of sights out of range')


def train_hand(files, seed, training=hands.HandTraining(), log=print):
    """The hand of these people's recordings."""
    stretches = (stretch for file in files for stretch in read_stretches(file))
    return hands.train_hand(stretches, np.random.default_rng(seed), training, log=log)


# Shares of the decisions at which people stayed that are read, professionals and public players; there are far more
# than looks left.
STAY_SHARES = (0.06, 0.12)


def train(professionals, public, bots, rounds, training, tracks_each, seed, log=print):
    """The network of looks and that of expected enemies. After the first training on people's own views the looks
    steer the view themselves, and learn at the views they came to where the person looked. Where enemies come into
    sight is learned from people and, as bots meet them elsewhere and know more of them, from bots' games."""
    rng = np.random.default_rng(seed)
    groups = [(files, float(style)) for style, files in enumerate((professionals, public)) if files]
    people = [(*look_rows(files, style, STAY_SHARES[int(style)], rng), 1.0) for files, style in groups]
    law = TurnLaw.fit(np.concatenate([rows for _, rows, _ in people]))
    looker = fit(*balanced(people), law, training, rng)
    log(f'{sum(int(rows["goes"].sum()) for _, rows, _ in people)} looks learned from people\'s views')
    settings = Settings(temperature=1.0, spread=1.0, expect=0.0, expect_leaving=0.0, pull=0.0)
    ways = [(Tracks(files, tracks_each, rng, rows=9000), style) for files, style in groups] if rounds else []
    own = []
    for number in range(1, rounds + 1):
        for tracks, style in ways:
            looks = Looks(tracks, looker, None, settings, style, rng)
            own.append(replay(tracks, rng, looks, collect=0.12))
        # People's own views and the bot's count alike in the end.
        looker = fit(*balanced(people + [(*part, 1.5 / number) for part in own]), law, training, rng)
        log(f'round {number}: {sum(len(rows) for _, rows in own)} decisions at own views')
    if rounds:
        losses = fit_leaving(looker, [[find_stays(looker, *part)] for *part, _ in people])
        log(f'when looks are left, by people\'s own views again: loss {losses[1]:.3f} after {losses[0]:.3f}')
    del people, own, ways
    before = [(*sight_rows(files, each, rng), weight)
              for files, each, weight in ((professionals, 6, 1.0), (public, 8, 0.5), (bots, 8, 1.5)) if files]
    # There are far fewer first sights than looks.
    expecter = fit(*balanced(before), law, training._replace(epochs=training.epochs + 1, dropout=0.15), rng, True)
    log(f'{sum(len(rows) for _, rows, _ in before)} decisions before first sights learned')
    del before
    learn_chance(expecter, professionals, public, bots, rng, log)
    return looker, expecter


# Before a first sight so many decisions are read from the last SOON_BEFORE seconds, where it matters most what the
# player's step lets it see, and so many from the rest of EXPECT_SECONDS; of people, and of bots, whose games are few.
SOON_BEFORE = 0.8
SIGHT_ROWS = ((3, 1), (8, 3))
# A map is known from so many first sights on. Told of de_dust2, de_inferno, de_nuke and de_train from so few in
# people's games, 10 draws each, the network gave the place where the next enemy came more odds than one that knows no
# map in 39 of 40 draws; from 400 sights in 33, on de_train in 3 of 10, and from 200 there in none.
LEAST_SIGHTS = 800
# Beyond this the features do not tell how far away a player is.
FARTHEST_KNOWN = 3000.0


# Why a recording says nothing of the maps in a folder.
OTHER_MAP, OTHER_CHECKSUM, OTHER_WALLS, EMPTY = ('on maps that are not in the folder', 'of another checksum',
                                                 'with walls elsewhere', 'without a decision')


@lru_cache(maxsize=None)
def walls_of(path):
    """What stops rays on a map, and its Frame."""
    return sights.angles.Sight(path, glass=True), sights.read_frame(path)


def version_of(job):
    """The name in the folder of a recording's map, None if it is not there, and why the recording says nothing of that
    version of it, None if it does. Where its checksum is not known its walls tell."""
    path, paths, checksum = job
    file = Rollout(path) if path.suffix == '.bbroll' else bt.TrainingFile(path)
    name = next((part for part in map_names(file) if part in paths), None)
    if name is None:
        return None, OTHER_MAP
    samples = rl.map_rollout(path) if isinstance(file, Rollout) else file.samples
    if not len(samples):
        return name, EMPTY
    walls, frame = walls_of(paths[name])
    if checksum is not None:
        return name, None if checksum == walls.crc else OTHER_CHECKSUM
    return name, None if sights.walls_there(samples, frame, walls) >= sights.SAME_WALLS else OTHER_WALLS


def of_these_versions(files, paths, checksums, processes, log=print):
    """Those of the recordings that are of the very maps at these paths. Says how many of each map are not, and why."""
    jobs = [(Path(path), paths, checksums.get(Path(path).stem.lower())) for path in files]
    kept, found = [], {}
    for path, (name, why) in zip(files, work(version_of, jobs, processes)):
        found.setdefault(name, []).append(why)
        if why is None:
            kept.append(path)
    elsewhere = len(found.pop(None, ()))
    for name, reasons in sorted(found.items()):
        left = ', '.join(f'{reasons.count(why)} {why}' for why in (OTHER_CHECKSUM, OTHER_WALLS, EMPTY)
                         if why in reasons)
        log(f'{name}: {reasons.count(None)} of {len(reasons)} recordings are of this version'
            + (f'; left out: {left}' if left else ''))
    if elsewhere:
        log(f'{elsewhere} recording{"s" if elsewhere > 1 else ""} left out {OTHER_MAP}')
    return kept


class SightRows(NamedTuple):
    """Decisions before first sights: features, ROWs whose yaw is where the enemy came into sight, the views' yaws in
    the world, and numbers of the recordings."""
    features: object
    rows: object
    yaw: object
    recording: object


def read_first_sights(job):
    """One recording's map, its SightRows, its sights.FirstSights but for the numbers, and the enemies then in sight:
    the team that saw them and where they stood. None if it has no first sight on one of the maps."""
    path, frames, bots, number, seed = job
    rng = np.random.default_rng((seed, number))
    file = Rollout(path) if bots else bt.TrainingFile(path)
    name = next((part for part in map_names(file) if part in frames), None)
    samples = file.samples if name else []
    if not len(samples):
        return None
    slots, near_far = SLOTS[:ENEMIES], SIGHT_ROWS[bots]
    before, chosen, after, enemies = [], [], [], []
    in_sight = (samples['features'][:, slots + 1] > 0.0).any(axis=1)
    for life in split_lives(samples):
        seen, times = in_sight[life[0]:life[-1] + 1], samples['time'][life].astype(np.float64)
        for sight in np.flatnonzero(seen[1:] & ~seen[:-1]) + 1:
            last = np.flatnonzero(seen[:sight])
            quiet = np.arange(last[-1] + 1 if len(last) else 0, sight)
            if times[sight] - times[quiet[0]] < UNSEEN_SECONDS:
                continue
            before.append(life[sight - 1])
            after.append(life[sight])
            left = times[sight] - times[quiet]
            for some, count in zip((quiet[left <= SOON_BEFORE], quiet[(left > SOON_BEFORE) & (left <= EXPECT_SECONDS)]),
                                   near_far):
                for row in rng.choice(some, min(count, len(some)), replace=False):
                    chosen.append((life[row], len(after) - 1))
    if not after:
        return None
    then = samples['features'][after].astype(np.float64)
    yaw, pitch = views(then)
    side = np.where(then[:, slots + 1] > 0.0, then[:, slots + 8] * YAW_DEGREES, np.inf)
    nearest = np.abs(side).argmin(axis=1)
    index = np.arange(len(after))
    to_yaw = yaw + side[index, nearest]
    to_pitch = pitch + then[index, slots[nearest] + 9] * PITCH_DEGREES
    team, _, eyes, _ = sights.places(then, frames[name])
    for slot in slots:
        distance = then[:, slot + 7] * DISTANCE_UNITS
        there = (then[:, slot + 1] > 0.0) & (distance < FARTHEST_KNOWN)
        across, down = np.radians(yaw + then[:, slot + 8] * YAW_DEGREES), np.radians(pitch + then[:, slot + 9]
                                                                                    * PITCH_DEGREES)
        way = np.stack([np.cos(down) * np.cos(across), np.cos(down) * np.sin(across), -np.sin(down)], axis=1)
        enemies.append(np.concatenate([team[there, None], (eyes + way * distance[:, None])[there]], axis=1))
    _, origins, _, _ = sights.places(samples['features'][before], frames[name])
    chosen = np.array(chosen).reshape(-1, 2)
    features = np.array(samples['features'][chosen[:, 0]])
    yaw, pitch = views(features)
    rows = np.zeros(len(chosen), ROW)
    directions, rows['pitches'], rows['distances'], rows['present'] = find_candidates(features, yaw, pitch)
    rows['yaws'], rows['view_pitch'] = wrap(directions - yaw[:, None]), pitch
    rows['yaw'], rows['pitch'] = wrap(to_yaw[chosen[:, 1]] - yaw), to_pitch[chosen[:, 1]]
    return (name, SightRows(features, rows, yaw, np.full(len(rows), number)), (team, origins, wrap(to_yaw)),
            np.concatenate(enemies))


def tell_rows(job):
    """What is known at some places of a map."""
    known, path, team, places = job
    return sights.Seer(known, path).tell(team, *places, directions=False).rings.astype(np.float16)


def work(function, jobs, processes):
    """What a function makes of each job, in their order."""
    if processes == 1:
        yield from map(function, jobs)
        return
    # Workers start afresh, as a fork of a process that calculated on several threads may hang.
    with get_context('spawn').Pool(processes) as pool:
        yield from pool.imap(function, jobs)


def learn_sights(people, bots, folder, checksums, recordings, least, seed, processes, log=print):
    """The SightMap of every map in the folder that people or bots met enemies on at least so many times, and the
    SightRows to learn from, people's and bots', each with its rings: told what the recordings but those of its own
    part know. The maps are learned from all recordings of their versions, the rows are of at most so many of
    people's."""
    paths = {path.stem.lower(): path for path in sorted(Path(folder).glob('*.bsp'))}
    kept = set(of_these_versions([*people, *bots], paths, checksums, processes, log))
    people, bots = ([path for path in files if path in kept] for files in (people, bots))
    frames = {name: sights.read_frame(path) for name, path in paths.items()}
    rng = np.random.default_rng(seed)
    used = set(rng.permutation(len(people))[:recordings].tolist()) | set(range(len(people), len(people) + len(bots)))
    jobs = [(path, frames, number >= len(people), number, seed) for number, path in enumerate([*people, *bots])]
    found = {}
    for number, result in enumerate(work(read_first_sights, jobs, processes)):
        if result is not None:
            name, rows, first, enemies = result
            source = int(number >= len(people))
            found.setdefault(name, []).append((number, source, rows if number in used else None, first, enemies))
    if not found:
        raise SystemExit('No enemy comes into sight in these recordings on a map of this folder')
    maps, parts = [], []
    for name, results in sorted(found.items()):
        joined = [np.concatenate([result[3][part] for result in results]) for part in range(3)]
        counts = [len(result[3][0]) for result in results]
        first = sights.FirstSights(*joined, np.repeat([result[1] for result in results], counts),
                                   np.repeat([result[0] for result in results], counts))
        if len(first.team) < least:
            log(f'{name}: left out, as {len(first.team)} first sights say too little')
            continue
        enemies = np.concatenate([result[4] for result in results])
        sources = np.repeat([result[1] for result in results], [len(result[4]) for result in results])
        known, folds = sights.learn_map(angles_crc(paths[name]), first, (enemies[:, 0], enemies[:, 1:], sources))
        maps.append(known)
        log(f'{name}: {len(first.team)} first sights, {sum(sources == 0)} enemies of people and {sum(sources)} of bots')
        for source in range(sights.SOURCES):
            rows = [result[2] for result in results if result[1] == source and result[2] is not None]
            if rows:
                rows = SightRows(*map(np.concatenate, zip(*rows)))
                parts.append((source, rows, tell_all(known, folds, paths[name], frames[name], rows, processes)))
    if not maps:
        raise SystemExit('No map of this folder with enough first sights')
    return maps, parts


def tell_all(known, folds, path, frame, rows, processes):
    """The rings of SightRows, by directions in the world."""
    team, origins, eyes, velocities = sights.places(rows.features, frame)
    rings = np.zeros((len(team), sights.INPUTS), np.float16)
    # Near each other they mostly need the same lines of sight.
    order = np.lexsort((*np.floor(origins / sights.EYE_GRID).T, team))
    at_once = 8000
    pieces = [piece for own in (order[team[order] == 0], order[team[order] == 1])
              for piece in np.array_split(own, max(1, len(own) // at_once)) if len(piece)]
    jobs = ((known, path, team[piece[0]], (origins[piece], eyes[piece], velocities[piece])) for piece in pieces)
    for piece, told in zip(pieces, work(tell_rows, jobs, processes)):
        rings[piece] = told
    for part in range(sights.FOLDS):
        for own in range(sights.TEAMS):
            here = np.flatnonzero((team == own) & (rows.recording % sights.FOLDS == part))
            rings[here, :sights.SOURCES * sights.RING] = sights.tell_directions(known.cells[own], folds[own][part],
                                                                               origins[here])
    return rings


def map_names(file):
    """What the map of a recording may be called: self-play names its files after it."""
    if isinstance(file, Rollout):
        return Path(file.path).stem.lower().split('-')
    return [file.map_name.lower()]


def sights_of_files(watch, folder, files):
    """By the path of each recording on a map that the Watch knows, of that very version: that map's Seer and Frame."""
    maps, seers, paths = {known.crc: known for known in watch.maps}, {}, {}
    for path in sorted(Path(folder).glob('*.bsp')):
        known = maps.get(angles_crc(path))
        if known is not None:
            paths[path.stem.lower()] = path
            seers[path.stem.lower()] = sights.Seer(known, path), sights.read_frame(path)
    found = {file.path: version_of((Path(file.path), paths, None)) for file in files}
    return {path: seers[name] for path, (name, why) in found.items() if why is None}


def tell_tracks(tracks, seers):
    """What is known along Tracks, a sights.Known of (tracks, decisions); by the number of a recording its Seer and
    Frame."""
    rows = []
    for features, number in zip(tracks.features, tracks.file):
        seer, frame = seers[number]
        team, *places = sights.places(features, frame)
        rows.append(seer.tell(int(team[0]), *places))
    return sights.Known(*(np.stack(part) for part in zip(*rows)))


def angles_crc(path):
    return sights.angles.Sight(path).crc


# How much bots' games count in what is learned next to people's.
BOTS_SHARE = 2.0


def fit_watch(parts, training, rng, log=print):
    """The network of a Watch, learned from the parts of learn_sights from any view."""
    chances = np.array([float(len(rows.rows)) for _, rows, _ in parts])
    for source, weight in enumerate((1.0, BOTS_SHARE)):
        own = np.array([part[0] == source for part in parts])
        chances[own] *= weight / max(chances[own].sum(), 1.0)
    chances /= chances.sum()

    def pick(count):
        taken = []
        for (_, rows, rings), some in zip(parts, rng.multinomial(count, chances)):
            index = rng.integers(0, len(rows.rows), some)
            features, seen = from_other_views(rows.features[index], rows.rows[index], rng)
            # from_other_views turned the view by as much as the answer moved.
            yaw = rows.yaw[index] + wrap(rows.rows['yaw'][index].astype(np.float64) - seen['yaw'])
            taken.append((np.concatenate([network_inputs(features, seen), sights.turn_rings(rings[index], yaw)],
                                         axis=1), seen['yaw'].astype(np.float64)))
        return tuple(np.concatenate(part) for part in zip(*taken))

    return sights.fit_watcher(pick, HISTORY, training, rng, log)


def print_table(columns, log=print):
    log(' ' * 28 + ''.join(f'{name:>20}' for name, _ in columns))
    for index, measure in enumerate(MEASURES):
        cells = (f'{values[index]:.2f} ± {spread[index]:.2f}' for _, (values, spread) in columns)
        log(f'{measure:<28}' + ''.join(f'{cell:>20}' for cell in cells))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    labels = commands.add_parser('labels', help='count the looks in people\'s views')
    labels.add_argument('paths', nargs='+')
    learn = commands.add_parser('train', help='learn looks from demos')
    learn.add_argument('--output', required=True)
    learn.add_argument('--professionals', nargs='+', default=[])
    learn.add_argument('--public', nargs='+', default=[])
    learn.add_argument('--bots', nargs='+', default=[], help='.bbroll files or folders: where bots met enemies')
    learn.add_argument('--recordings', type=int, default=330, help='at most so many of each (default %(default)s)')
    learn.add_argument('--rounds', type=int, default=3, help='trainings on own views (default %(default)s)')
    learn.add_argument('--tracks', type=int, default=700, help='ways replayed in a round (default %(default)s)')
    learn.add_argument('--epochs', type=int, default=Training().epochs)
    learn.add_argument('--hidden', type=int, nargs='+', default=list(Training().hidden))
    learn.add_argument('--seed', type=int, default=1)
    learn_hand = commands.add_parser('hand', help='learn the hand that turns the view, for looks learned before')
    learn_hand.add_argument('--model', required=True, help='the file of looks; its networks and settings stay')
    learn_hand.add_argument('--output', required=True)
    learn_hand.add_argument('--recordings', type=int, default=330, help='at most so many (default %(default)s)')
    learn_hand.add_argument('--near-pitch', type=float, help='instead of what the file says')
    learn_hand.add_argument('--seed', type=int, default=1)
    learn_hand.add_argument('paths', nargs='+', help='recordings of professionals')
    leaving = commands.add_parser('leaving', help='learn again when looks learned before are left')
    leaving.add_argument('--model', required=True, help='the file of looks; all the rest of it stays')
    leaving.add_argument('--output', required=True)
    leaving.add_argument('--professionals', nargs='+', default=[])
    leaving.add_argument('--public', nargs='+', default=[])
    leaving.add_argument('--recordings', type=int, default=330, help='at most so many of each (default %(default)s)')
    leaving.add_argument('--seed', type=int, default=1)
    chance = commands.add_parser('chance', help='learn how likely an enemy comes into sight, for looks learned before')
    chance.add_argument('--model', required=True, help='the file of looks; all the rest of it stays')
    chance.add_argument('--output', required=True)
    chance.add_argument('--professionals', nargs='+', default=[])
    chance.add_argument('--public', nargs='+', default=[])
    chance.add_argument('--bots', nargs='+', default=[], help='.bbroll files or folders')
    chance.add_argument('--recordings', type=int, default=200, help='at most so many of each (default %(default)s)')
    chance.add_argument('--sure', type=float, default=SURE,
                        help='the chance from which on the second network counts in full (default %(default)s)')
    chance.add_argument('--seed', type=int, default=1)
    for command in (learn, learn_hand):
        command.add_argument('--hand-steps', type=int, default=hands.HandTraining().steps,
                             help='trainings of a hand on a batch (default %(default)s)')
    watching = commands.add_parser('sights', help='learn where enemies come into sight on maps, for looks and a hand '
                                                   'learned before')
    watching.add_argument('--model', required=True, help='the file of looks; all that it holds but sights stays')
    watching.add_argument('--output', required=True)
    watching.add_argument('--maps', required=True, help='folder with the .bsp files of the maps')
    watching.add_argument('--people', nargs='+', default=[], help='.bbtrain files or folders of them')
    watching.add_argument('--bots', nargs='+', default=[], help='.bbroll files, named after the map, or folders')
    watching.add_argument('--checksums', nargs='+', default=[], help='tables with the columns sha1 and crc, such as '
                          'the split.tsv of a library, that tell the versions of the maps of recordings by their '
                          'names; of recordings that are in none their walls do')
    watching.add_argument('--least-sights', type=int, default=LEAST_SIGHTS, help='a map of fewer first sights is left '
                          'out, and bots there look as before (default %(default)s)')
    watching.add_argument('--recordings', type=int, default=1200,
                          help='people\'s recordings whose decisions the network learns from, at most; the maps learn '
                          'from all (default %(default)s)')
    watching.add_argument('--steps', type=int, default=sights.WatchTraining().steps)
    watching.add_argument('--processes', type=int, default=1)
    for name, value in SightUse()._asdict().items():
        watching.add_argument('--' + name, type=type(value), default=value, help='see SightUse (default %(default)s)')
    watching.add_argument('--seed', type=int, default=1)
    judge = commands.add_parser('evaluate', help='losses on demos that were not learned from')
    play = commands.add_parser('replay', help='let looks and a policy steer the view along recorded ways')
    for command in (judge, play):
        command.add_argument('--model', required=True)
        command.add_argument('--as-public', action='store_true', help='look like public players')
        command.add_argument('paths', nargs='+')
    play.add_argument('--policy', help='a .bbmodel file; without it the looks steer alone')
    play.add_argument('--rein', type=float, nargs='+', default=[0.3],
                      help='factors on the odds of turns away from the look or past it (default %(default)s)')
    play.add_argument('--maps', help='folder with the .bsp files: looks go by the sights that the file holds of them, '
                      'and recordings on other maps are left out; without it the file\'s sights are not used')
    play.add_argument('--tracks', type=int, default=450)
    for name in REPLAY_SETTINGS:
        play.add_argument('--' + name.replace('_', '-'), type=float, help='instead of what the file says')
    play.add_argument('--seed', type=int, default=1)
    args = parser.parse_args(argv)

    def choose(paths, rng):
        files = bt.open_files(bt.expand_paths(paths)) if paths else []
        return [files[index] for index in sorted(rng.permutation(len(files))[:args.recordings])]

    if args.command == 'hand':
        started = time.time()
        intent = read_intent(args.model)
        if args.near_pitch is not None:
            intent = intent._replace(settings=intent.settings._replace(near_pitch=args.near_pitch))
            check_settings(intent.settings, 'options')
        files = choose(args.paths, np.random.default_rng(args.seed))
        hand = train_hand(files, args.seed, hands.HandTraining(steps=args.hand_steps))
        write_intent(args.output, intent._replace(hand=hand))
        print(f'{args.output} written after {time.time() - started:.0f} s')
        return 0

    if args.command == 'sights':
        started = time.time()
        intent = read_intent(args.model)
        if intent.hand is None:
            parser.error('the file has no hand')
        use = SightUse(*(getattr(args, name) for name in SightUse._fields))
        check_sight_use(use, 'options')
        people = [path for path in bt.expand_paths(args.people) if path.suffix == '.bbtrain']
        bots = sorted(file for path in map(Path, args.bots)
                      for file in (path.glob('*.bbroll') if path.is_dir() else [path]))
        maps, parts = learn_sights(people, bots, args.maps, sights.read_checksums(args.checksums), args.recordings,
                                   args.least_sights, args.seed, args.processes)
        network, standardize = fit_watch(parts, sights.WatchTraining(steps=args.steps),
                                         np.random.default_rng(args.seed))
        write_intent(args.output, intent._replace(watch=Watch(network, standardize, maps, use)))
        print(f'{args.output} written after {time.time() - started:.0f} s')
        return 0

    if args.command == 'leaving':
        started = time.time()
        intent, rng = read_intent(args.model), np.random.default_rng(args.seed)
        chosen = [choose(paths, rng) for paths in (args.professionals, args.public)]
        if not any(chosen):
            parser.error('no recordings')
        # Some recordings at a time, as the features of all would not fit in memory.
        several = 40
        groups = [[find_stays(intent.looker, *look_rows(files[first:first + several], float(style), share, rng))
                   for first in range(0, len(files), several)]
                  for style, (files, share) in enumerate(zip(chosen, STAY_SHARES)) if files]
        before, after = fit_leaving(intent.looker, groups)
        write_intent(args.output, intent)
        print(f'when looks are left: loss {after:.3f} after {before:.3f}; {args.output} written after '
              f'{time.time() - started:.0f} s')
        return 0

    if args.command == 'chance':
        started = time.time()
        intent, rng = read_intent(args.model), np.random.default_rng(args.seed)
        if intent.settings.sure or intent.hand is None:
            parser.error('the looks need a hand, and no chance learned before')
        intent = intent._replace(settings=intent.settings._replace(sure=args.sure))
        check_settings(intent.settings, 'options')
        chosen = [choose(paths, rng) for paths in (args.professionals, args.public)]
        bots = open_recordings(args.bots)
        if not any((*chosen, bots)):
            parser.error('no recordings')
        learn_chance(intent.expecter, *chosen, bots, rng)
        write_intent(args.output, intent)
        print(f'{args.output} written after {time.time() - started:.0f} s')
        return 0

    if args.command == 'train':
        rng = np.random.default_rng(args.seed)
        chosen = [choose(paths, rng) for paths in (args.professionals, args.public)]
        if not any(chosen):
            parser.error('no recordings')
        started = time.time()
        models = train(*chosen, open_recordings(args.bots), args.rounds, Training(tuple(args.hidden), args.epochs),
                       args.tracks, args.seed)
        # Professionals' hands, as the looks are theirs unless a bot plays in the public style.
        hand = train_hand(chosen[0] or chosen[1], args.seed, hands.HandTraining(steps=args.hand_steps))
        write_intent(args.output, Intent(*models, Settings(sure=SURE), hand))
        print(f'{args.output} written after {time.time() - started:.0f} s')
        return 0

    files = open_recordings(args.paths)
    rng = np.random.default_rng(args.seed if args.command == 'replay' else 0)
    if args.command == 'labels':
        tracks = Tracks(files, sys.maxsize, rng, rows=9000)
        print_table([('recorded', summarize(count_tells(tracks, tracks.yaw, tracks.pitch)))])
        return 0
    looker, expecter, settings, hand, watch = read_intent(args.model)
    public = float(args.as_public)
    if args.command == 'evaluate':
        result = evaluate(looker, *look_rows(files, public, 0.05, rng))
        print('  '.join(f'{name} {mean:.3f} ± {spread:.3f}' for name, (mean, spread) in result.items()))
        return 0
    if any(not 0.0 < rein <= 1.0 for rein in args.rein):
        parser.error('a rein is above 0 and at most 1')
    given = {name: getattr(args, name) for name in REPLAY_SETTINGS if getattr(args, name) is not None}
    if given.get('sure') and not settings.sure:
        parser.error('the file has not learned the chance of an enemy')
    settings = settings._replace(**given)
    check_settings(settings, 'options')
    known = {}
    if args.maps:
        if watch is None:
            parser.error('the file has no sights')
        known = sights_of_files(watch, args.maps, files)
        if len(known) < len(files):
            left = len(files) - len(known)
            print(f'{left} recording{"s" if left > 1 else ""} left out, on maps or versions that the file does not '
                  'know')
        files = [file for file in files if file.path in known]
        if not files:
            parser.error('the file has no sights of the maps of these recordings')
    else:
        watch = None
    tracks = Tracks(files, args.tracks, rng)
    if watch:
        tracks.sights = tell_tracks(tracks, [known[file.path] for file in files])
    columns = [('recorded', summarize(count_tells(tracks, tracks.yaw, tracks.pitch)))]

    def add(name, **how):
        columns.append((name, summarize(count_tells(tracks, *replay(tracks, np.random.default_rng(args.seed), **how)))))

    # The person's own looks are the most that looks can give, random ones what holding any look gives.
    kinds = (('', Looks, settings), (", person's", PersonLooks, settings), (', random', Looks, RANDOM_LOOKS))

    def looks(kind, how):
        return kind(tracks, looker, expecter, how, public, np.random.default_rng(args.seed + 1),
                    watch if kind is Looks and how is settings else None)

    for name, (_, kind, how) in zip(('looks alone', "person's looks", 'random looks'), kinds):
        # When the person turned is known, but not as a hand is told of it: those looks are looked at at once.
        add(name, looks=looks(kind, how), hand=None if kind is PersonLooks else hand)
    if args.policy:
        network, standardize = bt.read_model(args.policy)
        add('policy, its rules', policy=Policy(network, standardize))
        add('policy, no rules', policy=Policy(network, standardize, rules=False))
        for rein in args.rein:
            for name, kind, how in kinds:
                add(f'rein {rein:g}{name}', policy=Policy(network, standardize, rules=False), looks=looks(kind, how),
                    rein=rein)
    print(f'{tracks.count} ways of {len(files)} recordings, {np.isfinite(tracks.first).sum()} to an enemy in sight')
    print_table(columns)
    return 0


if __name__ == '__main__':
    sys.exit(main())
