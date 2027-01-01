#!/usr/bin/env python3
"""Turn the weights of a network that draws whole turns into a .bbmodel file of version 2, the kind
src/botbrain/turn_network.cpp plays. docs/bot-brain.md describes the file and how its bots play.

The trainers of these networks keep plain files of 32-bit floats: the weights, every layer by output row with
its bias after it, and the mean and the scale of the features. Neither says what the inputs after the
features are, nor how often the network decides:

    python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel
    python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel \
        --seconds 0.03125 --speeds 8 --sums 4 8 16 --shape shape.bin --habits habits.f32 --habit-features 14 300 328

--shape is for a network that is told of places (tools/botbrain_places.py) and gives the small networks for maps
without a table; --habits has a row for each person whose ways a bot may have for a life; --plan has the numbers by
which the coordinator goes by where its bots went, which it does with such a model alone.
"""
import argparse
from collections import namedtuple
from pathlib import Path
import struct
import sys

import botbrain_places as places
import botbrain_train as bt

np = bt.np
MODEL_VERSION, HEADER_BYTES = 2, 256
# What the trainers built the inputs from: a decision each so many seconds, so many turns before it, and the
# edges in degrees between the bins of the nearest enemy's angles.
DECISION_SECONDS, PAST_TURNS = 0.04, 3
AIM_EDGES = 0.25, 0.5, 1.0, 1.5, 2.5, 4.0, 6.0, 10.0, 16.0, 30.0, 60.0, 120.0
MAX_PAST_TURNS, MAX_AIM_EDGES, MAX_PITCH_WIDTH, MAX_TURN_SUMS = 16, 32, 512, 8
# No slower than twice the 1/32 s of the features' clock, the longest time that a network is told of.
MIN_SECONDS, MAX_SECONDS = 0.01, 0.0625
MAX_HABITS, MAX_HABIT_ROWS, PLAN_SIZE = 8, 65536, 15
HIDDEN_LAYERS, WIDTH, PITCH_WIDTH = 3, 512, 64
TURN_BINS = 2 * bt.RATE_BIN_COUNT
MAX_SCALED = 30.0
# The first player slot, that of the nearest enemy, and its angles, as in src/botbrain/features.h.
ENEMY, ENEMY_YAW, ENEMY_PITCH = 157, 165, 166
# How the trainers scaled the speeds and the sums, see log_speed.
SLOW, LOG_SCALE, SUM_SCALE = 5.0, 0.5, 2.0

# speeds: of how many turns before it a decision is told the log speeds. sums: over how many turns before it, each
# time, it is told how far the view came. places: whether it is told of the place it is at.
Settings = namedtuple('Settings', 'seconds past_turns aim_edges speeds sums places',
                      defaults=(DECISION_SECONDS, PAST_TURNS, AIM_EDGES, 0, (), False))
# People's habits: which features they set, and a row of values for each person.
Habits = namedtuple('Habits', 'features rows')
# Weights by output row and bias of each layer; told has the yaw bins as its last inputs. shape: the layers of the two
# networks for places without a table. habits and plan: none, or what a bot and its coordinator go by.
Network = namedtuple('Network', 'mean scale hidden output told pitch settings shape habits plan', defaults=(None,) * 3)


def input_count(settings):
    return (bt.FEATURE_COUNT + settings.past_turns * TURN_BINS + 2 * (2 * len(settings.aim_edges) + 1)
            + 2 * (settings.speeds + len(settings.sums)) + places.PLACE_INPUTS * settings.places)


def read_floats(path):
    data = Path(path).read_bytes()
    if len(data) % 4:
        raise ValueError(f'{path}: not a file of 32-bit floats')
    values = np.frombuffer(data, '<f4')
    if not np.isfinite(values).all():
        raise ValueError(f'{path}: holds values that are not finite')
    return values


def read_weights(weights_path, standardize_path, settings=Settings(), width=WIDTH, pitch_width=PITCH_WIDTH):
    """A network from the trainers' files, which must have the inputs that the settings say."""
    values, standardize = read_floats(weights_path), read_floats(standardize_path)
    if len(standardize) != 2 * bt.FEATURE_COUNT:
        raise ValueError(f'{standardize_path}: not the mean and scale of {bt.FEATURE_COUNT} features')
    bins, known = bt.RATE_BIN_COUNT, input_count(settings)
    fixed = [(width,), *[(width, width), (width,)] * (HIDDEN_LAYERS - 1), (pitch_width, width), (pitch_width,),
             (pitch_width, bins), (bt.OUTPUT_COUNT, width), (bt.OUTPUT_COUNT,), (bins, pitch_width), (bins,)]
    first, spare = divmod(len(values) - sum(int(np.prod(shape)) for shape in fixed), width)
    if spare or first != known:
        has = '' if spare or first <= 0 else f' but of {first}: the speeds, the sums or the places differ'
        raise ValueError(f'{weights_path}: not the weights of a network of {known} inputs{has}')
    parts, offset = [], 0
    for shape in [(width, known), *fixed]:
        size = int(np.prod(shape))
        parts.append(values[offset:offset + size].reshape(shape))
        offset += size
    hidden = [(parts[2 * layer], parts[2 * layer + 1]) for layer in range(HIDDEN_LAYERS)]
    from_hidden, told_bias, from_yaw, output, output_bias, pitch, pitch_bias = parts[2 * HIDDEN_LAYERS:]
    return Network(standardize[:bt.FEATURE_COUNT], standardize[bt.FEATURE_COUNT:], hidden, (output, output_bias),
                   (np.concatenate([from_hidden, from_yaw], 1), told_bias), (pitch, pitch_bias), settings)


def read_habits(path, features):
    values = read_floats(path)
    if not features or not len(values) or len(values) % len(features):
        raise ValueError(f'{path}: not rows of {len(features)} habits')
    return Habits(tuple(features), values.reshape(-1, len(features)))


def read_plan(path):
    values = read_floats(path)
    if len(values) != PLAN_SIZE:
        raise ValueError(f'{path}: not the {PLAN_SIZE} numbers of a plan')
    return values


def serialize(network):
    settings = network.settings
    edges = settings.aim_edges
    if not 0 < len(edges) <= MAX_AIM_EDGES or not 0 <= settings.past_turns <= MAX_PAST_TURNS:
        raise ValueError('unsupported number of past turns or aim bins')
    sums = settings.sums
    if not 0 <= settings.speeds <= MAX_PAST_TURNS or len(sums) > MAX_TURN_SUMS:
        raise ValueError('unsupported number of speeds or sums')
    if any(not before < after <= MAX_PAST_TURNS for before, after in zip((0, *sums), sums)):
        raise ValueError(f'the lengths of the sums do not rise from 1 to at most {MAX_PAST_TURNS}')
    if not MIN_SECONDS <= settings.seconds <= MAX_SECONDS:
        raise ValueError(f'the time between decisions is not {MIN_SECONDS} to {MAX_SECONDS} s')
    if network.told[0].shape[0] > MAX_PITCH_WIDTH:
        raise ValueError('the layer that is told the yaw is too wide')
    if settings.places != (network.shape is not None):
        raise ValueError('a network that is told of places needs the networks of their shape, and only such a one')
    habits, plan = network.habits, network.plan
    if habits:
        rising = all(before < after for before, after in zip((-1, *habits.features), (*habits.features,
                                                                                      bt.FEATURE_COUNT)))
        if not rising or not 0 < len(habits.features) <= MAX_HABITS or not 0 < len(habits.rows) <= MAX_HABIT_ROWS:
            raise ValueError('unsupported features or number of habits')
    header = bytearray(HEADER_BYTES)
    header[:8] = bt.MODEL_MAGIC
    struct.pack_into('<6I', header, 8, MODEL_VERSION, HEADER_BYTES, bt.FEATURE_VERSION, bt.FEATURE_COUNT,
                     bt.RATE_BIN_COUNT, bt.BUTTON_COUNT)
    struct.pack_into('<f3I', header, 32, settings.seconds, len(network.hidden) + 1, bt.OUTPUT_COUNT,
                     len(bt.RATE_EDGES))
    struct.pack_into(f'<{len(bt.RATE_EDGES)}f', header, 48, *bt.RATE_EDGES)
    told = struct.pack(f'<2I{len(edges)}f', settings.past_turns, len(edges), *edges)
    # A file without any of these has 0 there, and so does what follows the last one that it has.
    further = settings.places or habits or plan is not None
    if settings.speeds or sums or further:
        told += struct.pack(f'<{2 + len(sums)}I', settings.speeds, len(sums), *sums)
    if further:
        features, rows = habits or ((), ())
        told += struct.pack(f'<{4 + len(features)}I', places.PLACE_INPUTS * settings.places, len(features), *features,
                            len(rows), 0 if plan is None else PLAN_SIZE)
    offset = 48 + 4 * len(bt.RATE_EDGES)
    if offset + len(told) > HEADER_BYTES:
        raise ValueError('the header has no room for so many aim bins, sums and habits')
    header[offset:offset + len(told)] = told
    data = [bytes(header), network.mean.astype('<f4').tobytes(), network.scale.astype('<f4').tobytes()]
    for weights, bias in [*network.hidden, network.output, network.told, network.pitch,
                          *[layer for layers in network.shape or () for layer in layers]]:
        data += [struct.pack('<2I', weights.shape[1], weights.shape[0]), weights.astype('<f4').tobytes(),
                 bias.astype('<f4').tobytes()]
    if habits:
        data.append(habits.rows.astype('<f4').tobytes())
    if plan is not None:
        data.append(plan.astype('<f4').tobytes())
    return b''.join(data)


def aim_bins(degrees, edges):
    """The bin of each angle: the middle one up to the first edge, then one more for each edge passed."""
    passed = (np.abs(degrees)[:, None] > np.asarray(edges)).sum(1)
    return len(edges) + np.where(degrees >= 0, passed, -passed)


def log_speed(degrees):
    """A rate or an angle so that slow turns differ as much as fast ones, rounded as the trainers kept it."""
    degrees = np.asarray(degrees, np.float32)
    return (np.copysign(np.log1p(np.abs(degrees) / np.float32(SLOW)), degrees) * np.float32(LOG_SCALE)).astype('<f2')


def inputs(network, features, past, turned=None, table=None):
    """What the first layer sees. past has a yaw and a pitch bin for each turn before each row, the latest
    first, and -1 from the first that is not known. turned, of a network with speeds or sums, has the yaw and the
    pitch rate and the seconds of each of the MAX_PAST_TURNS turns before each row, 0 where none is known. table is
    the places.Table of a map that has one."""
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
    offset += 2 * len(settings.aim_edges) + 1
    if settings.speeds or settings.sums:
        turned = np.asarray(turned, np.float32)
        for angle in range(2):
            out[:, offset:offset + settings.speeds] = log_speed(turned[:, :settings.speeds, angle])
            offset += settings.speeds
        ways = turned[:, :, :2] * turned[:, :, 2:]
        for length in settings.sums:
            out[:, offset:offset + 2] = log_speed(ways[:, :length].sum(1) * np.float32(SUM_SCALE))
            offset += 2
    if settings.places:
        out[:, offset:] = (places.by_table(table, features) if table else
                           places.by_shape(network.shape, features))
    return out


def evaluate(network, features, past, yaw, turned=None, table=None):
    """The logits of every row, those of the pitch as they are once the row's yaw bin is drawn."""
    values = inputs(network, features, past, turned, table)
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
    parser.add_argument('--seconds', type=float, default=DECISION_SECONDS,
                        help='from one decision to the next, by default %(default)s')
    parser.add_argument('--speeds', type=int, default=0, metavar='TURNS',
                        help='the network is told how fast its last so many turns were')
    parser.add_argument('--sums', type=int, nargs='+', default=(), metavar='TURNS',
                        help='and how far the view came in its last so many')
    parser.add_argument('--shape', help='the networks for places without a table, of a network told of places')
    parser.add_argument('--habits', help='a row of 32-bit floats for each person whose habits a bot may have')
    parser.add_argument('--habit-features', type=int, nargs='+', default=(), metavar='FEATURE',
                        help='the features that hold them, by number')
    parser.add_argument('--plan', help=f'{PLAN_SIZE} numbers for a coordinator that goes by where its bots went')
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    try:
        settings = Settings(seconds=args.seconds, speeds=args.speeds, sums=tuple(args.sums),
                            places=args.shape is not None)
        network = read_weights(args.weights, args.standardize, settings)
        if args.shape:
            network = network._replace(shape=places.read_shape(args.shape))
        if args.habits or args.habit_features:
            if not args.habits:
                raise ValueError('--habit-features needs --habits')
            network = network._replace(habits=read_habits(args.habits, args.habit_features))
        if args.plan:
            network = network._replace(plan=read_plan(args.plan))
        data = serialize(network)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    places.write(Path(args.output), data)
    return 0


if __name__ == '__main__':
    sys.exit(main())
