#!/usr/bin/env python3
"""Turn the weights of a network that draws whole turns into a .bbmodel file of version 2, the kind
src/botbrain/turn_network.cpp plays. docs/bot-brain.md describes the file and how its bots play.

The trainers of these networks keep plain files of 32-bit floats: the weights, every layer by output row with
its bias after it, and the mean and the scale of the features.

    python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel
"""
import argparse
from collections import namedtuple
from pathlib import Path
import struct
import sys

import botbrain_train as bt

np = bt.np
MODEL_VERSION, HEADER_BYTES = 2, 256
# What the trainers built the inputs from: a decision each so many seconds, so many turns before it, and the
# edges in degrees between the bins of the nearest enemy's angles.
DECISION_SECONDS, PAST_TURNS = 0.04, 3
AIM_EDGES = 0.25, 0.5, 1.0, 1.5, 2.5, 4.0, 6.0, 10.0, 16.0, 30.0, 60.0, 120.0
MAX_PAST_TURNS, MAX_AIM_EDGES, MAX_PITCH_WIDTH = 16, 32, 512
HIDDEN_LAYERS, WIDTH, PITCH_WIDTH = 3, 512, 64
TURN_BINS = 2 * bt.RATE_BIN_COUNT
MAX_SCALED = 30.0
# The first player slot, that of the nearest enemy, and its angles, as in src/botbrain/features.h.
ENEMY, ENEMY_YAW, ENEMY_PITCH = 157, 165, 166

Settings = namedtuple('Settings', 'seconds past_turns aim_edges', defaults=(DECISION_SECONDS, PAST_TURNS, AIM_EDGES))
# Weights by output row and bias of each layer; told has the yaw bins as its last inputs.
Network = namedtuple('Network', 'mean scale hidden output told pitch settings')


def input_count(settings):
    return bt.FEATURE_COUNT + settings.past_turns * TURN_BINS + 2 * (2 * len(settings.aim_edges) + 1)


def read_floats(path):
    data = Path(path).read_bytes()
    if len(data) % 4:
        raise ValueError(f'{path}: not a file of 32-bit floats')
    values = np.frombuffer(data, '<f4')
    if not np.isfinite(values).all():
        raise ValueError(f'{path}: holds values that are not finite')
    return values


def read_weights(weights_path, standardize_path, settings=Settings(), width=WIDTH, pitch_width=PITCH_WIDTH):
    """A network from the trainers' files. Inputs after the known ones, which some trainers kept free and
    never set, are left out."""
    values, standardize = read_floats(weights_path), read_floats(standardize_path)
    if len(standardize) != 2 * bt.FEATURE_COUNT:
        raise ValueError(f'{standardize_path}: not the mean and scale of {bt.FEATURE_COUNT} features')
    bins, known = bt.RATE_BIN_COUNT, input_count(settings)
    fixed = [(width,), *[(width, width), (width,)] * (HIDDEN_LAYERS - 1), (pitch_width, width), (pitch_width,),
             (pitch_width, bins), (bt.OUTPUT_COUNT, width), (bt.OUTPUT_COUNT,), (bins, pitch_width), (bins,)]
    first, spare = divmod(len(values) - sum(int(np.prod(shape)) for shape in fixed), width)
    if spare or first < known:
        raise ValueError(f'{weights_path}: not the weights of a network of {known} inputs')
    parts, offset = [], 0
    for shape in [(width, first), *fixed]:
        size = int(np.prod(shape))
        parts.append(values[offset:offset + size].reshape(shape))
        offset += size
    parts[0] = parts[0][:, :known]
    hidden = [(parts[2 * layer], parts[2 * layer + 1]) for layer in range(HIDDEN_LAYERS)]
    from_hidden, told_bias, from_yaw, output, output_bias, pitch, pitch_bias = parts[2 * HIDDEN_LAYERS:]
    return Network(standardize[:bt.FEATURE_COUNT], standardize[bt.FEATURE_COUNT:], hidden, (output, output_bias),
                   (np.concatenate([from_hidden, from_yaw], 1), told_bias), (pitch, pitch_bias), settings)


def serialize(network):
    settings = network.settings
    edges = settings.aim_edges
    if not 0 < len(edges) <= MAX_AIM_EDGES or not 0 <= settings.past_turns <= MAX_PAST_TURNS:
        raise ValueError('unsupported number of past turns or aim bins')
    if network.told[0].shape[0] > MAX_PITCH_WIDTH:
        raise ValueError('the layer that is told the yaw is too wide')
    header = bytearray(HEADER_BYTES)
    header[:8] = bt.MODEL_MAGIC
    struct.pack_into('<6I', header, 8, MODEL_VERSION, HEADER_BYTES, bt.FEATURE_VERSION, bt.FEATURE_COUNT,
                     bt.RATE_BIN_COUNT, bt.BUTTON_COUNT)
    struct.pack_into('<f3I', header, 32, settings.seconds, len(network.hidden) + 1, bt.OUTPUT_COUNT,
                     len(bt.RATE_EDGES))
    struct.pack_into(f'<{len(bt.RATE_EDGES)}f', header, 48, *bt.RATE_EDGES)
    struct.pack_into(f'<2I{len(edges)}f', header, 48 + 4 * len(bt.RATE_EDGES), settings.past_turns, len(edges), *edges)
    data = [bytes(header), network.mean.astype('<f4').tobytes(), network.scale.astype('<f4').tobytes()]
    for weights, bias in [*network.hidden, network.output, network.told, network.pitch]:
        data += [struct.pack('<2I', weights.shape[1], weights.shape[0]), weights.astype('<f4').tobytes(),
                 bias.astype('<f4').tobytes()]
    return b''.join(data)


def aim_bins(degrees, edges):
    """The bin of each angle: the middle one up to the first edge, then one more for each edge passed."""
    passed = (np.abs(degrees)[:, None] > np.asarray(edges)).sum(1)
    return len(edges) + np.where(degrees >= 0, passed, -passed)


def inputs(network, features, past):
    """What the first layer sees. past has a yaw and a pitch bin for each turn before each row, the latest
    first, and -1 from the first that is not known."""
    settings = network.settings
    rows = np.arange(len(features))
    out = np.zeros((len(features), input_count(settings)), np.float32)
    out[:, :bt.FEATURE_COUNT] = np.clip((features - network.mean) * network.scale, -MAX_SCALED, MAX_SCALED)
    offset, known = bt.FEATURE_COUNT, np.ones(len(features), bool)
    for turn in range(settings.past_turns):
        known &= past[:, 2 * turn] >= 0
        out[rows[known], offset + past[known, 2 * turn]] = 1
        out[rows[known], offset + bt.RATE_BIN_COUNT + past[known, 2 * turn + 1]] = 1
        offset += TURN_BINS
    enemy = features[:, ENEMY] > 0.5
    out[rows[enemy], offset + aim_bins(features[enemy, ENEMY_YAW] * 180, settings.aim_edges)] = 1
    offset += 2 * len(settings.aim_edges) + 1
    out[rows[enemy], offset + aim_bins(features[enemy, ENEMY_PITCH] * 90, settings.aim_edges)] = 1
    return out


def evaluate(network, features, past, yaw):
    """The logits of every row, those of the pitch as they are once the row's yaw bin is drawn."""
    values = inputs(network, features, past)
    for weights, bias in network.hidden:
        values = np.maximum(values @ weights.T + bias, 0)
    logits = values @ network.output[0].T + network.output[1]
    told = np.concatenate([values, np.eye(bt.RATE_BIN_COUNT, dtype=np.float32)[yaw]], 1)
    told = np.maximum(told @ network.told[0].T + network.told[1], 0)
    logits[:, bt.OUTPUT_PITCH:bt.OUTPUT_FORWARD] += told @ network.pitch[0].T + network.pitch[1]
    return logits


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('weights', help='the trainers\' weights')
    parser.add_argument('standardize', help='the mean and then the scale of the features')
    parser.add_argument('--output', required=True, help='model file to write')
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    try:
        data = serialize(read_weights(args.weights, args.standardize))
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    # Written beside the target and renamed, so a crash never leaves half a model.
    path = Path(args.output)
    partial = path.with_name(path.name + '.partial')
    partial.write_bytes(data)
    partial.replace(path)
    return 0


if __name__ == '__main__':
    sys.exit(main())
