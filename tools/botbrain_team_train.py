#!/usr/bin/env python3
"""Train a bot brain coordinator from .bbteams files and write a .bbteam file.

The coordinator scores each region of a map with one multilayer perceptron,
from the round's features and the region's (the network src/botbrain/team.cpp
evaluates), and a softmax over the map's regions gives the odds of each as a
player's next stop. The network knows no map, so recordings of every map train
it together; demo2snap --team writes the data. Recordings are split into
training and validation by name, so a match never lands on both sides, and
--unseen holds out whole maps to measure how the coordinator does on a map it
never saw. Training needs only numpy.

    python3 tools/botbrain_team_train.py --output coordinator.bbteam teamsets/*.bbteams
    python3 tools/botbrain_team_train.py --output test.bbteam --unseen 451b6da9 teamsets/*.bbteams
    python3 tools/botbrain_team_train.py --evaluate coordinator.bbteam held_out/*.bbteams
"""
import argparse
import collections
import hashlib
import math
from pathlib import Path
import struct
import sys
import time

try:
    import numpy as np
except ModuleNotFoundError:  # The tools test suite runs without numpy.
    np = None

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as policy  # noqa: E402  (the shared perceptron and standardization)

# Mirrored from src/botbrain/team.h and src/botbrain/demo/team_set.h.
TEAM_FEATURE_VERSION = 3
TEAM_STAY_SECONDS = 4.0
TEAM_DECISION_SECONDS = 2.0
GLOBAL_FEATURES = 24
REGION_FEATURES = 19
SET_MAGIC = b'BBTEAMS\0'
SET_VERSION = 2
SET_HEADER_BYTES = 64
SAMPLE_HEADER_BYTES = 8
MODEL_MAGIC = b'BBTEAM\0\0'
MODEL_VERSION = 2
MODEL_HEADER_BYTES = 64
MAX_MODEL_LAYERS = 8
MAX_MODEL_WIDTH = 4096
MAX_REGIONS = 256
# Rows sampled to fit the standardization.
STANDARDIZE_ROWS = 1 << 20


class TeamSet:
    """One .bbteams file: labels, teams, and the global and region features as f16."""

    def __init__(self, path):
        data = Path(path).read_bytes()
        if len(data) < SET_HEADER_BYTES or data[:8] != SET_MAGIC:
            raise ValueError(f'{path}: not a coordinator training file')
        (version, header_bytes, feature_version, global_count, region_count, regions, map_crc,
         count) = struct.unpack_from('<8I', data, 8)
        if version != SET_VERSION or header_bytes != SET_HEADER_BYTES or feature_version != TEAM_FEATURE_VERSION:
            raise ValueError(f'{path}: coordinator data of another version')
        if global_count != GLOBAL_FEATURES or region_count != REGION_FEATURES or not 0 < regions <= MAX_REGIONS:
            raise ValueError(f'{path}: unexpected feature counts')
        values = GLOBAL_FEATURES + regions * REGION_FEATURES
        record = SAMPLE_HEADER_BYTES + 2 * values
        if len(data) != SET_HEADER_BYTES + count * record:
            raise ValueError(f'{path}: truncated')
        rows = np.frombuffer(data, np.uint8, count * record, SET_HEADER_BYTES).reshape(count, record)
        header = rows[:, :SAMPLE_HEADER_BYTES].copy().view('<u2')
        features = rows[:, SAMPLE_HEADER_BYTES:].copy().view('<f2')
        self.path = str(path)
        self.regions = regions
        self.map_crc = map_crc
        self.labels = header[:, 0].astype(np.int64)
        self.teams = header[:, 2].astype(np.int64)
        self.global_features = np.ascontiguousarray(features[:, :GLOBAL_FEATURES])
        self.region_features = np.ascontiguousarray(features[:, GLOBAL_FEATURES:]).reshape(
            count, regions, REGION_FEATURES)
        if count and self.labels.max() >= regions:
            raise ValueError(f'{path}: label outside the regions')


class MapData:
    """The samples of one map version, gathered from its recordings."""

    def __init__(self, sets):
        self.map_crc = sets[0].map_crc
        self.regions = sets[0].regions
        self.global_features = np.concatenate([item.global_features for item in sets])
        self.region_features = np.concatenate([item.region_features for item in sets])
        self.labels = np.concatenate([item.labels for item in sets])

    def __len__(self):
        return len(self.labels)


def held_out(path, share):
    """Whether a recording goes to validation, by a hash of its name."""
    digest = hashlib.sha1(Path(path).name.encode()).digest()
    return int.from_bytes(digest[:4], 'little') < share * 2 ** 32


def load(paths, log):
    sets = []
    skipped = 0
    for path in paths:
        try:
            item = TeamSet(path)
        except ValueError as error:
            skipped += 1
            if skipped <= 5:
                log(f'skipped: {error}')
            continue
        if len(item.labels):
            sets.append(item)
    if skipped:
        log(f'skipped {skipped} file(s)')
    if not sets:
        raise ValueError('no coordinator training files')
    return sets


def by_map(sets):
    """MapData per map version (CRC and region count)."""
    groups = collections.defaultdict(list)
    for item in sets:
        groups[(item.map_crc, item.regions)].append(item)
    return [MapData(items) for _, items in sorted(groups.items())]


class Standardizer:
    """Mean and scale of the network's inputs: the global features, then a region's."""

    def __init__(self, mean, scale):
        self.mean = mean.astype(np.float32)
        self.scale = scale.astype(np.float32)

    @classmethod
    def fit(cls, maps, rng):
        total = sum(len(data) for data in maps)
        globals_ = []
        regions = []
        for data in maps:
            take = max(1, int(STANDARDIZE_ROWS * len(data) / total))
            rows = rng.choice(len(data), size=min(take, len(data)), replace=False)
            globals_.append(data.global_features[rows].astype(np.float64))
            regions.append(data.region_features[rows].reshape(-1, REGION_FEATURES).astype(np.float64))

        def moments(values):
            values = np.concatenate(values)
            mean = values.mean(axis=0)
            std = values.std(axis=0)
            scale = np.where(std < policy.CONSTANT_FEATURE_STD, 0.0, 1.0 / np.maximum(std, policy.MIN_FEATURE_STD))
            return mean, scale

        global_mean, global_scale = moments(globals_)
        region_mean, region_scale = moments(regions)
        return cls(np.concatenate([global_mean, region_mean]), np.concatenate([global_scale, region_scale]))

    def inputs(self, global_features, region_features):
        """The network's input rows: one per sample and region."""
        count, regions, _ = region_features.shape
        global_part = (global_features.astype(np.float32) - self.mean[:GLOBAL_FEATURES]) * self.scale[:GLOBAL_FEATURES]
        region_part = ((region_features.astype(np.float32) - self.mean[GLOBAL_FEATURES:])
                       * self.scale[GLOBAL_FEATURES:])
        rows = np.empty((count, regions, GLOBAL_FEATURES + REGION_FEATURES), np.float32)
        rows[:, :, :GLOBAL_FEATURES] = global_part[:, None, :]
        rows[:, :, GLOBAL_FEATURES:] = region_part
        return rows.reshape(count * regions, -1)


def softmax_loss(logits, labels):
    shifted = logits - logits.max(axis=1, keepdims=True)
    log_probs = shifted - np.log(np.exp(shifted).sum(axis=1, keepdims=True))
    rows = np.arange(len(labels))
    loss = -log_probs[rows, labels]
    gradient = np.exp(log_probs)
    gradient[rows, labels] -= 1.0
    return loss, gradient / len(labels), log_probs


def logits_of(network, standardize, global_features, region_features):
    count, regions, _ = region_features.shape
    activations = network.forward(standardize.inputs(global_features, region_features))
    return activations, activations[-1].reshape(count, regions)


def evaluate(network, standardize, data, batch=4096):
    """Mean loss, top-1 accuracy and the share of labels in the top 3."""
    loss = 0.0
    top1 = 0
    top3 = 0
    for start in range(0, len(data), batch):
        part = slice(start, start + batch)
        _, logits = logits_of(network, standardize, data.global_features[part], data.region_features[part])
        labels = data.labels[part]
        losses, _, log_probs = softmax_loss(logits.astype(np.float64), labels)
        loss += float(losses.sum())
        order = np.argsort(-log_probs, axis=1)[:, :3]
        top1 += int((order[:, 0] == labels).sum())
        top3 += int((order == labels[:, None]).any(axis=1).sum())
    count = max(len(data), 1)
    return loss / count, top1 / count, top3 / count


def report(network, standardize, maps, name, log):
    """Evaluates each map and the mean over samples; returns the mean loss."""
    total = 0
    sums = [0.0, 0.0, 0.0]
    for data in maps:
        result = evaluate(network, standardize, data)
        log(f'  {name} {data.map_crc:08x} ({data.regions} regions, {len(data)} samples): loss {result[0]:.4f} '
            f'top1 {result[1]:.3f} top3 {result[2]:.3f}')
        total += len(data)
        sums = [value + metric * len(data) for value, metric in zip(sums, result)]
    mean = [value / max(total, 1) for value in sums]
    log(f'  {name}: loss {mean[0]:.4f} top1 {mean[1]:.3f} top3 {mean[2]:.3f}')
    return mean[0]


def train(train_maps, held_maps, unseen_maps, hidden, epochs, epoch_samples, batch, learning_rate, patience, seed,
          log, save):
    rng = np.random.default_rng(seed)
    standardize = Standardizer.fit(train_maps, rng)
    network = policy.Network([GLOBAL_FEATURES + REGION_FEATURES, *hidden, 1], rng)
    log(f'{sum(len(data) for data in train_maps)} training samples on {len(train_maps)} map version(s), '
        f'{sum(len(data) for data in held_maps)} validation')
    report(network, standardize, held_maps, 'validation', log)

    parameters = network.parameters()
    first = [np.zeros_like(value) for value in parameters]
    second = [np.zeros_like(value) for value in parameters]
    beta1, beta2, epsilon = 0.9, 0.999, 1e-8
    step = 0
    rate = learning_rate
    best = (math.inf, None)
    stale = 0
    sizes = np.array([len(data) for data in train_maps], np.float64)
    for epoch in range(epochs):
        started = time.time()
        # Batches of one map each, maps drawn as often as they have samples.
        steps = max(1, epoch_samples // batch)
        choices = rng.choice(len(train_maps), size=steps, p=sizes / sizes.sum())
        seen = 0
        total = 0.0
        for choice in choices:
            data = train_maps[choice]
            rows = np.sort(rng.choice(len(data), size=min(batch, len(data)), replace=False))
            activations, logits = logits_of(network, standardize, data.global_features[rows],
                                            data.region_features[rows])
            loss, gradient, _ = softmax_loss(logits.astype(np.float64), data.labels[rows])
            total += float(loss.sum())
            seen += len(rows)
            step += 1
            gradient = gradient.reshape(-1, 1).astype(np.float32)
            for index, grad in enumerate(network.backward(activations, gradient)):
                first[index] = beta1 * first[index] + (1.0 - beta1) * grad
                second[index] = beta2 * second[index] + (1.0 - beta2) * grad * grad
                corrected = first[index] / (1.0 - beta1 ** step)
                spread = second[index] / (1.0 - beta2 ** step)
                parameters[index] -= (rate * corrected / (np.sqrt(spread) + epsilon)).astype(np.float32)
        log(f'epoch {epoch + 1}: train {total / max(seen, 1):.4f} ({time.time() - started:.0f} s)')
        held = report(network, standardize, held_maps, 'validation', log)
        if unseen_maps:
            report(network, standardize, unseen_maps, 'unseen', log)
        if not math.isfinite(held):
            raise FloatingPointError('the loss is not finite; lower --learning-rate')
        if held < best[0]:
            best = (held, [value.copy() for value in parameters])
            stale = 0
            save(network, standardize)
            continue
        stale += 1
        if stale >= patience:
            log(f'no improvement in {patience} epoch(s); stopping')
            break
        rate *= 0.5
        log(f'learning rate now {rate:g}')
    for value, kept in zip(parameters, best[1]):
        value[:] = kept
    return network, standardize


def write_model(path, network, standardize):
    header = bytearray(MODEL_HEADER_BYTES)
    header[:8] = MODEL_MAGIC
    struct.pack_into('<6I2f', header, 8, MODEL_VERSION, MODEL_HEADER_BYTES, TEAM_FEATURE_VERSION, GLOBAL_FEATURES,
                     REGION_FEATURES, len(network.weights), TEAM_STAY_SECONDS, TEAM_DECISION_SECONDS)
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
        raise ValueError(f'{path}: not a coordinator file')
    (version, header_bytes, feature_version, global_count, region_count,
     layers) = struct.unpack_from('<6I', data, 8)
    if (version != MODEL_VERSION or header_bytes != MODEL_HEADER_BYTES or feature_version != TEAM_FEATURE_VERSION
            or global_count != GLOBAL_FEATURES or region_count != REGION_FEATURES
            or not 0 < layers <= MAX_MODEL_LAYERS):
        raise ValueError(f'{path}: coordinator of another version')
    inputs = GLOBAL_FEATURES + REGION_FEATURES
    offset = MODEL_HEADER_BYTES
    vectors = np.frombuffer(data, '<f4', 2 * inputs, offset)
    offset += vectors.nbytes
    standardize = Standardizer(vectors[:inputs].copy(), vectors[inputs:].copy())
    network = policy.Network([1, 1], np.random.default_rng(0))
    network.weights = []
    network.biases = []
    for _ in range(layers):
        layer_inputs, outputs = struct.unpack_from('<2I', data, offset)
        offset += 8
        weights = np.frombuffer(data, '<f4', layer_inputs * outputs, offset).reshape(outputs, layer_inputs).copy()
        offset += weights.nbytes
        bias = np.frombuffer(data, '<f4', outputs, offset).copy()
        offset += bias.nbytes
        network.weights.append(weights)
        network.biases.append(bias)
    if offset != len(data):
        raise ValueError(f'{path}: unexpected data after the coordinator')
    return network, standardize


def main(argv=None):
    if np is None:
        print('botbrain_team_train.py needs numpy', file=sys.stderr)
        return 1
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('inputs', nargs='+', help='.bbteams files')
    parser.add_argument('--output', help='the .bbteam file to write')
    parser.add_argument('--evaluate', help='a .bbteam file to evaluate on the inputs instead of training')
    parser.add_argument('--unseen', default='',
                        help='map CRCs (hex, comma-separated) to leave out of training and report apart')
    parser.add_argument('--hidden', default='256,128', help='hidden layer widths (default 256,128)')
    parser.add_argument('--epochs', type=int, default=20)
    parser.add_argument('--epoch-samples', type=int, default=2_000_000, help='samples drawn per epoch')
    parser.add_argument('--batch', type=int, default=512)
    parser.add_argument('--learning-rate', type=float, default=1e-3)
    parser.add_argument('--patience', type=int, default=3)
    parser.add_argument('--validation', type=float, default=0.1, help='share of recordings held out')
    parser.add_argument('--seed', type=int, default=1)
    args = parser.parse_args(argv)

    def log(message):
        print(message, flush=True)

    sets = load(args.inputs, log)
    if args.evaluate:
        network, standardize = read_model(args.evaluate)
        report(network, standardize, by_map(sets), 'evaluation', log)
        return 0
    if not args.output:
        parser.error('--output or --evaluate is required')
    hidden = [int(width) for width in args.hidden.split(',') if width]
    if len(hidden) + 1 > MAX_MODEL_LAYERS or any(not 0 < width <= MAX_MODEL_WIDTH for width in hidden):
        parser.error('unsupported hidden layers')
    unseen = {int(crc, 16) for crc in args.unseen.split(',') if crc}
    seen_sets = [item for item in sets if item.map_crc not in unseen]
    held = by_map([item for item in seen_sets if held_out(item.path, args.validation)])
    kept = by_map([item for item in seen_sets if not held_out(item.path, args.validation)])
    unseen_maps = by_map([item for item in sets if item.map_crc in unseen]) if unseen else []
    if not held or not kept:
        parser.error('too few recordings to hold some out')
    train(kept, held, unseen_maps, hidden, args.epochs, args.epoch_samples, args.batch, args.learning_rate,
          args.patience, args.seed, log, lambda network, standardize: write_model(args.output, network, standardize))
    log(f'wrote {args.output}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
