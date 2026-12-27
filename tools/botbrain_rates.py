#!/usr/bin/env python3
"""Move a bot brain policy's chances to start, stop and turn back to people's.

A policy that decides 32 times a second and draws every decision starts and
stops things more often than the people it learned from: a small error in a
chance that is asked for so often adds up. This reads from demos (.bbtrain) how
often people leave what they are doing, by situation and by how long they have
been doing it, and trains the policy for some seconds so that its mean chance in
each of those cells is theirs, in the situations the bots themselves were in
(.bbroll). What it does in people's situations is held near where it was.

    python3 tools/botbrain_rates.py table --output rates.npz --maps de_dust2 de_nuke -- demos/train
    python3 tools/botbrain_rates.py table --output rates.npz --group pros 1 demos/train --group public 1 demos/public
    python3 tools/botbrain_rates.py fit --rates rates.npz --policy in.bbmodel --output out.bbmodel \\
        --humans demos/train --ignore-offsets rollouts/
    python3 tools/botbrain_rates.py merge --rates rates.npz --view a.bbmodel --keys b.bbmodel --output out.bbmodel \\
        --humans demos/train --ignore-offsets rollouts/
    python3 tools/botbrain_rates.py show --rates rates.npz --policy in.bbmodel rollouts/

tools/botbrain_rl.py --rates does the same after each iteration of learning from
play. docs/bot-brain.md describes the cells and the limits of the method.
"""
import argparse
import hashlib
import math
from pathlib import Path
import sys
import time
from typing import NamedTuple

# The tools beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_rl as rl  # noqa: E402
import botbrain_train as bt  # noqa: E402

np = bt.np

TABLE_VERSION = 3
DECISIONS_A_SECOND = round(1.0 / bt.DECISION_SECONDS)

# Situations, the last that applies: with an enemy known the wall ahead does not count.
SITUATIONS = ('quiet', 'wall ahead', 'enemy known', 'just gone', 'in sight')
QUIET, WALL, KNOWN, GONE, SIGHT = range(len(SITUATIONS))
WALL_UNITS = 80.0
GONE_SECONDS = 2.0
# How old an enemy that a teammate calls out is to the bot at first (Observer::Observe in src/botbrain/features.cpp),
# less what half precision can take off.
CALLOUT_SECONDS = 0.5 - 0.005
# Features' units, as in src/botbrain/features.cpp.
DISTANCE_UNITS = 1024.0
MEMORY_SECONDS = 5.0
RATE_DEGREES = 360.0
AIM_YAW_DEGREES = 180.0
AIM_PITCH_DEGREES = 90.0

# How long the present state was held, in seconds; the feature stops at 4.
HOLD_EDGES = (0.1, 0.25, 0.5, 1.0, 2.0, 3.9)
HOLDS = len(HOLD_EDGES) + 1
DISTANCE_EDGES = (500.0, 900.0, 1300.0)
AIM_EDGES = (1.0, 5.0)
# Who fired less than this ago is firing on: beyond 1300 units, 1 to 5 degrees off, professionals press attack again
# 1.7 to 2 times a second but open fire 0.5 times.
AGAIN_SECONDS = 1.0
# The states of the attack key: up for longer than that, up for less, down.
FIRST, AGAIN, FIRING = range(3)
# The table's "beyond 900 units" are the distance bins from this one on.
FAR = DISTANCE_EDGES.index(900.0) + 1
STILL_RATE = bt.RATE_EDGES[0]
FAST_RATE = 110.0
# The first bin of FAST_RATE, counted from the zero bin.
FAST_BIN = bt.RATE_EDGES.index(FAST_RATE) + 1

ENEMY_SLOTS = 5
SLOT_VISIBLE, SLOT_AGE, SLOT_DISTANCE, SLOT_AIM_YAW, SLOT_AIM_PITCH, SLOT_WEAPON_UNKNOWN = 1, 3, 7, 8, 9, 18
SLOT_VELOCITY = slice(12, 15)
PREVIOUS_KNOWN, PREVIOUS_GAP, PREVIOUS_YAW, PREVIOUS_PITCH, PREVIOUS_FORWARD, PREVIOUS_SIDE = range(6)
PREVIOUS_ATTACK = 7
HOLD_FORWARD, HOLD_SIDE, HOLD_ATTACK, HOLD_TURN = 13, 14, 15, 17

# Decisions farther apart than this, or closer, tell nothing about one kept: recording broke or skipped between them.
MIN_GAP, MAX_GAP = 0.01, 0.1
# A row follows the one before it when its time says so as well as its features, to within half a decision: late in a
# long recording times are rounded to 8 ms.
TIME_ROUNDING = 0.5 * bt.DECISION_SECONDS
# Fewer rows of people's than this say nothing of a cell (one change in 300 rows is 0.1 a second), and with fewer
# of the bots' a correction would fit chance.
MIN_PEOPLE_ROWS = 300
MIN_PLAY_ROWS = 100
# What people were never seen to do gets this chance, once in five minutes, rather than none, whose odds have no
# logarithm.
MIN_CHANCE = 1e-4

# People's play is read in stretches: neighbouring decisions tell nearly the same, separate files are slow to read.
STRETCH_ROWS = 500
TABLE_RECORDINGS = 400
TABLE_ROWS = 3000
HELD_RECORDINGS = 300
HELD_ROWS = 300_000
# People have an enemy in sight in 3 or 4 decisions of a hundred. Those that hold the network are chosen from this many
# times as many, sight first as for the bots: with a fifth of a batch held, the loss of fire on held-out people then
# rose by 1.2 % rather than 1.7.
HELD_POOL = 3
PLAY_ROWS = 700_000
# Bots see an enemy in one decision of thirty, and hold forward in few of those: of 600,000 decisions drawn evenly,
# hardly 200 for each time forward was held. So these decisions are taken first, up to this share of all. The table
# and the corrections are by situation, so that does not bend them.
SIGHT_SHARE = 0.5
SHOWN_ROWS = 200_000
# Bots' decisions in a batch; people's come on top.
BATCH = 2048
MAX_NORM = 1.0
FORWARD_ROWS = 16384

# A correction is solved to within this log-odds.
SOLVED = 1e-4
MAX_SWEEPS = 60


class Channel(NamedTuple):
    """One thing decided: which outputs each class covers, whose part of the command it is (rl.GROUPS), the table's
    axes, and which axis says what is held now, with the class that keeps it."""
    part: str
    classes: tuple
    columns: tuple
    shape: tuple
    state_axis: int
    keeps: tuple


def bins(start, first, last):
    """The outputs of rate bins first to last, counted from the zero bin, of the head that starts at start."""
    return slice(start + bt.RATE_ZERO_BIN + first, start + bt.RATE_ZERO_BIN + last + 1)


LAST_BIN = bt.RATE_ZERO_BIN
CHANNELS = {
    # Turning: against the present turn, rest, on with it; from rest: right, rest, left. Left and right turns are one.
    'yaw': Channel('view', ('against', 'rest', 'with'),
                   (bins(bt.OUTPUT_YAW, -LAST_BIN, -1), bins(bt.OUTPUT_YAW, 0, 0), bins(bt.OUTPUT_YAW, 1, LAST_BIN)),
                   (len(SITUATIONS), 2, HOLDS), 1, (1, 2)),
    'pitch': Channel('view', ('fast up', 'slow up', 'rest', 'slow down', 'fast down'),
                     (bins(bt.OUTPUT_PITCH, -LAST_BIN, -FAST_BIN), bins(bt.OUTPUT_PITCH, 1 - FAST_BIN, -1),
                      bins(bt.OUTPUT_PITCH, 0, 0), bins(bt.OUTPUT_PITCH, 1, FAST_BIN - 1),
                      bins(bt.OUTPUT_PITCH, FAST_BIN, LAST_BIN)),
                     (len(SITUATIONS), 5, 2), 1, (0, 1, 2, 3, 4)),
    'forward': Channel('move', ('back', 'none', 'forward'),
                       tuple(slice(bt.OUTPUT_FORWARD + key, bt.OUTPUT_FORWARD + key + 1) for key in range(3)),
                       (len(SITUATIONS), 3, HOLDS), 1, (0, 1, 2)),
    'side': Channel('move', ('left', 'none', 'right'),
                    tuple(slice(bt.OUTPUT_SIDE + key, bt.OUTPUT_SIDE + key + 1) for key in range(3)),
                    (len(SITUATIONS), 3, HOLDS), 1, (0, 1, 2)),
    # The class without outputs stands for the button up. Only with an enemy in sight: elsewhere the library holds
    # nearly all the fire drawn.
    'fire': Channel('fire', ('hold', 'fire'), (None, slice(bt.OUTPUT_BUTTONS + rl.BUTTON_ATTACK,
                                                          bt.OUTPUT_BUTTONS + rl.BUTTON_ATTACK + 1)),
                    (3, len(DISTANCE_EDGES) + 1, len(AIM_EDGES) + 1), 0, (0, 0, 1)),
}
# The table's edges, stored with it: one made with others is refused.
EDGES = {'hold_edges': HOLD_EDGES, 'distance_edges': DISTANCE_EDGES, 'aim_edges': AIM_EDGES,
         'limits': (WALL_UNITS, GONE_SECONDS, STILL_RATE, FAST_RATE, MIN_GAP, MAX_GAP, AGAIN_SECONDS)}


def cell_count(name):
    return math.prod(CHANNELS[name].shape)


def cell_states(name):
    """For each cell of a channel, the class that keeps what is held."""
    channel = CHANNELS[name]
    state = np.unravel_index(np.arange(cell_count(name)), channel.shape)[channel.state_axis]
    return np.array(channel.keeps)[state]


class Cells(NamedTuple):
    """Where decisions stand in the table: per channel the cell, -1 for none, and which turn right, so that their
    yaw classes swap. known tells which followed another decision closely, gap how closely in seconds; how long a
    decision itself lasted is what the next one says (own_gaps)."""
    index: dict
    turns_right: object
    known: object
    gap: object
    situation: object


def find_cells(features):
    """The cells of decisions by their features."""
    previous = np.asarray(features[:, bt.PREVIOUS_ACTION_OFFSET:rl.GEOMETRY_OFFSET + 1], np.float32)
    enemies = np.asarray(features[:, rl.PLAYER_OFFSET:rl.PLAYER_OFFSET + ENEMY_SLOTS * rl.PLAYER_SLOT_FEATURES],
                         np.float32).reshape(len(features), ENEMY_SLOTS, rl.PLAYER_SLOT_FEATURES)
    present = enemies[:, :, 0] > 0.0
    visible = present & (enemies[:, :, SLOT_VISIBLE] > 0.0)
    sees = visible.any(axis=1)
    # An enemy that a teammate called out was not in sight just now. It stands still and is half a second old or more,
    # whatever the bot saw of it before; its weapon is only unknown when the bot never saw it. No demo has callouts, but
    # some enemies people saw stood still too: they count alike, so that both sides' cells hold the same.
    age = enemies[:, :, SLOT_AGE] * MEMORY_SECONDS
    still = (enemies[:, :, SLOT_VELOCITY] == 0.0).all(axis=2)
    called = (enemies[:, :, SLOT_WEAPON_UNKNOWN] > 0.0) | (still & (age >= CALLOUT_SECONDS))
    gone = (present & ~visible & (age < GONE_SECONDS) & ~called).any(axis=1)
    situation = np.where(previous[:, -1] * DISTANCE_UNITS < WALL_UNITS, WALL, QUIET)
    situation[present.any(axis=1)] = KNOWN
    situation[gone] = GONE
    situation[sees] = SIGHT

    gap = np.where(previous[:, PREVIOUS_KNOWN] > 0.0, previous[:, PREVIOUS_GAP] * bt.DECISION_SECONDS, 0.0)
    known = (gap > MIN_GAP) & (gap < MAX_GAP)
    yaw = previous[:, PREVIOUS_YAW] * RATE_DEGREES
    pitch = previous[:, PREVIOUS_PITCH] * RATE_DEGREES
    turning = (np.abs(yaw) >= STILL_RATE).astype(np.int64)
    pitch_class = 2 + np.sign(pitch).astype(np.int64) * ((np.abs(pitch) >= STILL_RATE).astype(np.int64)
                                                          + (np.abs(pitch) >= FAST_RATE))
    forward = np.sign(previous[:, PREVIOUS_FORWARD]).astype(np.int64) + 1
    side = np.sign(previous[:, PREVIOUS_SIDE]).astype(np.int64) + 1

    def held(column):
        return np.digitize(previous[:, column], HOLD_EDGES)

    # The enemy fought comes first of those in sight.
    first = enemies[np.arange(len(features)), visible.argmax(axis=1)]
    distance = np.digitize(first[:, SLOT_DISTANCE] * DISTANCE_UNITS, DISTANCE_EDGES)
    error = np.digitize(np.hypot(first[:, SLOT_AIM_YAW] * AIM_YAW_DEGREES,
                                 first[:, SLOT_AIM_PITCH] * AIM_PITCH_DEGREES), AIM_EDGES)
    firing = np.where(previous[:, PREVIOUS_ATTACK] > 0.0, FIRING,
                      np.where(previous[:, HOLD_ATTACK] < AGAIN_SECONDS, AGAIN, FIRST))
    axes = {'yaw': (situation, turning, held(HOLD_TURN)), 'pitch': (situation, pitch_class, turning),
            'forward': (situation, forward, held(HOLD_FORWARD)), 'side': (situation, side, held(HOLD_SIDE)),
            'fire': (firing, distance, error)}
    counted = {'fire': known & sees}
    index = {name: np.where(counted.get(name, known), np.ravel_multi_index(axes[name], channel.shape), -1)
             for name, channel in CHANNELS.items()}
    return Cells(index, (yaw <= -STILL_RATE), known, gap, situation)


# People's chances.

def drawn_classes(samples, turns_right):
    """The class people chose, per channel, as the table has them."""
    yaw = np.sign(samples['yaw_bin'].astype(np.int64) - bt.RATE_ZERO_BIN)
    pitch = samples['pitch_bin'].astype(np.int64) - bt.RATE_ZERO_BIN
    return {'yaw': np.where(turns_right, -yaw, yaw) + 1,
            'pitch': 2 + np.sign(pitch) * (1 + (np.abs(pitch) >= FAST_BIN)),
            'forward': samples['forward'].astype(np.int64), 'side': samples['side'].astype(np.int64),
            'fire': (samples['buttons'] >> rl.BUTTON_ATTACK & 1).astype(np.int64)}


def own_gaps(samples, cells):
    """How long each decision of a recording lasted, in seconds: the gap of the next one, 0 where the next row is not
    the decision that followed. What a row says people chose is what they did in that time, up to the next decision;
    the row's own gap is the time before it."""
    gaps = np.zeros(len(samples))
    follows = (cells.known[1:] & (samples['episode'][1:] == samples['episode'][:-1])
               & (np.abs(np.diff(samples['time'].astype(np.float64)) - cells.gap[1:]) < TIME_ROUNDING))
    gaps[:-1] = np.where(follows, cells.gap[1:], 0.0)
    return gaps


def leaving_chance(leaves, spacing):
    """The chance to leave a state within one decision of a bot's, from whether people left it by their next decision,
    which came spacing decisions of a bot later.

    Demos have a decision every 32 to 60 ms, bots every 31. The estimate is the likeliest rate L when a state is left
    within a time s with the chance 1 - exp(-L s). For rare changes that is changes over time, so the number of
    changes a second is people's however unevenly their decisions are spaced."""
    count = int(leaves.sum())
    if count == 0:
        return 0.0
    left = spacing[leaves]
    stayed = float(spacing[~leaves].sum())
    if stayed <= 0.0:
        return 1.0
    # The derivative of the likelihood falls and is convex, and this start is below its root, so Newton's steps
    # approach the root from one side.
    rate = count / float(spacing.sum())
    for _ in range(50):
        growth = np.expm1(rate * left)
        excess = float((left / growth).sum()) - stayed
        slope = -float((left * left * (growth + 1.0) / (growth * growth)).sum())
        step = -excess / slope
        rate += step
        if abs(step) < 1e-9 * rate:
            break
    return -math.expm1(-rate)


def cell_chances(name, index, chosen, spacing):
    """People's chance of every class within one decision of a bot's, by cell, NaN where there are too few rows, and
    the rows of each cell."""
    channel = CHANNELS[name]
    cells = cell_count(name)
    keeps = cell_states(name)
    chances = np.full((cells, len(channel.classes)), np.nan)
    rows = np.bincount(index[index >= 0], minlength=cells)
    order = np.argsort(index, kind='stable')[len(index) - rows.sum():]
    for cell, group in enumerate(np.split(order, np.cumsum(rows)[:-1])):
        if len(group) < MIN_PEOPLE_ROWS:
            continue
        shares = np.bincount(chosen[group], minlength=len(channel.classes)) / len(group)
        leaves = chosen[group] != keeps[cell]
        leaving = leaving_chance(leaves, spacing[group])
        # Where people go when they leave does not depend on the spacing.
        chances[cell] = shares * (leaving / max(leaves.mean(), 1e-12))
        chances[cell, keeps[cell]] = 1.0 - leaving
    return chances, rows


class Rates:
    """People's chances by channel (cells, classes), the rows behind them (groups, cells), and what was read."""

    def __init__(self, chances, rows, facts):
        self.chances = chances
        self.rows = rows
        self.facts = facts

    def save(self, path):
        arrays = {f'{name}_chance': values for name, values in self.chances.items()}
        arrays.update({f'{name}_rows': values for name, values in self.rows.items()})
        arrays.update({name: np.array(edges) for name, edges in EDGES.items()})
        partial = Path(str(path) + '.partial.npz')
        np.savez(partial, version=np.int64(TABLE_VERSION), **arrays, **self.facts)
        partial.replace(path)

    @classmethod
    def load(cls, path):
        try:
            with np.load(path) as data:
                arrays = {name: data[name] for name in data.files}
        except (EOFError, ValueError) as error:
            raise ValueError(f'{path}: not a table of rates') from error
        if 'version' not in arrays or int(arrays.pop('version')) != TABLE_VERSION:
            raise ValueError(f'{path}: not a table of rates of version {TABLE_VERSION}')
        for name, edges in EDGES.items():
            if not np.array_equal(arrays.pop(name), np.array(edges)):
                raise ValueError(f'{path}: made with other {name.replace("_", " ")}')
        chances = {name: arrays.pop(f'{name}_chance') for name in CHANNELS}
        rows = {name: arrays.pop(f'{name}_rows') for name in CHANNELS}
        for name, channel in CHANNELS.items():
            if chances[name].shape != (cell_count(name), len(channel.classes)):
                raise ValueError(f'{path}: other cells for {name}')
        return cls(chances, rows, arrays)


def open_recordings(paths, maps, count, rng):
    """Up to count recordings with samples, drawn from those of the maps (all when none are given), whose names
    recordings spell in several ways."""
    paths = bt.expand_paths(paths)
    wanted = {name.lower() for name in maps or ()}
    found = []
    for position in rng.permutation(len(paths)):
        file = bt.TrainingFile(paths[position])
        if file.count and (not wanted or file.map_name.lower() in wanted):
            found.append(file)
            if len(found) == count:
                break
    if not found:
        raise ValueError('no demo decisions on the maps asked for')
    return found


def read_stretches(file, rows, rng):
    """About rows decisions of a recording in stretches of STRETCH_ROWS that do not overlap; all of a short one."""
    blocks = max(file.count // STRETCH_ROWS, 1)
    chosen = np.sort(rng.choice(blocks, min(blocks, max(round(rows / STRETCH_ROWS), 1)), replace=False))
    shift = int(rng.integers(0, max(file.count - blocks * STRETCH_ROWS, 0) + 1))
    return np.concatenate([np.array(file.samples[shift + block * STRETCH_ROWS:shift + (block + 1) * STRETCH_ROWS])
                           for block in chosen])


def recording_number(path):
    """A number that tells one recording from another without its name, which may hold a player's."""
    return hashlib.sha256(Path(path).stem.encode()).hexdigest()[:16]


def read_group(paths, maps, recordings, rows, rng):
    """What people of one group chose: per channel cells and classes, the spacing in bots' decisions, the share of the
    time without a movement key with an enemy in sight and that of firing at one beyond 900 units, and for each
    recording its number and rows."""
    parts = {name: ([], []) for name in CHANNELS}
    spacing = []
    shares = np.zeros((2, 2))
    read = []
    for file in open_recordings(paths, maps, recordings, rng):
        samples = read_stretches(file, rows, rng)
        cells = find_cells(samples['features'])
        chosen = drawn_classes(samples, cells.turns_right)
        gaps = own_gaps(samples, cells)
        for name, (index, classes) in parts.items():
            index.append(np.where(gaps > 0.0, cells.index[name], -1).astype(np.int16))
            classes.append(chosen[name].astype(np.int8))
        spacing.append(gaps / bt.DECISION_SECONDS)
        sight = cells.known & (cells.situation == SIGHT)
        still = (chosen['forward'] == 1) & (chosen['side'] == 1)
        far = far_cells(cells.index['fire'])
        for number, (base, part) in enumerate(((sight, still), (far, chosen['fire'] == 1))):
            shares[number] += gaps[base & part].sum(), gaps[base].sum()
        read.append((recording_number(file.path), len(samples)))
    choices = {name: tuple(map(np.concatenate, lists)) for name, lists in parts.items()}
    shares = np.where(shares[:, 1] > 0.0, shares[:, 0] / np.maximum(shares[:, 1], 1e-9), np.nan)
    return choices, np.concatenate(spacing), shares, read


def far_cells(index):
    """Which decisions have an enemy in sight beyond 900 units, by their cells of fire."""
    distance = np.unravel_index(np.maximum(index, 0), CHANNELS['fire'].shape)[1]
    return (index >= 0) & (distance >= FAR)


def build_table(groups, maps, recordings, rows, seed, log=print):
    """The table of people's chances from groups of (name, weight, paths). Every group is estimated by itself and a
    cell is the weighted mean of those that have the rows for it, so that a group with more recordings, or longer in
    a situation, does not outvote another."""
    rng = np.random.default_rng(seed)
    weights = np.array([weight for _, weight, _ in groups], np.float64)
    if not np.isfinite(weights).all() or (weights <= 0.0).any():
        raise ValueError('the weights of groups must be positive')
    estimates = {name: [] for name in CHANNELS}
    counts = {name: [] for name in CHANNELS}
    facts = {'shares': [], 'spacing': [], 'recordings': [], 'recording_rows': [], 'recording_group': []}
    for number, (name, weight, paths) in enumerate(groups):
        choices, spacing, shares, read = read_group(paths, maps, recordings, rows, rng)
        for channel, (index, chosen) in choices.items():
            chances, cell_rows = cell_chances(channel, index, chosen, spacing)
            estimates[channel].append(chances)
            counts[channel].append(cell_rows)
        known = spacing[spacing > 0.0]
        facts['shares'].append(shares)
        facts['spacing'].append(known.mean() * bt.DECISION_SECONDS if len(known) else np.nan)
        facts['recordings'] += [digest for digest, _ in read]
        facts['recording_rows'] += [count for _, count in read]
        facts['recording_group'] += [number] * len(read)
        log(f'{name}: {len(spacing)} decisions of {len(read)} recordings, {1000 * facts["spacing"][-1]:.1f} ms apart, '
            f'weight {weight:g}')

    chances = {}
    for name in CHANNELS:
        stack = np.stack(estimates[name])
        share = weights[:, None] * ~np.isnan(stack[:, :, 0])
        total = share.sum(axis=0)
        mean = (np.nan_to_num(stack) * share[:, :, None]).sum(axis=0)
        chances[name] = np.where(total[:, None] > 0.0, mean / np.maximum(total, 1e-12)[:, None], np.nan)
    facts = {name: np.array(values) for name, values in facts.items()}
    facts.update(groups=np.array([name for name, _, _ in groups]), weights=weights, seed=np.int64(seed),
                 maps=np.array(sorted(name.lower() for name in maps or ()), dtype=np.str_))
    rates = Rates(chances, {name: np.stack(values) for name, values in counts.items()}, facts)
    for name, values in chances.items():
        log(f'  {name}: {int((~np.isnan(values[:, 0])).sum())} of {len(values)} cells have '
            f'{MIN_PEOPLE_ROWS} decisions or more')
    return rates


# The policy's chances.

class Play:
    """Decisions bots drew, as rows of records that may be far more: what they drew from, and which parts of the
    command were theirs."""

    def __init__(self, records, rows=None, ignore_offsets=False):
        self.records = records
        self.rows = np.arange(len(records)) if rows is None else np.asarray(rows)
        self.mask = {part: mask[self.rows] for part, mask in rl.masks(records).items()}
        self.ignore_offsets = ignore_offsets
        self.scale = (1.0 / records['temperature'][self.rows]).astype(np.float32)
        self.cells = find_all_cells(self.features, len(self))

    def __len__(self):
        return len(self.rows)

    def features(self, part):
        return self.records['features'][self.rows[part]]

    def scale_logits(self, logits, part):
        """Logits as the bots drew from them, as rl.Heads has them: with the offsets their rules added, the view's,
        keys' and walk's divided by the temperature."""
        values = logits.copy() if self.ignore_offsets else (
            logits + self.records['offsets'][self.rows[part]].astype(np.float32))
        values[:, :bt.OUTPUT_BUTTONS] *= self.scale[part][:, None]
        return values

    def values(self, logits_of):
        """What the bots drew from had logits_of(features) been their logits."""
        result = np.empty((len(self), bt.OUTPUT_COUNT), np.float32)
        for start in range(0, len(self), FORWARD_ROWS):
            part = slice(start, start + FORWARD_ROWS)
            result[part] = self.scale_logits(logits_of(self.features(part)), part)
        return result


class People:
    """People's decisions by their features, for corrections() as Play is: all of them count, no rule had a say, and
    the odds are the network's own."""

    def __init__(self, features):
        self.rows = features
        self.mask = {part: np.ones(len(features), bool) for part in rl.GROUPS}
        self.cells = find_all_cells(self.features, len(self))

    def __len__(self):
        return len(self.rows)

    def features(self, part):
        return self.rows[part]

    def values(self, logits_of):
        return np.concatenate([logits_of(self.rows[start:start + FORWARD_ROWS])
                               for start in range(0, len(self), FORWARD_ROWS)])


def find_all_cells(features_of, count):
    """The cells of count decisions, whose features features_of(slice) gives, a part at a time."""
    return join_cells([find_cells(features_of(slice(start, start + FORWARD_ROWS)))
                       for start in range(0, count, FORWARD_ROWS)])


def join_cells(parts):
    return Cells({name: np.concatenate([part.index[name] for part in parts]) for name in CHANNELS},
                 *(np.concatenate([getattr(part, field) for part in parts]) for field in Cells._fields[1:]))


def forward_with(network, standardize):
    return lambda features: network.forward(standardize(features))[-1]


def class_masses(name, values, turns_right):
    """The policy's odds of every class of a channel, up to a common factor, the largest near 1. Classes are in the
    table's order: for a view turning right, against and with swap sides."""
    channel = CHANNELS[name]
    if channel.columns[0] is None:
        value = values[:, channel.columns[1].start].astype(np.float64)
        return np.stack([rl.sigmoid(-value), rl.sigmoid(value)], axis=1)
    head = values[:, channel.columns[0].start:channel.columns[-1].stop].astype(np.float64)
    odds = np.exp(head - head.max(axis=1, keepdims=True))
    first = channel.columns[0].start
    masses = np.stack([odds[:, columns.start - first:columns.stop - first].sum(axis=1) for columns in channel.columns],
                      axis=1)
    if name == 'yaw':
        masses[turns_right] = masses[turns_right, ::-1]
    return masses


def class_chances(name, values, turns_right):
    masses = class_masses(name, values, turns_right)
    return masses / masses.sum(axis=1, keepdims=True)


def solve_correction(masses, target, keep, limit):
    """The log-odds to add to every class, that of the class keep staying 0, so that the mean chance over the rows is
    the target; none above log(limit) or below its negative.

    What is solved is the maximum of a concave function in a box, one class at a time, so when one class stops at the
    limit the others still reach the target as nearly as they can."""
    target = np.clip(target, MIN_CHANCE, None)
    target = target / target.sum()
    bound = math.log(limit)
    correction = np.zeros(len(target))
    for _ in range(MAX_SWEEPS):
        largest = 0.0
        for column in range(len(target)):
            if column == keep:
                continue
            odds = masses * np.exp(correction)
            chance = odds[:, column] / odds.sum(axis=1)
            slope = max(float((chance * (1.0 - chance)).mean()), 1e-12)
            step = float(np.clip((target[column] - chance.mean()) / slope, -1.0, 1.0))
            moved = float(np.clip(correction[column] + step, -bound, bound))
            largest = max(largest, abs(moved - correction[column]))
            correction[column] = moved
        if largest < SOLVED:
            break
    return correction


def corrections(values, play, rates, limit, log=print):
    """What to add to the values the bots drew from so that in every cell their mean chance is people's. Cells
    without people's chances or with few of the bots' own decisions get nothing."""
    result = np.zeros_like(values)
    bound = math.log(limit) - 10.0 * SOLVED
    notes = []
    for name, channel in CHANNELS.items():
        masses = class_masses(name, values, play.cells.turns_right)
        index = np.where(play.mask[channel.part], play.cells.index[name], -1)
        keeps = cell_states(name)
        corrected = limited = 0
        for cell in range(cell_count(name)):
            target = rates.chances[name][cell]
            if np.isnan(target).any():
                continue
            rows = np.flatnonzero(index == cell)
            if len(rows) < MIN_PLAY_ROWS:
                continue
            correction = solve_correction(masses[rows], target, keeps[cell], limit)
            corrected += 1
            limited += bool((np.abs(correction) >= bound).any())
            if channel.columns[0] is None:
                result[rows, channel.columns[1].start] = correction[1] - correction[0]
                continue
            swapped = play.cells.turns_right[rows] if name == 'yaw' else np.zeros(len(rows), bool)
            for number, columns in enumerate(channel.columns):
                result[rows[~swapped], columns] = correction[number]
                result[rows[swapped], columns] = correction[len(correction) - 1 - number]
        notes.append(f'{name} {corrected} ({limited})')
    log(f'cells corrected (at the limit of {limit:g}): ' + ', '.join(notes))
    return result


# The report.

class Measure(NamedTuple):
    """A line of the table: decisions in a state, by the axis that says so, and the classes whose chance counts."""
    label: str
    channel: str
    state: int
    classes: tuple


MEASURES = (
    Measure('start turning', 'yaw', 0, (0, 2)),
    Measure('turn back', 'yaw', 1, (0,)),
    Measure('let go of forward', 'forward', 2, (1,)),
    Measure('forward to back', 'forward', 2, (0,)),
    Measure('start strafing', 'side', 1, (0, 2)),
    Measure('start pitching', 'pitch', 2, (0, 1, 3, 4)),
)


def table_chances(play, rates):
    """People's chances in the cells the bots' decisions were in, NaN where the table has none."""
    result = {}
    for name in CHANNELS:
        index = play.cells.index[name]
        result[name] = np.where(index[:, None] >= 0, rates.chances[name][index], np.nan)
    return result


def summarize(chances, play, usable):
    """The table's numbers for one set of chances: MEASURES a second by situation, how often fire is opened beyond 900
    units, and what shares of the time standing and firing come to. Only decisions in cells that people have count, for
    everyone, so that the columns compare."""
    lines = np.full((len(MEASURES), len(SITUATIONS)), np.nan)
    states = {name: np.unravel_index(np.maximum(play.cells.index[name], 0), channel.shape)[channel.state_axis]
              for name, channel in CHANNELS.items()}
    for number, measure in enumerate(MEASURES):
        chance = chances[measure.channel][:, measure.classes].sum(axis=1)
        for situation in range(len(SITUATIONS)):
            rows = (usable[measure.channel] & (play.cells.situation == situation)
                    & (states[measure.channel] == measure.state))
            if rows.any():
                lines[number, situation] = chance[rows].mean() * DECISIONS_A_SECOND

    def lead_to(base, inside, chance):
        """The share of the time spent inside that these chances lead to if they last: a state entered with the
        chance a and left with the chance b holds a / (a + b) of the time."""
        if not (base & inside).any() or not (base & ~inside).any():
            return np.nan
        entered = chance[base & ~inside].mean()
        left = 1.0 - chance[base & inside].mean()
        return entered / max(entered + left, 1e-12)

    far = usable['fire'] & far_cells(play.cells.index['fire'])
    firing = states['fire'] == FIRING
    fire = chances['fire'][:, 1]
    opened = [fire[rows].mean() * DECISIONS_A_SECOND if rows.any() else np.nan
              for rows in (far & (states['fire'] == state) for state in (FIRST, AGAIN))]
    sight = usable['forward'] & usable['side'] & (play.cells.situation == SIGHT)
    still = lead_to(sight, (states['forward'] == 1) & (states['side'] == 1),
                    chances['forward'][:, 1] * chances['side'][:, 1])
    return lines, np.array([*opened, still, lead_to(far, firing, fire)])


def report(columns, play, rates, log=print):
    """Prints the table: columns is a list of (name, values of play), and people's column follows."""
    people = table_chances(play, rates)
    usable = {name: play.mask[channel.part] & ~np.isnan(people[name][:, 0]) for name, channel in CHANNELS.items()}
    results = [(name, summarize({channel: class_chances(channel, values, play.cells.turns_right)
                                 for channel in CHANNELS}, play, usable)) for name, values in columns]
    results.append(('people', summarize(people, play, usable)))

    def cell(value):
        return f'{"-" if np.isnan(value) else format(value, ".2f"):>7}'

    block = 7 * len(results)
    log(f'{"a second":18}' + ''.join(f' |{name:^{block}}' for name in SITUATIONS))
    log(' ' * 18 + (' |' + ''.join(f'{name:>7}' for name, _ in results)) * len(SITUATIONS))
    for number, measure in enumerate(MEASURES):
        log(f'{measure.label:18}' + ''.join(
            ' |' + ''.join(cell(lines[number, situation]) for _, (lines, _) in results)
            for situation in range(len(SITUATIONS))))
    shares = rates.facts['shares']
    weights = rates.facts['weights'][:, None] * ~np.isnan(shares)
    measured = np.nansum(shares * weights, axis=0) / np.maximum(weights.sum(axis=0), 1e-9)
    labels = ('open fire after a second or more, enemy in sight beyond 900 units, a second',
              'fire again within a second, the same',
              'no movement key, enemy in sight, share of the time these chances lead to',
              'firing, enemy in sight beyond 900 units, share of the time these chances lead to')
    for number, label in enumerate(labels):
        note = f' (in demos {measured[number - 2]:.2f})' if number >= 2 else ''
        log(f'{label}: ' + ', '.join(f'{name} {shares[number]:.2f}' for name, (_, shares) in results) + note)
    return dict(results)


# Training.

HEADS = tuple((start, size, part) for _, start, size, part in rl.Heads.CATEGORICAL)
FLAGS = ((bt.OUTPUT_WALK, 'move'), *((bt.OUTPUT_BUTTONS + button, part) for button, part in rl.BUTTON_GROUPS.items()),
         # The host runs the second attack button; the output is held where it was.
         (bt.OUTPUT_BUTTONS + rl.BUTTON_ATTACK2, 'buttons'))


def distance_to(values, target, mask):
    """The KL divergence from the target's distributions to those of the values, summed over the batch, and its
    gradient by the values. mask holds a weight per decision and part of the command, None for all."""
    gradient = np.zeros_like(values)
    total = 0.0
    for start, size, part in HEADS:
        columns = slice(start, start + size)
        own = rl.log_softmax(values[:, columns])
        wanted = rl.log_softmax(target[:, columns])
        chance = np.exp(wanted)
        difference = np.exp(own) - chance
        apart = (chance * (wanted - own)).sum(axis=1)
        if mask is not None:
            difference *= mask[part][:, None]
            apart = apart * mask[part]
        gradient[:, columns] = difference
        total += float(apart.sum())
    for column, part in FLAGS:
        own, wanted = values[:, column], target[:, column]
        chance = rl.sigmoid(wanted)
        difference = rl.sigmoid(own) - chance
        apart = (chance * (rl.log_sigmoid(wanted) - rl.log_sigmoid(own))
                 + (1.0 - chance) * (rl.log_sigmoid(-wanted) - rl.log_sigmoid(-own)))
        if mask is not None:
            difference = difference * mask[part]
            apart = apart * mask[part]
        gradient[:, column] = difference
        total += float(apart.sum())
    return total, gradient


class Training(NamedTuple):
    epochs: int
    rate: float
    limit: float
    held_share: float
    held_correction: float


# How much of a batch is people's and how far their decisions are corrected weigh people's chances in the bots'
# decisions against the loss on held-out people, which was to rise by at most 1 % in any part. A policy learns from
# demos what people do until their next decision, 44 ms on average, and is asked every 31 ms: held to its old odds in
# people's situations, it keeps chances too high for a bot. On four files left out, merged networks started to turn in
# quiet this often a second, where people did 3.29 times, and their loss on the forward key rose by:
#     share 0.43, not corrected   3.63, 0.4 %       share 0.2, half corrected   3.36, 1.2 %
#     share 0.2, not corrected    3.46, 0.6 %       share 0.2, all corrected    3.27, 2.1 %
#     share 0.2, a quarter        3.41, 0.9 %
# The one all corrected did not take decisions with an enemy in sight first, as the others with 0.2 did.
# At a share of 0.25 the loss of fire still rose by 1.03 %.
FIT = Training(epochs=3, rate=2e-4, limit=6.0, held_share=0.3, held_correction=0.25)
# A network that learns another's keys has farther to go.
MERGE = FIT._replace(epochs=8, rate=3e-4)


def train_toward(network, standardize, play, target, held, held_target, training, rng, log=print):
    """Trains the network to draw from target in the bots' decisions, for the parts that were the policy's, and to give
    held_target in people's, which are training.held_share of every batch."""
    held_rows = round(BATCH * training.held_share / (1.0 - training.held_share))
    steps = training.epochs * -(-len(play) // BATCH)
    optimizer = rl.Adam(network.parameters(), training.rate)
    for epoch in range(training.epochs):
        order = rng.permutation(len(play))
        apart = held_apart = 0.0
        held_seen = 0
        for start in range(0, len(order), BATCH):
            part = np.sort(order[start:start + BATCH])
            people = np.sort(rng.integers(0, len(held), held_rows))
            activations = network.forward(standardize(np.concatenate([play.features(part), held.features(people)])))
            logits = activations[-1]
            distance, gradient = distance_to(play.scale_logits(logits[:len(part)], part), target[part],
                                             {name: mask[part].astype(np.float32) for name, mask in play.mask.items()})
            gradient[:, :bt.OUTPUT_BUTTONS] *= play.scale[part][:, None]
            held_distance, held_gradient = distance_to(logits[len(part):], held_target[people], None)
            apart += distance
            held_apart += held_distance
            held_seen += len(people)
            optimizer.rate = training.rate * (1.0 - optimizer.step / steps)
            optimizer.update(network.backward(activations, np.concatenate([gradient, held_gradient]) / len(logits)),
                             MAX_NORM)
        log(f'rate epoch {epoch + 1}: KL to the odds wanted {apart / len(play):.4f}, in people\'s situations '
            f'{held_apart / max(held_seen, 1):.4f}')


def fit(network, standardize, play, rates, held, training, rng, log=print, teacher=None):
    """Moves the network's chances in the bots' decisions to people's, and shows them before and after. teacher gives
    the logits to start from and to hold in people's situations; without one they are the network's own. Those held
    are corrected as well, by the cells' means over people's decisions: a network that must stay where it was there
    stops short of people's chances in the bots' decisions, which it cannot tell from people's."""
    teacher = teacher or forward_with(network, standardize)
    before = play.values(teacher)
    held = People(held)
    held_target = held.values(teacher)
    if training.held_correction > 0.0:
        held_target += training.held_correction * corrections(held_target, held, rates, training.limit,
                                                              lambda line: log(f'people\'s situations, {line}'))
    target = corrections(before, play, rates, training.limit, log)
    target += before
    train_toward(network, standardize, play, target, held, held_target, training, rng, log)
    del target
    return report([('before', before), ('after', play.values(forward_with(network, standardize)))], play, rates, log)


def held_people(paths, maps, rng, rows=HELD_ROWS, recordings=HELD_RECORDINGS):
    """Features of people's decisions to hold the network by, those with an enemy in sight first."""
    files = open_recordings(paths, maps, recordings, rng)
    each = max(round(rows / len(files)), 1)
    parts = []
    for file in files:
        features = read_stretches(file, HELD_POOL * each, rng)['features']
        parts.append(features[choose_rows(features, each, rng)])
    return np.concatenate(parts)


def fit_records(network, standardize, records, rates, humans, maps, training, rng, log=print):
    """The fit after an iteration of learning from play, on at most PLAY_ROWS of its decisions."""
    play = Play(records, choose_rows(records['features'], PLAY_ROWS, rng))
    return fit(network, standardize, play, rates, held_people(humans, maps, rng), training, rng, log)


def choose_rows(features, count, rng):
    """At most count rows of the decisions, in order: those with an enemy in sight first, up to SIGHT_SHARE."""
    if len(features) <= count:
        return np.arange(len(features))
    visible = rl.PLAYER_OFFSET + SLOT_VISIBLE + rl.PLAYER_SLOT_FEATURES * np.arange(ENEMY_SLOTS)
    sees = np.zeros(len(features), bool)
    for column in visible:
        sees |= features[:, column] > 0
    seen, others = np.flatnonzero(sees), np.flatnonzero(~sees)
    # Where there are too few others, the rest is made up of these again.
    taken = min(len(seen), max(round(count * SIGHT_SHARE), count - len(others)))
    return np.sort(np.concatenate([rng.choice(seen, taken, replace=False),
                                   rng.choice(others, count - taken, replace=False)]))


def sample_rollouts(paths, count, rng, log=print):
    """At most count decisions, as many from each file as it has or its share."""
    paths = rl.expand_rollout_paths(paths)
    files = [file for file in map(rl.map_rollout, paths) if len(file)]
    if not files:
        raise ValueError('no rollout records')
    parts = []
    for number, file in enumerate(files):
        share = (count - sum(map(len, parts))) // (len(files) - number)
        parts.append(np.array(file[choose_rows(file['features'], share, rng)]))
    records = np.concatenate(parts)
    log(f'{len(records)} decisions of bots from {len(files)} file(s)')
    return records


def parse_groups(parser, args):
    if bool(args.inputs) == bool(args.group):
        parser.error('give demos either as a list or as --group NAME WEIGHT PATH...')
    if not args.group:
        return [('people', 1.0, args.inputs)]
    groups = []
    for name, *rest in args.group:
        try:
            weight = float(rest[0])
        except (IndexError, ValueError):
            weight = math.nan
        if len(rest) < 2 or not (0.0 < weight < math.inf):
            parser.error('--group takes a name, a positive weight and one path or more')
        groups.append((name, weight, rest[1:]))
    return groups


def add_play_arguments(parser, rows):
    parser.add_argument('rollouts', nargs='+', help='.bbroll files or directories of them')
    parser.add_argument('--rates', required=True, help='people\'s chances, written by the command table')
    parser.add_argument('--ignore-offsets', action='store_true',
                        help='judge the network alone, for rollouts recorded with rules on the odds that are now off')
    parser.add_argument('--rows', type=int, default=rows, help='decisions of bots at most')
    parser.add_argument('--seed', type=int, default=0)


def add_training_arguments(parser, defaults):
    parser.add_argument('--output', required=True, help='model file to write')
    parser.add_argument('--humans', nargs='+', required=True,
                        help='.bbtrain demos or directories of them, whose situations hold the network')
    parser.add_argument('--maps', nargs='+', help='maps whose demos count; all when not given')
    parser.add_argument('--epochs', type=int, default=defaults.epochs)
    parser.add_argument('--rate', type=float, default=defaults.rate, help='learning rate, falling to 0')
    parser.add_argument('--limit', type=float, default=defaults.limit,
                        help='factor by which the odds of a change against going on may move')
    parser.add_argument('--held-share', type=float, default=defaults.held_share,
                        help='share of every batch that is people\'s decisions')
    parser.add_argument('--held-correction', type=float, default=defaults.held_correction,
                        help='how far people\'s decisions are held to people\'s chances rather than to the odds as '
                             'they were: 0 not at all, 1 all the way')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    table = commands.add_parser('table', help='read people\'s chances from demos')
    table.add_argument('inputs', nargs='*', help='.bbtrain files or directories of them')
    table.add_argument('--output', required=True, help='.npz file to write')
    table.add_argument('--group', nargs='+', action='append', metavar='NAME WEIGHT PATH',
                       help='people who count with this weight in every cell; may be repeated')
    table.add_argument('--maps', nargs='+', help='maps whose demos count; all when not given')
    table.add_argument('--recordings', type=int, default=TABLE_RECORDINGS, help='recordings of each group at most')
    table.add_argument('--rows', type=int, default=TABLE_ROWS, help='decisions of each recording')
    table.add_argument('--seed', type=int, default=0)
    fitting = commands.add_parser('fit', help='move a policy\'s chances to people\'s')
    fitting.add_argument('--policy', required=True, help='model file to start from')
    add_play_arguments(fitting, PLAY_ROWS)
    add_training_arguments(fitting, FIT)
    merging = commands.add_parser('merge', help='one policy with the view of one and the keys of another')
    merging.add_argument('--view', required=True, help='model whose yaw and pitch count; training starts from it')
    merging.add_argument('--keys', required=True, help='model whose keys, walk and buttons count')
    add_play_arguments(merging, PLAY_ROWS)
    add_training_arguments(merging, MERGE)
    showing = commands.add_parser('show', help='only print a policy\'s chances beside people\'s')
    showing.add_argument('--policy', required=True, help='model file')
    add_play_arguments(showing, SHOWN_ROWS)
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    if args.rows < 1:
        parser.error('--rows must be positive')
    started = time.time()

    if args.command == 'table':
        if args.recordings < 1:
            parser.error('--recordings must be positive')
        rates = build_table(parse_groups(parser, args), args.maps, args.recordings, args.rows, args.seed)
        rates.save(args.output)
        print(f'wrote {args.output} ({time.time() - started:.0f} s)')
        return 0

    training = None
    if args.command != 'show':
        training = Training(args.epochs, args.rate, args.limit, args.held_share, args.held_correction)
        if training.epochs < 1 or not training.rate > 0.0 or not training.limit > 1.0 or not (
                0.0 < training.held_share < 1.0) or not 0.0 <= training.held_correction <= 1.0:
            parser.error('--epochs and --rate must be positive, --limit above 1, --held-share between 0 and 1 and '
                         '--held-correction from 0 to 1')
    rates = Rates.load(args.rates)
    network, standardize = bt.read_model(args.view if args.command == 'merge' else args.policy)
    teacher = None
    if args.command == 'merge':
        keys, keys_standardize = bt.read_model(args.keys)
        if not (np.array_equal(keys_standardize.mean, standardize.mean)
                and np.array_equal(keys_standardize.scale, standardize.scale)):
            parser.error('--view and --keys standardize their features differently: one network cannot stand for both')
        view, _ = bt.read_model(args.view)

        def teacher(features):
            inputs = standardize(features)
            logits = view.forward(inputs)[-1]
            logits[:, bt.OUTPUT_FORWARD:] = keys.forward(inputs)[-1][:, bt.OUTPUT_FORWARD:]
            return logits

    rng = np.random.default_rng(args.seed)
    play = Play(sample_rollouts(args.rollouts, args.rows, rng), ignore_offsets=args.ignore_offsets)
    if args.command == 'show':
        report([('policy', play.values(forward_with(network, standardize)))], play, rates)
        return 0
    held = held_people(args.humans, args.maps, rng)
    print(f'{len(held)} decisions of people hold it ({time.time() - started:.0f} s)')
    fit(network, standardize, play, rates, held, training, rng, teacher=teacher)
    bt.write_model(args.output, network, standardize, rl.model_reference())
    print(f'wrote {args.output} ({time.time() - started:.0f} s)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
