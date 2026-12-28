#!/usr/bin/env python3
"""Train a bot brain policy from .bbtrain files and write a .bbmodel file.

The model is a multilayer perceptron from standardized features to the logits
of every action part, the network src/botbrain/model.cpp evaluates. Training
needs only numpy. docs/bot-brain.md describes both file formats.

    python3 tools/botbrain_train.py --output policy.bbmodel train/*.bbtrain
    python3 tools/botbrain_train.py --output policy.bbmodel --validation-inputs valid/ -- train/
    python3 tools/botbrain_train.py --evaluate policy.bbmodel held_out/*.bbtrain
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import functools
import hashlib
import math
from pathlib import Path
import re
import struct
import sys
import threading
import time

try:
    import numpy as np
except ModuleNotFoundError:  # The tools test suite runs without numpy.
    np = None

# Layout constants mirrored from src/botbrain/features.h for FEATURE_VERSION.
# Files of any other feature version are refused rather than misread, and
# every file header restates the counts and the previous decision's place.
FEATURE_VERSION = 8
FEATURE_COUNT = 434
RATE_BIN_COUNT = 37
RATE_ZERO_BIN = 18
MOVE_CLASS_COUNT = 3
BUTTON_COUNT = 6
PREVIOUS_ACTION_OFFSET = 55
PREVIOUS_ACTION_FEATURES = 18
# The action encoding of src/botbrain/features.h: models trained on other
# bins or intervals would be refused when the server loads them.
DECISION_SECONDS = 1.0 / 32.0
RATE_EDGES = (2.0, 5.0, 10.0, 20.0, 35.0, 55.0, 80.0, 110.0, 150.0,
              200.0, 270.0, 360.0, 480.0, 640.0, 850.0, 1150.0, 1600.0, 2400.0)

TRAINING_MAGIC = b'BBTRAIN\0'
TRAINING_VERSION = 1
TRAINING_HEADER_BYTES = 256
TRAINING_LABEL_BYTES = 24
MODEL_MAGIC = b'BBMODEL\0'
MODEL_VERSION = 1
MODEL_HEADER_BYTES = 128
MAX_MODEL_LAYERS = 8
MAX_MODEL_WIDTH = 4096

# Output layout, as in src/botbrain/model.h.
OUTPUT_YAW = 0
OUTPUT_PITCH = OUTPUT_YAW + RATE_BIN_COUNT
OUTPUT_FORWARD = OUTPUT_PITCH + RATE_BIN_COUNT
OUTPUT_SIDE = OUTPUT_FORWARD + MOVE_CLASS_COUNT
OUTPUT_WALK = OUTPUT_SIDE + MOVE_CLASS_COUNT
OUTPUT_BUTTONS = OUTPUT_WALK + 1
OUTPUT_COUNT = OUTPUT_BUTTONS + BUTTON_COUNT

# Features that never changed in training are ignored: their weights never
# learned anything. The floor keeps rarely changing ones bounded at runtime.
CONSTANT_FEATURE_STD = 1e-6
MIN_FEATURE_STD = 0.1
# A flag, a feature that is only ever 0 or 1, is ignored as well when it is set
# in fewer training rows or recordings than this. Its weights would follow a
# few moments of one or two players while its scale is the full one: a pistol
# held in about 130 rows of two recordings got weights that raised the loss of
# another recording from 2.9 to 70, and a bot that picked it up would have acted
# at random. 1000 rows are half a minute of play.
RARE_FLAG_ROWS = 1000
RARE_FLAG_FILES = 3
# "Weapon not known" of the other players is ignored however often it is set. In
# recordings it marks a few enemies in plain sight, in some thousand rows; in
# games it marks enemies out of sight that a teammate called out, which no
# recording shows. What is learned from the one is noise for the other.
UNKNOWN_WEAPON_FLAG = re.compile(r'(enemy|mate)\d+\.weapon0')
# Fewer files than this cannot be split by file without starving one side.
MIN_FILES_FOR_FILE_SPLIT = 5
# Samples are read in contiguous blocks, and shuffled within a buffer of
# blocks drawn in random order: about 100 MB, whatever the corpus size.
BLOCK_ROWS = 4096
SHUFFLE_BLOCKS = 32
# With balanced maps, a recording is drawn at most this many times as often as
# one of the map with the most samples: a few recordings must not be learned
# by heart.
MAX_MAP_RATE = 4.0
SECONDS_PER_HOUR = 3600.0
LOSS_PARTS = ('yaw', 'pitch', 'keys', 'flags')
# numpy computes outside Python's lock, so threads can share its work. A batch is cut into BATCH_PARTS whatever their
# number, and the parts are added up in order: what is learned depends neither on THREADS nor on which part is done
# first. Another number of parts rounds differently. More of them are slower: threads queue for the lock between any two
# calls of numpy, and all share the few units of the processor that multiply matrices. For that reason 8 threads were no
# faster than 4 on an 18-core M-series machine, and took a sixth more of its time.
THREADS = 4
BATCH_PARTS = 4
WORKER_NAME = 'botbrain-worker'


@functools.cache
def workers(threads):
    return ThreadPoolExecutor(threads, thread_name_prefix=WORKER_NAME)


def spread(work, items):
    """work of every item, in their order, done by THREADS threads. What work itself spreads, its thread does alone:
    waiting for others that wait as well, it would never end."""
    alone = THREADS == 1 or threading.current_thread().name.startswith(WORKER_NAME)
    return list(map(work, items) if alone else workers(THREADS).map(work, items))


def add_parts(work, *rows):
    """Cuts arrays of a batch's rows into BATCH_PARTS each. work(*parts) gives gradients and an array or number to sum;
    returns the sums of both."""
    parts = [part for part in zip(*(np.array_split(each, BATCH_PARTS) for each in rows)) if any(map(len, part))]
    gradients, numbers = zip(*spread(lambda part: work(*part), parts))
    for later in gradients[1:]:
        for total, gradient in zip(gradients[0], later):
            total += gradient
    return gradients[0], sum(numbers)


def feature_names():
    """The features' names in order, as FeatureName in src/botbrain/features.cpp gives them."""
    def group(prefix, names):
        return [f'{prefix}.{name}' for name in names.split()]

    way = 'known distance way_fwd way_left way_up goal_fwd goal_left goal_up'
    names = group('self', 'vel_fwd vel_left vel_up speed on_ground ducking on_ladder in_water health armor '
                          'team_t team_ct')
    names += [f'self.weapon{weapon}' for weapon in range(31)]
    names += group('self', 'clip clip_unknown pitch yaw_sin yaw_cos punch_pitch punch_yaw map_x map_y map_z')
    names += group('round', 'bomb_planted time_left')
    names += group('previous', 'known gap yaw_rate pitch_rate forward side walk attack attack2 jump duck reload use '
                               'hold_forward hold_side hold_attack hold_duck hold_turn')
    names += [f'ray.{height}{ray}' for height in ('eye', 'waist') for ray in range(16)]
    names += ['ray.ground', 'ray.ceiling', *(f'ray.drop{ray}' for ray in range(8)), 'nav.on_area']
    for goal in range(4):
        names += group(f'goal{goal}', way)
    names += group('intent', 'in_region ' + way)
    for slot in [f'enemy{index}' for index in range(5)] + [f'mate{index}' for index in range(4)]:
        names += group(slot, 'present visible in_view age fwd left up distance aim_yaw aim_pitch fine_yaw fine_pitch '
                             'vel_fwd vel_left vel_up facing_cos facing_sin ducking')
        names += [f'{slot}.weapon{category}' for category in range(10)]
    names.append('threat.rate')
    for place in range(3):
        names += group(f'threat{place}', 'share aim_yaw aim_pitch fine_yaw fine_pitch distance height in_sight')
    return names


def unknown_weapon_flags():
    """The features that say that the weapon of another player is not known."""
    return np.array([index for index, name in enumerate(feature_names()) if UNKNOWN_WEAPON_FLAG.fullmatch(name)])


def sample_dtype(feature_count):
    return np.dtype([
        ('features', '<f2', (feature_count,)),
        ('yaw_bin', 'u1'), ('pitch_bin', 'u1'), ('forward', 'u1'), ('side', 'u1'),
        ('walk', 'u1'), ('buttons', 'u1'), ('flags', '<u2'),
        ('yaw_rate', '<f4'), ('pitch_rate', '<f4'), ('episode', '<u4'), ('time', '<f4'),
    ])


class TrainingFile:
    """One .bbtrain file: its header and its samples, mapped from disk when first asked for."""

    def __init__(self, path):
        self.path = Path(path)
        with open(self.path, 'rb') as stream:
            header = stream.read(TRAINING_HEADER_BYTES)
        if len(header) != TRAINING_HEADER_BYTES or header[:8] != TRAINING_MAGIC:
            raise ValueError(f'{path}: not a training file')
        (version, header_bytes, feature_version, feature_count, sample_bytes, rate_bins, edge_count,
         self.decision_seconds, self.max_rate, buttons) = struct.unpack_from('<7I2fI', header, 8)
        if version != TRAINING_VERSION or header_bytes != TRAINING_HEADER_BYTES:
            raise ValueError(f'{path}: unsupported training file version {version}')
        if (feature_version != FEATURE_VERSION or feature_count != FEATURE_COUNT or rate_bins != RATE_BIN_COUNT
                or buttons != BUTTON_COUNT or sample_bytes != 2 * feature_count + TRAINING_LABEL_BYTES):
            raise ValueError(f'{path}: written for feature version {feature_version}; '
                             f'this trainer reads version {FEATURE_VERSION}')
        self.map_name = header[48:112].split(b'\0', 1)[0].decode('utf-8', 'replace')
        self.rate_edges = struct.unpack_from(f'<{edge_count}f', header, 112)
        if self.rate_edges != tuple(np.float32(edge) for edge in RATE_EDGES) or (
                np.float32(self.decision_seconds) != np.float32(DECISION_SECONDS)):
            raise ValueError(f'{path}: rate bins or decision interval differ from this trainer\'s')
        previous = struct.unpack_from('<2I', header, 112 + 4 * edge_count)
        if previous != (PREVIOUS_ACTION_OFFSET, PREVIOUS_ACTION_FEATURES):
            raise ValueError(f'{path}: the previous decision is at features {previous}; '
                             f'feature version {FEATURE_VERSION} changed without a new version')
        size = self.path.stat().st_size - TRAINING_HEADER_BYTES
        if size % sample_bytes != 0:
            raise ValueError(f'{path}: truncated training file')
        self.count = size // sample_bytes

    @functools.cached_property
    def samples(self):
        dtype = sample_dtype(FEATURE_COUNT)
        return (np.memmap(self.path, dtype=dtype, mode='r', offset=TRAINING_HEADER_BYTES, shape=(self.count,))
                if self.count else np.zeros(0, dtype))

    def read(self, starts, count=1):
        """A copy of count samples from each start on, fewer at the end of the file. For a few samples of many files:
        on macOS Python has the disk write out its cache for every file it maps, which takes 4 ms."""
        dtype = sample_dtype(FEATURE_COUNT)
        data = bytearray()
        with open(self.path, 'rb', buffering=0) as stream:
            for start in starts:
                stream.seek(TRAINING_HEADER_BYTES + int(start) * dtype.itemsize)
                data += stream.read(count * dtype.itemsize)
        return np.frombuffer(data, dtype)

    def digest(self):
        hasher = hashlib.sha256()
        with open(self.path, 'rb') as stream:
            for chunk in iter(lambda: stream.read(1 << 20), b''):
                hasher.update(chunk)
        return hasher.hexdigest()


def expand_paths(paths):
    files = []
    for path in map(Path, paths):
        files.extend(sorted(path.glob('*.bbtrain')) if path.is_dir() else [path])
    return files


def open_files(paths, log=print):
    """Opens training files, dropping exact duplicates and empty files."""
    files = []
    seen = {}
    for path in expand_paths(paths):
        training = TrainingFile(path)
        digest = training.digest()
        if digest in seen:
            log(f'skipping {path}: same contents as {seen[digest]}')
            continue
        seen[digest] = path
        if training.count == 0:
            log(f'skipping {path}: no samples')
            continue
        training.digest_value = digest
        files.append(training)
    if files:
        reference = files[0]
        for training in files[1:]:
            if (training.rate_edges != reference.rate_edges
                    or training.decision_seconds != reference.decision_seconds):
                raise ValueError(f'{training.path}: rate bins or decision interval differ from {reference.path}')
    return files


def file_blocks(files, indices):
    """Blocks of (file index, first row, end row) covering the given files."""
    return [(index, first, min(first + BLOCK_ROWS, files[index].count))
            for index in indices for first in range(0, files[index].count, BLOCK_ROWS)]


def split_blocks(files, validation, log=print, held_files=None):
    """Splits the samples into training and validation blocks of
    (file index, first row, end row). With held_files, a set of file indices,
    exactly those files validate. Otherwise the split is by file when there are
    enough files and by episode when not. A unit is held out when the hash of
    its contents falls below the validation share, so reruns and added files
    keep earlier assignments; with a share above zero at least one unit is held
    out, and at least one is always kept for training."""
    if held_files is not None:
        kept = [index for index in range(len(files)) if index not in held_files]
        return file_blocks(files, kept), file_blocks(files, sorted(held_files))

    def score(key):
        return int(hashlib.sha256(key.encode()).hexdigest()[:8], 16) / 0xFFFFFFFF

    by_file = len(files) >= MIN_FILES_FOR_FILE_SPLIT
    if not by_file:
        log(f'only {len(files)} file(s): splitting by episode; validation shares recordings with training')
    units = {}
    for index, training in enumerate(files):
        if by_file:
            units[training.digest_value] = [(index, 0, training.count)]
            continue
        # Episodes are written in order; each run of one episode is a range.
        episodes = np.asarray(training.samples['episode'])
        starts = np.concatenate([[0], np.flatnonzero(np.diff(episodes)) + 1])
        stops = np.concatenate([starts[1:], [len(episodes)]])
        for start, stop in zip(starts, stops):
            key = f'{training.digest_value}:{episodes[start]}'
            units.setdefault(key, []).append((index, int(start), int(stop)))

    ordered = sorted(units.items(), key=lambda item: score(item[0]))
    held_count = sum(1 for key, _ in ordered if score(key) < validation)
    if validation > 0.0:
        held_count = max(held_count, 1)
    held_count = min(held_count, len(ordered) - 1)

    def blocks(items):
        return [(index, first, min(first + BLOCK_ROWS, stop))
                for _, ranges in items for index, start, stop in ranges
                for first in range(start, stop, BLOCK_ROWS)]

    return blocks(ordered[held_count:]), blocks(ordered[:held_count])


def block_rows(blocks):
    return sum(stop - start for _, start, stop in blocks)


def labels_of(samples):
    if len(samples) and (samples['yaw_bin'].max() >= RATE_BIN_COUNT or samples['pitch_bin'].max() >= RATE_BIN_COUNT
                         or samples['forward'].max() >= MOVE_CLASS_COUNT or samples['side'].max() >= MOVE_CLASS_COUNT
                         or samples['walk'].max() > 1 or samples['buttons'].max() >= 1 << BUTTON_COUNT):
        raise ValueError('a training file holds labels outside the action encoding')
    labels = {name: samples[name].astype(np.int64) for name in ('yaw_bin', 'pitch_bin', 'forward', 'side')}
    labels['walk'] = samples['walk'].astype(np.float32)
    labels['buttons'] = ((samples['buttons'][:, None] >> np.arange(BUTTON_COUNT)) & 1).astype(np.float32)
    return labels


def map_places(files, same_maps=()):
    """The place each file was recorded at: its map's name in lower case, since
    recordings spell one map in several ways. The pairs of names in same_maps
    are one place, named after all of them, whether or not a file has them:
    all recordings of a name may be held out."""
    names = [training.map_name.lower() for training in files]
    places = {name: {name} for name in names}
    for pair in same_maps:
        first, second = (name.lower() for name in pair)
        joined = places.get(first, {first}) | places.get(second, {second})
        places.update(dict.fromkeys(joined, joined))
    return ['='.join(sorted(places[name])) for name in names]


def balance_blocks(files, blocks, same_maps=(), log=print):
    """How many times an epoch draws each sample of each block so that a map
    with h hours of samples counts as the square root of h, but no recording
    more than MAX_MAP_RATE times as much as one of the largest map. An epoch
    keeps its size: samples of the largest maps are drawn less than once. Logs the
    share of every map."""
    indices = sorted({index for index, _, _ in blocks})
    place_of = dict(zip(indices, map_places([files[index] for index in indices], same_maps)))
    rows = dict.fromkeys(place_of.values(), 0)
    for index, start, stop in blocks:
        rows[place_of[index]] += stop - start
    largest = max(rows.values())
    rates = {place: min(MAX_MAP_RATE, math.sqrt(largest / count)) for place, count in rows.items()}
    epoch = sum(rows.values())
    scale = epoch / sum(rates[place] * count for place, count in rows.items())
    draws = {place: rate * scale for place, rate in rates.items()}

    log(f'balanced maps: an epoch draws {epoch} samples, as many as there are')
    width = max(map(len, rows))
    for place, count in sorted(rows.items(), key=lambda item: -item[1]):
        log(f'  {place:{width}} {count * DECISION_SECONDS / SECONDS_PER_HOUR:7.2f} h, '
            f'share {100.0 * count / epoch:5.1f} % -> {100.0 * draws[place] * count / epoch:5.1f} %, '
            f'each sample {draws[place]:.2f} times an epoch')
    return [draws[place_of[index]] for index, _, _ in blocks]


def balanced_order(blocks, draws, rng):
    """The parts of one epoch in random order: (file index, first row, end row),
    followed by a number of samples when only so many of the block are drawn.
    A block drawn 2.3 times comes twice whole and once with 0.3 of its samples,
    a third of an epoch apart, so copies of a sample do not meet in a buffer
    unless the epoch has only a few buffers."""
    rows = np.array([stop - start for _, start, stop in blocks])
    whole = np.floor(draws).astype(np.int64)
    # Rounding the running sum rather than each block keeps the size of the
    # epoch, and the random offset gives every block its draws on average. The
    # sum ends at a whole number but for float errors, about 1e-5 at 1e8 samples.
    sums = np.round(np.cumsum(rows * (draws - whole)), 3)
    ends = np.minimum(np.floor(sums + rng.random()), sums[-1]).astype(np.int64)
    partial = np.minimum(np.diff(ends, prepend=0), rows)
    copies = whole + (partial > 0)
    parts = np.repeat(np.arange(len(blocks)), copies)
    copy = np.arange(len(parts)) - np.repeat(np.cumsum(copies) - copies, copies)
    position = (rng.random(len(blocks))[parts] + copy / copies[parts]) % 1.0
    return [blocks[parts[part]] + (() if copy[part] < whole[parts[part]] else (partial[parts[part]],))
            for part in np.argsort(position)]


def batches(files, blocks, batch, rng=None, draws=None):
    """Yields (half-precision features, labels) batches of the blocks, in
    order, or shuffled when rng is given. With draws, from balance_blocks, the
    samples of each block come that many times on average."""
    def read(index, start, stop, count=None):
        samples = np.asarray(files[index].samples[start:stop])
        return samples if count is None else samples[rng.choice(len(samples), count, replace=False)]

    if draws is not None:
        order = balanced_order(blocks, draws, rng)
    else:
        order = [blocks[index] for index in rng.permutation(len(blocks))] if rng is not None else blocks
    for group in range(0, len(order), SHUFFLE_BLOCKS):
        samples = np.concatenate([read(*part) for part in order[group:group + SHUFFLE_BLOCKS]])
        if rng is not None:
            samples = samples[rng.permutation(len(samples))]
        for start in range(0, len(samples), batch):
            part = samples[start:start + batch]
            yield part['features'], labels_of(part)


class Network:
    """ReLU perceptron; weights are stored (outputs, inputs) as in the model file."""

    def __init__(self, sizes, rng):
        self.weights = []
        self.biases = []
        for index, (inputs, outputs) in enumerate(zip(sizes[:-1], sizes[1:])):
            last = index == len(sizes) - 2
            scale = 0.01 if last else math.sqrt(2.0 / inputs)
            self.weights.append((rng.standard_normal((outputs, inputs)) * scale).astype(np.float32))
            self.biases.append(np.zeros(outputs, np.float32))

    def parameters(self):
        return self.weights + self.biases

    def forward(self, inputs):
        activations = [inputs]
        current = inputs
        for index, (weights, bias) in enumerate(zip(self.weights, self.biases)):
            current = current @ weights.T
            current += bias
            if index + 1 < len(self.weights):
                np.maximum(current, 0.0, out=current)
            activations.append(current)
        return activations

    def backward(self, activations, gradient):
        weight_gradients = [None] * len(self.weights)
        bias_gradients = [None] * len(self.biases)
        for index in reversed(range(len(self.weights))):
            weight_gradients[index] = gradient.T @ activations[index]
            bias_gradients[index] = gradient.sum(axis=0)
            if index > 0:
                gradient = gradient @ self.weights[index]
                gradient *= activations[index] > 0.0
        return weight_gradients + bias_gradients


def log_softmax(logits):
    shifted = logits - logits.max(axis=1, keepdims=True)
    return shifted - np.log(np.exp(shifted).sum(axis=1, keepdims=True))


def losses(logits, labels):
    """Per-part loss sums (yaw, pitch, keys, flags) and the gradient of their
    total, averaged over the batch, with respect to the logits."""
    count = logits.shape[0]
    gradient = np.zeros_like(logits)
    totals = {}
    rows = np.arange(count)

    def categorical(start, size, label):
        log_probabilities = log_softmax(logits[:, start:start + size])
        probabilities = np.exp(log_probabilities)
        probabilities[rows, label] -= 1.0
        gradient[:, start:start + size] = probabilities / count
        return -log_probabilities[rows, label].sum()

    def binary(start, size, label):
        values = logits[:, start:start + size]
        gradient[:, start:start + size] = (1.0 / (1.0 + np.exp(-values)) - label) / count
        margin = np.where(label > 0.5, values, -values)
        return (np.maximum(-margin, 0.0) + np.log1p(np.exp(-np.abs(margin)))).sum()

    totals['yaw'] = categorical(OUTPUT_YAW, RATE_BIN_COUNT, labels['yaw_bin'])
    totals['pitch'] = categorical(OUTPUT_PITCH, RATE_BIN_COUNT, labels['pitch_bin'])
    totals['keys'] = (categorical(OUTPUT_FORWARD, MOVE_CLASS_COUNT, labels['forward'])
                      + categorical(OUTPUT_SIDE, MOVE_CLASS_COUNT, labels['side']))
    totals['flags'] = (binary(OUTPUT_WALK, 1, labels['walk'][:, None])
                       + binary(OUTPUT_BUTTONS, BUTTON_COUNT, labels['buttons']))
    return totals, gradient


def prior_biases(files, blocks):
    """Output biases that predict the label frequencies: the loss of a model
    that ignores its features, and a good starting point."""
    counts = {name: np.zeros(size) for name, size in (('yaw_bin', RATE_BIN_COUNT), ('pitch_bin', RATE_BIN_COUNT),
                                                       ('forward', MOVE_CLASS_COUNT), ('side', MOVE_CLASS_COUNT))}
    flags = np.zeros(1 + BUTTON_COUNT)
    total = 0
    for _, labels in batches(files, blocks, BLOCK_ROWS):
        for name, count in counts.items():
            count += np.bincount(labels[name], minlength=len(count))
        flags += np.concatenate([labels['walk'][:, None], labels['buttons']], axis=1).sum(axis=0)
        total += len(labels['walk'])
    bias = np.zeros(OUTPUT_COUNT, np.float64)
    for start, name in ((OUTPUT_YAW, 'yaw_bin'), (OUTPUT_PITCH, 'pitch_bin'), (OUTPUT_FORWARD, 'forward'),
                        (OUTPUT_SIDE, 'side')):
        smoothed = counts[name] + 1.0
        bias[start:start + len(smoothed)] = np.log(smoothed / smoothed.sum())
    frequency = (flags + 1.0) / (total + 2.0)
    bias[OUTPUT_WALK:OUTPUT_BUTTONS + BUTTON_COUNT] = np.log(frequency / (1.0 - frequency))
    return bias.astype(np.float32)


class Standardizer:
    def __init__(self, mean, scale):
        self.mean = mean.astype(np.float32)
        self.scale = scale.astype(np.float32)

    @classmethod
    def fit(cls, files, blocks, log=print):
        """The mean and spread of the features over the blocks. Features that
        never change, rare flags and the flags of unknown weapons get scale 0,
        which ignores them; their names are logged. A model that is trained
        further keeps the scales it has."""
        total = np.zeros(FEATURE_COUNT, np.float64)
        squares = np.zeros(FEATURE_COUNT, np.float64)
        count = 0
        # Batches come in the blocks' order, so a row's place tells its file.
        ends = np.cumsum([stop - start for _, start, stop in blocks])
        owners = np.array([index for index, _, _ in blocks])
        flags = np.arange(FEATURE_COUNT)
        rows = np.zeros(FEATURE_COUNT, np.int64)
        holders = np.zeros((len(files), FEATURE_COUNT), bool)
        for features, _ in batches(files, blocks, BLOCK_ROWS):
            values = features.astype(np.float64)
            total += values.sum(axis=0)
            squares += (values * values).sum(axis=0)
            candidates = values[:, flags]
            is_set = candidates == 1.0
            still = (is_set | (candidates == 0.0)).all(axis=0)
            flags, is_set = flags[still], is_set[:, still]
            rows[flags] += is_set.sum(axis=0)
            owner = owners[np.searchsorted(ends, np.arange(count, count + len(values)), side='right')]
            for index in np.unique(owner):
                holders[index, flags] |= is_set[owner == index].any(axis=0)
            count += len(values)
        mean = total / count
        std = np.sqrt(np.maximum(squares / count - mean * mean, 0.0))
        scale = np.where(std < CONSTANT_FEATURE_STD, 0.0, 1.0 / np.maximum(std, MIN_FEATURE_STD))

        names = feature_names()
        unknown = unknown_weapon_flags()
        scale[unknown] = 0.0
        log('ignored in every training set, with their training rows: '
            + ', '.join(f'{names[feature]} {rows[feature]}' for feature in unknown))
        flags = np.setdiff1d(flags, unknown)
        recordings = holders.sum(axis=0)
        never = flags[rows[flags] == 0]
        rare = flags[(rows[flags] > 0) & ((rows[flags] < RARE_FLAG_ROWS) | (recordings[flags] < RARE_FLAG_FILES))]
        scale[rare] = 0.0
        if len(never):
            log(f'always 0 in training, so ignored: {", ".join(names[feature] for feature in never)}')
        if len(rare):
            log(f'flags ignored, set in fewer than {RARE_FLAG_ROWS} training rows '
                f'or {RARE_FLAG_FILES} training recordings:')
        for feature in rare:
            log(f'  {names[feature]}: {rows[feature]} rows, {recordings[feature]} recordings')
        return cls(mean, scale)

    def __call__(self, features):
        return (features.astype(np.float32) - self.mean) * self.scale


PREVIOUS = slice(PREVIOUS_ACTION_OFFSET, PREVIOUS_ACTION_OFFSET + PREVIOUS_ACTION_FEATURES)


def evaluate(network, standardize, files, blocks, batch=8192, without_previous=False):
    """Mean loss per part over the samples of the blocks; without_previous
    withholds every sample's previous decision, as at the start of a life."""
    sums = dict.fromkeys(LOSS_PARTS, 0.0)
    count = 0
    for features, labels in batches(files, blocks, batch):
        if without_previous:
            features = features.copy()
            features[:, PREVIOUS] = 0
        logits = network.forward(standardize(features))[-1]
        part, _ = losses(logits.astype(np.float64), labels)
        for name in LOSS_PARTS:
            sums[name] += float(part[name])
        count += len(features)
    return {name: value / max(count, 1) for name, value in sums.items()}


def describe(metrics):
    return ' '.join(f'{name} {metrics[name]:.4f}' for name in LOSS_PARTS) + f' total {sum(metrics.values()):.4f}'


def prior_network(files, blocks, rng):
    """A model that ignores its features and predicts the label frequencies."""
    prior = Network([FEATURE_COUNT, OUTPUT_COUNT], rng)
    prior.weights[0][:] = 0.0
    prior.biases[0] = prior_biases(files, blocks)
    return prior


def report(network, standardize, files, blocks):
    """Validation losses with and without the previous decision. Decisions
    32 times a second mostly repeat the last one, so only the loss without
    it shows how much a model learned from what it sees."""
    return (evaluate(network, standardize, files, blocks),
            evaluate(network, standardize, files, blocks, without_previous=True))


def train(files, hidden, epochs, batch, learning_rate, validation, previous_dropout, patience, seed,
          check_every=2_000_000, save=None, log=print, held_files=None, decay_patience=2,
          balance_maps=False, same_maps=()):
    """Trains with Adam, checking validation every check_every samples and at
    the end of every epoch. The learning rate halves after every decay_patience
    checks in a row without improvement, and training stops after patience of
    them; save(network, standardize) receives every improvement. Ctrl-C stops
    training and keeps the best weights. With balance_maps, small maps are
    drawn more often (balance_blocks); validation, the standardization and the
    starting biases stay as they are without it."""
    rng = np.random.default_rng(seed)
    train_blocks, held_blocks = split_blocks(files, validation, log, held_files)
    train_count = block_rows(train_blocks)
    if train_count == 0:
        raise ValueError('no training samples')
    log(f'{train_count} training and {block_rows(held_blocks)} validation samples from {len(files)} file(s)')
    draws = balance_blocks(files, train_blocks, same_maps, log) if balance_maps else None

    standardize = Standardizer.fit(files, train_blocks, log)
    network = Network([FEATURE_COUNT, *hidden, OUTPUT_COUNT], rng)
    prior = prior_network(files, train_blocks, rng)
    network.biases[-1] = prior.biases[0].copy()
    if held_blocks:
        log(f'prior only: validation {describe(evaluate(prior, standardize, files, held_blocks))}')
    else:
        log('no validation samples: checks use the training loss, which says little about a policy')

    # The previous decision is withheld from some samples so the policy does
    # not learn to only repeat itself.
    parameters = network.parameters()
    first_moment = [np.zeros_like(value) for value in parameters]
    second_moment = [np.zeros_like(value) for value in parameters]
    beta1, beta2, epsilon = 0.9, 0.999, 1e-8
    step = 0
    best = (math.inf, None)
    stale = 0
    rate = learning_rate
    train_sums = dict.fromkeys(LOSS_PARTS, 0.0)
    train_seen = 0
    started = time.time()

    def check(label):
        """Returns False when training should stop."""
        nonlocal best, stale, rate, train_sums, train_seen, started
        train_metrics = {name: value / max(train_seen, 1) for name, value in train_sums.items()}
        message = f'{label}: train {describe(train_metrics)}'
        score = sum(train_metrics.values())
        if held_blocks:
            held, alone = report(network, standardize, files, held_blocks)
            score = sum(held.values())
            message += f' | validation {describe(held)} | without previous {describe(alone)}'
        log(f'{message} ({time.time() - started:.1f} s)')
        train_sums = dict.fromkeys(LOSS_PARTS, 0.0)
        train_seen = 0
        started = time.time()
        if not math.isfinite(score):
            raise FloatingPointError(f'{label}: the loss is not finite; lower --learning-rate')
        if score < best[0]:
            best = (score, [value.copy() for value in parameters])
            stale = 0
            if save is not None:
                save(network, standardize)
            return True
        stale += 1
        if stale >= patience:
            log(f'no improvement in {patience} check(s); stopping')
            return False
        # One check can be worse by chance, early on especially; the rate
        # halves only when checks keep failing to improve.
        if stale % decay_patience == 0:
            rate *= 0.5
            log(f'no improvement in {stale} check(s); learning rate now {rate:g}')
        else:
            log(f'no improvement in {stale} check(s)')
        return True

    try:
        running = True
        since_check = 0
        for epoch in range(epochs):
            if not running:
                break
            for features, labels in batches(files, train_blocks, batch, rng, draws):
                raw = features.astype(np.float32)
                if previous_dropout > 0.0:
                    raw[rng.random(len(raw)) < previous_dropout, PREVIOUS] = 0.0
                activations = network.forward(standardize(raw))
                part, gradient = losses(activations[-1], labels)
                for name in LOSS_PARTS:
                    train_sums[name] += float(part[name])
                train_seen += len(raw)
                step += 1
                for index, grad in enumerate(network.backward(activations, gradient)):
                    first_moment[index] = beta1 * first_moment[index] + (1.0 - beta1) * grad
                    second_moment[index] = beta2 * second_moment[index] + (1.0 - beta2) * grad * grad
                    corrected = first_moment[index] / (1.0 - beta1 ** step)
                    spread = second_moment[index] / (1.0 - beta2 ** step)
                    parameters[index] -= (rate * corrected / (np.sqrt(spread) + epsilon)).astype(np.float32)
                since_check += len(raw)
                if since_check >= check_every:
                    since_check = 0
                    running = check(f'epoch {epoch + 1}, {step} steps')
                    if not running:
                        break
            if running and since_check > 0:
                since_check = 0
                running = check(f'epoch {epoch + 1}')
    except KeyboardInterrupt:
        log('interrupted; keeping the best weights so far')

    if best[1] is None:
        raise RuntimeError('training stopped before its first check; no model to keep')
    for value, kept in zip(parameters, best[1]):
        value[:] = kept
    return network, standardize, files[0]


def write_model(path, network, standardize, reference):
    header = bytearray(MODEL_HEADER_BYTES)
    header[:8] = MODEL_MAGIC
    struct.pack_into('<6I', header, 8, MODEL_VERSION, MODEL_HEADER_BYTES, FEATURE_VERSION, FEATURE_COUNT,
                     RATE_BIN_COUNT, BUTTON_COUNT)
    struct.pack_into('<f3I', header, 32, reference.decision_seconds, len(network.weights), OUTPUT_COUNT,
                     len(reference.rate_edges))
    struct.pack_into(f'<{len(reference.rate_edges)}f', header, 48, *reference.rate_edges)
    # Written beside the target and renamed, so a crash never leaves half a model.
    path = Path(path)
    partial = path.with_name(path.name + '.partial')
    with open(partial, 'wb') as stream:
        stream.write(header)
        stream.write(standardize.mean.astype('<f4').tobytes())
        stream.write(standardize.scale.astype('<f4').tobytes())
        for weights, bias in zip(network.weights, network.biases):
            stream.write(struct.pack('<2I', weights.shape[1], weights.shape[0]))
            stream.write(weights.astype('<f4').tobytes())
            stream.write(bias.astype('<f4').tobytes())
    partial.replace(path)


def read_model(path):
    data = Path(path).read_bytes()
    if len(data) < MODEL_HEADER_BYTES or data[:8] != MODEL_MAGIC:
        raise ValueError(f'{path}: not a model file')
    (version, header_bytes, feature_version, feature_count, rate_bins, buttons) = struct.unpack_from('<6I', data, 8)
    (layers, outputs) = struct.unpack_from('<2I', data, 36)
    if (version != MODEL_VERSION or header_bytes != MODEL_HEADER_BYTES or feature_version != FEATURE_VERSION
            or feature_count != FEATURE_COUNT or rate_bins != RATE_BIN_COUNT or buttons != BUTTON_COUNT
            or outputs != OUTPUT_COUNT or not 0 < layers <= MAX_MODEL_LAYERS):
        raise ValueError(f'{path}: model for other features or another version')
    offset = MODEL_HEADER_BYTES
    vectors = np.frombuffer(data, '<f4', 2 * FEATURE_COUNT, offset)
    offset += vectors.nbytes
    network = Network.__new__(Network)
    network.weights, network.biases = [], []
    inputs = FEATURE_COUNT
    for _ in range(layers):
        layer_inputs, layer_outputs = struct.unpack_from('<2I', data, offset)
        if layer_inputs != inputs or not 0 < layer_outputs <= MAX_MODEL_WIDTH:
            raise ValueError(f'{path}: layer sizes do not chain')
        offset += 8
        weights = np.frombuffer(data, '<f4', layer_inputs * layer_outputs, offset).reshape(layer_outputs, inputs)
        offset += weights.nbytes
        bias = np.frombuffer(data, '<f4', layer_outputs, offset)
        offset += bias.nbytes
        network.weights.append(weights.astype(np.float32))
        network.biases.append(bias.astype(np.float32))
        inputs = layer_outputs
    if offset != len(data) or inputs != OUTPUT_COUNT:
        raise ValueError(f'{path}: malformed model file')
    return network, Standardizer(vectors[:FEATURE_COUNT], vectors[FEATURE_COUNT:])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('inputs', nargs='+', help='.bbtrain files or directories of them')
    parser.add_argument('--output', help='model file to write')
    parser.add_argument('--evaluate', metavar='MODEL', help='report the loss of an existing model instead')
    parser.add_argument('--hidden', type=int, nargs='+', default=[256, 256], help='hidden layer widths')
    parser.add_argument('--epochs', type=int, default=30)
    parser.add_argument('--batch', type=int, default=1024)
    parser.add_argument('--learning-rate', type=float, default=1e-3)
    parser.add_argument('--validation', type=float, default=0.1, help='share of files held out')
    parser.add_argument('--validation-inputs', nargs='+', metavar='INPUT',
                        help='.bbtrain files or directories to validate on instead of a share of the inputs')
    parser.add_argument('--previous-dropout', type=float, default=0.3,
                        help='share of samples trained without their previous decision')
    parser.add_argument('--patience', type=int, default=6, help='checks in a row without improvement before stopping')
    parser.add_argument('--decay-patience', type=int, default=2,
                        help='checks in a row without improvement before each halving of the learning rate')
    parser.add_argument('--check-every', type=int, default=2_000_000,
                        help='training samples between validation checks (and at every epoch end)')
    parser.add_argument('--balance-maps', action='store_true',
                        help='draw samples of small maps more often, by the square root of each map\'s time')
    parser.add_argument('--same-map', action='append', default=[], metavar='NAME=NAME',
                        help='two names of one map, which count together in --balance-maps; may be repeated')
    parser.add_argument('--seed', type=int, default=0)
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    if (args.output is None) == (args.evaluate is None):
        parser.error('give exactly one of --output and --evaluate')
    if len(args.hidden) + 1 > MAX_MODEL_LAYERS or not all(0 < width <= MAX_MODEL_WIDTH for width in args.hidden):
        parser.error(f'at most {MAX_MODEL_LAYERS - 1} hidden layers of 1 to {MAX_MODEL_WIDTH} units')

    if args.patience < 1 or args.decay_patience < 1:
        parser.error('--patience and --decay-patience must be positive')
    if args.evaluate and args.validation_inputs:
        parser.error('--validation-inputs is for training')
    if args.evaluate and args.balance_maps:
        parser.error('--balance-maps is for training')
    if args.same_map and not args.balance_maps:
        parser.error('--same-map needs --balance-maps')
    same_maps = [[name.strip().lower() for name in names.split('=')] for names in args.same_map]
    if not all(len(pair) == 2 and all(pair) for pair in same_maps):
        parser.error('--same-map takes two names, as in de_one=de_two')
    if same_maps:
        # The headers alone: reading all files, as open_files does, takes minutes.
        known = {TrainingFile(path).map_name.lower()
                 for path in expand_paths(args.inputs + (args.validation_inputs or []))}
        unknown = sorted({name for pair in same_maps for name in pair} - known)
        if unknown:
            parser.error(f'--same-map: no file is from {", ".join(unknown)}; there are {", ".join(sorted(known))}')
    # Training files come first, so a validation file with the same contents as
    # a training file is the one skipped as a duplicate. Paths compare as given:
    # links to one file from both sides must not move the training copy.
    validation_paths = ({path.absolute() for path in expand_paths(args.validation_inputs or [])}
                        - {path.absolute() for path in expand_paths(args.inputs)})
    files = open_files(args.inputs + (args.validation_inputs or []))
    if not files:
        parser.error('no samples in the given files')
    held_files = None
    if args.validation_inputs:
        held_files = {index for index, training in enumerate(files) if training.path.absolute() in validation_paths}
        if not held_files or len(held_files) == len(files):
            parser.error('--validation-inputs needs files of its own and training files besides them')
    if args.evaluate:
        network, standardize = read_model(args.evaluate)
        blocks = file_blocks(files, range(len(files)))
        metrics = evaluate(network, standardize, files, blocks)
        print(f'samples {block_rows(blocks)} ' + ' '.join(f'{name} {metrics[name]:.6f}' for name in LOSS_PARTS))
        _, alone = report(network, standardize, files, blocks)
        print(f'without previous: {describe(alone)}')
        prior = prior_network(files, blocks, np.random.default_rng(0))
        print(f'prior fit to these samples: {describe(evaluate(prior, standardize, files, blocks))}')
        return 0

    reference = files[0]

    def save(network, standardize):
        write_model(args.output, network, standardize, reference)

    network, standardize, reference = train(files, args.hidden, args.epochs, args.batch, args.learning_rate,
                                            args.validation, args.previous_dropout, args.patience, args.seed,
                                            check_every=args.check_every, save=save, held_files=held_files,
                                            decay_patience=args.decay_patience, balance_maps=args.balance_maps,
                                            same_maps=same_maps)
    write_model(args.output, network, standardize, reference)
    print(f'wrote {args.output}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
