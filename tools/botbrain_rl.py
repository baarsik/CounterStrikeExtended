#!/usr/bin/env python3
"""Fine-tune a bot brain policy on what came of its decisions in play.

Servers with bot_brain_rollout set record every decision of their learned
bots to .bbroll files: the features, what the sampling biases added to the
model's logits, what was drawn, the rewards the game credited and which parts
of the command the host replaced (docs/bot-brain.md). This script runs one
iteration of proximal policy optimisation over such files: it fits a value
network to the returns, then moves the policy toward decisions that did better
than expected, clipped to stay near the policy that played and held near a
reference policy, the one learned from demos, by a KL penalty, so bots keep
playing like the players they learned from while they learn to win fights.
With --humans, a discriminator learns to tell the bots' play from players'
in demos, from what a spectator sees of it, and its verdict joins the reward,
so bots keep to the states players are seen in as well as their choices.
With --rates, the policy's chances to start, stop and turn back are moved to
people's after that (tools/botbrain_rates.py). With --key-reference, the
movement keys in and just after fights are held near another policy's.

    python3 tools/botbrain_rl.py --policy current.bbmodel --reference demos.bbmodel \\
        --state state.npz --output next.bbmodel rollouts/
"""
import argparse
import functools
from pathlib import Path
import struct
import sys
import time
import types

# The trainer beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as bt  # noqa: E402

np = bt.np

ROLLOUT_MAGIC = b'BBROLL\0\0'
ROLLOUT_VERSION = 1
ROLLOUT_HEADER_BYTES = 64

# RolloutRecord::flags and bb_part, as in src/botbrain/rollout.h and botbrain.h.
FLAG_END = 1
FLAG_FIRE_HELD = 2
PART_VIEW = 1
PART_MOVE = 2
PART_FIRE = 4
PART_BUTTONS = 8

# Button bits, in action order.
BUTTON_ATTACK = 0
BUTTON_ATTACK2 = 1
BUTTON_JUMP = 2
BUTTON_DUCK = 3
BUTTON_RELOAD = 4
BUTTON_USE = 5

# Each group's decisions share one clipped probability ratio. The second
# attack button is never the policy's: the host runs it.
GROUPS = ('view', 'move', 'fire', 'buttons')
BUTTON_GROUPS = {BUTTON_ATTACK: 'fire', BUTTON_JUMP: 'move', BUTTON_DUCK: 'move', BUTTON_RELOAD: 'buttons',
                 BUTTON_USE: 'buttons'}


# Features a spectator sees of a player's own play, for the discriminator:
# the motion of the body, the pitch of the view, the movement and turning of
# the decision before, the distances to walls and drops around, and whether
# the nearest enemy is known and in sight. Offsets as in src/botbrain/features.h;
# the decision interval of demos and whether they had one before are left
# out, as are fire and the other buttons, which depend on what the bot fights.
SELF_MOTION_FEATURES = 8               # vel_fwd, vel_left, vel_up, speed, on_ground, ducking, on_ladder, in_water
SELF_PITCH = 45                        # self.pitch, after health, armor, team, weapons and the clip
PREVIOUS_STYLE = (2, 3, 4, 5, 6, 9, 10, 13, 14, 16, 17)  # turn rates, keys, walk, jump, duck, holds but fire's
GEOMETRY_OFFSET = bt.PREVIOUS_ACTION_OFFSET + bt.PREVIOUS_ACTION_FEATURES
GEOMETRY_FEATURES = 2 * 16 + 2 + 8     # eye and waist rays, ground, ceiling, drops
NAVIGATION_FEATURES = 1 + 4 * 8
INTENT_FEATURES = 1 + 8
PLAYER_OFFSET = GEOMETRY_OFFSET + GEOMETRY_FEATURES + NAVIGATION_FEATURES + INTENT_FEATURES
PLAYER_SLOTS = 9
PLAYER_SLOT_FEATURES = 18 + 10
THREAT_FEATURES = 1 + 3 * 8
ENEMY_PRESENT = PLAYER_OFFSET
ENEMY_VISIBLE = PLAYER_OFFSET + 1
STYLE_FEATURES = np.array([*range(SELF_MOTION_FEATURES), SELF_PITCH,
                           *(bt.PREVIOUS_ACTION_OFFSET + index for index in PREVIOUS_STYLE),
                           *range(GEOMETRY_OFFSET, GEOMETRY_OFFSET + GEOMETRY_FEATURES),
                           ENEMY_PRESENT, ENEMY_VISIBLE]) if np is not None else None
# With --style-visible the discriminator sees only what a spectator does:
# not the keys, walk and how long they were held, which the adapter's rules
# replace while the policy's choice stays in the features, so rule-moved bots
# showed as running with no key pressed; the motion they make stays in.
PREVIOUS_VISIBLE = (2, 3, 9, 10, 16, 17)  # turn rates, jump, duck, how long duck and turn were held
STYLE_VISIBLE_FEATURES = np.array([*range(SELF_MOTION_FEATURES), SELF_PITCH,
                                   *(bt.PREVIOUS_ACTION_OFFSET + index for index in PREVIOUS_VISIBLE),
                                   *range(GEOMETRY_OFFSET, GEOMETRY_OFFSET + GEOMETRY_FEATURES),
                                   ENEMY_PRESENT, ENEMY_VISIBLE]) if np is not None else None
# What the discriminator also sees of the play before a decision, with
# --style-seconds: means over the last decisions of the body's motion and of
# the turning, keys, jumps and ducks chosen, and of how fast the view turned.
# A single decision shows a key held or a jump; a window shows how often
# players jump, how long they hold keys and how far they turn one way.
HISTORY_MOTION_FEATURES = 6            # vel_fwd, vel_left, vel_up, speed, on_ground, ducking
HISTORY_TURN_RATES = 2                 # the first two of PREVIOUS_STYLE: yaw and pitch rate
HISTORY_COLUMNS = np.array([*range(HISTORY_MOTION_FEATURES),
                            *(bt.PREVIOUS_ACTION_OFFSET + index for index in PREVIOUS_STYLE)]) if np is not None else None
HISTORY_VISIBLE_COLUMNS = np.array([*range(HISTORY_MOTION_FEATURES),
                                    *(bt.PREVIOUS_ACTION_OFFSET + index for index in PREVIOUS_VISIBLE)]) \
    if np is not None else None
HISTORY_TURNS = np.arange(HISTORY_MOTION_FEATURES, HISTORY_MOTION_FEATURES + HISTORY_TURN_RATES) \
    if np is not None else None
# And, seeing only what a spectator does, how sharply the body's motion
# changes: players hold a pace, bots moved by rule stopped and started, the
# speed of their 2 s of play twice as spread as players'.
HISTORY_CHANGES = 3                    # changes per second of vel_fwd, vel_left and speed
HISTORY_SHORT_SHARE = 4                # the short window is a quarter of the long one
MAX_RUN_GAP = 0.25                     # seconds without a decision that end a run of play
MIN_CHANGE_STEP = 1.0 / 64.0           # seconds; bounds a change per second across decisions logged close
HUMAN_CHUNK = 96                       # demo decisions read at a time: 4 to 6 s of play
# With --style-counts, how often in the last seconds the view turned back and
# the forward and side keys were let go, pressed again and turned round.
# Demos hold a decision every 0.044 s and bots make one every 0.031 s: seen at
# every decision, bots turned their view back 90 times a minute, but 73 in the
# same play as a demo would hold it, and a discriminator told the two apart
# (AUC 0.65). So both are looked at every COUNT_LOOK seconds, by one clock.
COUNT_LOOK = 1.0 / 20.0                # seconds; as often as nearly all demos hold a decision
COUNT_TICK_SLACK = 0.01                # of COUNT_LOOK: above the rounding of times that demos store in 32 bits
COUNT_WINDOWS = (0.5, 2.0)             # seconds before a decision
COUNT_ANSWER = 0.5                     # seconds at rest after which a change back answers nothing
STYLE_RATE_SCALE = 360.0               # degrees a second for a turn rate of 1 in the features
COUNT_TURN = 0.5                       # degrees between looks; less is no turn, but a hand at rest
COUNT_KINDS = ('view turned back', 'forward let go', 'forward again', 'forward turned round', 'side let go',
               'side again', 'side turned round')
# The first change in the longest window may answer a key let go this long before it, and a turn takes two looks.
COUNT_HISTORY = COUNT_WINDOWS[-1] + COUNT_ANSWER + COUNT_LOOK
COUNT_HUMAN_CHUNK = 192                # demo decisions read at a time with counts: 6 to 12 s of play


# With --key-reference: the heads it holds, and how far apart players' decisions are in demos on average, which is the
# time that the chances of a policy learned from them are for.
KEY_COLUMNS = np.arange(bt.OUTPUT_FORWARD, bt.OUTPUT_SIDE + bt.MOVE_CLASS_COUNT) if np is not None else None
DEMO_SECONDS = 0.044


def rollout_dtype():
    return np.dtype([
        ('episode', '<u4'), ('time', '<f4'), ('reward', '<f4'), ('temperature', '<f4'),
        ('yaw_bin', 'u1'), ('pitch_bin', 'u1'), ('forward', 'u1'), ('side', 'u1'), ('walk', 'u1'),
        ('buttons', 'u1'), ('flags', 'u1'), ('overruled', 'u1'),
        ('features', '<f2', (bt.FEATURE_COUNT,)), ('offsets', '<f2', (bt.OUTPUT_COUNT,)),
    ])


def check_rollout_header(path, data):
    if len(data) < ROLLOUT_HEADER_BYTES or data[:8] != ROLLOUT_MAGIC:
        raise ValueError(f'{path}: not a rollout file')
    version, header_bytes, feature_version, feature_count, output_count, record_bytes = struct.unpack_from(
        '<6I', data, 8)
    dtype = rollout_dtype()
    if (version != ROLLOUT_VERSION or header_bytes != ROLLOUT_HEADER_BYTES or feature_version != bt.FEATURE_VERSION
            or feature_count != bt.FEATURE_COUNT or output_count != bt.OUTPUT_COUNT
            or record_bytes != dtype.itemsize):
        raise ValueError(f'{path}: rollout of another version or other features')


def read_rollout(path):
    """The records of one rollout file; a record cut short by a server that
    was stopped is dropped."""
    data = Path(path).read_bytes()
    check_rollout_header(path, data)
    dtype = rollout_dtype()
    count = (len(data) - ROLLOUT_HEADER_BYTES) // dtype.itemsize
    return np.frombuffer(data, dtype, count, ROLLOUT_HEADER_BYTES).copy()


def map_rollout(path):
    """The same records mapped from disk, for a reader that wants few of them."""
    with open(path, 'rb') as stream:
        check_rollout_header(path, stream.read(ROLLOUT_HEADER_BYTES))
    dtype = rollout_dtype()
    count = (Path(path).stat().st_size - ROLLOUT_HEADER_BYTES) // dtype.itemsize
    return (np.memmap(path, dtype=dtype, mode='r', offset=ROLLOUT_HEADER_BYTES, shape=(count,)) if count
            else np.zeros(0, dtype))


def read_rollouts(paths, log=print):
    """Records of every file, each episode's in order, with a key that tells
    episodes of different files apart."""
    parts = []
    keys = []
    for index, path in enumerate(paths):
        records = read_rollout(path)
        parts.append(records)
        keys.append((np.uint64(index) << np.uint64(32)) | records['episode'].astype(np.uint64))
    if not parts:
        raise ValueError('no rollout records')
    records = np.concatenate(parts)
    key = np.concatenate(keys)
    order = np.lexsort((records['time'], key))
    log(f'{len(records)} decisions in {len(np.unique(key))} episodes from {len(parts)} file(s)')
    return records[order], key[order]


def expand_rollout_paths(inputs):
    paths = []
    for item in inputs:
        path = Path(item)
        paths.extend(sorted(path.rglob('*.bbroll')) if path.is_dir() else [path])
    return paths


def masks(records):
    """Per decision, whether each of its parts was the policy's."""
    overruled = records['overruled']
    view = (overruled & PART_VIEW) == 0
    move = (overruled & PART_MOVE) == 0
    fire = ((overruled & PART_FIRE) == 0) & ((records['flags'] & FLAG_FIRE_HELD) == 0)
    buttons = (overruled & PART_BUTTONS) == 0
    return {'view': view, 'move': move, 'fire': fire, 'buttons': buttons}


def advantages(values, rewards, key, ends, gamma, lam):
    """Generalized advantage estimates and the returns the value network
    learns. An episode cut short without its end takes its last value as
    what would have followed."""
    count = len(values)
    same_next = np.zeros(count, bool)
    same_next[:-1] = key[1:] == key[:-1]
    following = np.where(same_next, np.roll(values, -1), values)
    following = np.where(ends, 0.0, following)
    deltas = rewards + gamma * following - values
    carry = np.where(same_next & ~ends, gamma * lam, 0.0)
    result = np.zeros(count, np.float64)
    running = 0.0
    for index in range(count - 1, -1, -1):
        running = deltas[index] + carry[index] * running
        result[index] = running
    return result, result + values


def log_softmax(values):
    shifted = values - values.max(axis=-1, keepdims=True)
    return shifted - np.log(np.exp(shifted).sum(axis=-1, keepdims=True))


def log_sigmoid(values):
    return -np.logaddexp(0.0, -values)


def sigmoid(values):
    return 0.5 * (1.0 + np.tanh(0.5 * values))


class Heads:
    """The distributions a batch of decisions drew from: the network's logits
    plus the recorded offsets, the view, key and walk logits divided by the
    temperature, the buttons drawn as learned. All heads and flags are computed
    at once: many small calls of numpy keep threads waiting for each other."""

    CATEGORICAL = (('yaw_bin', bt.OUTPUT_YAW, bt.RATE_BIN_COUNT, 'view'),
                   ('pitch_bin', bt.OUTPUT_PITCH, bt.RATE_BIN_COUNT, 'view'),
                   ('forward', bt.OUTPUT_FORWARD, bt.MOVE_CLASS_COUNT, 'move'),
                   ('side', bt.OUTPUT_SIDE, bt.MOVE_CLASS_COUNT, 'move'))

    def __init__(self, logits, offsets, temperature):
        self.scale = np.ones_like(logits)
        self.scale[:, :bt.OUTPUT_BUTTONS] = 1.0 / temperature[:, None]
        self.values = (logits + offsets) * self.scale

    @functools.cached_property
    def classes(self):
        return class_logs(self.values)

    def log_probabilities(self, records, mask):
        """Per group, the log probability of what was drawn, over the parts
        that were the policy's, and its gradient with respect to the scaled
        logits for each group."""
        rows = np.arange(len(records))[:, None]
        chosen = np.stack([start + records[name].astype(np.int64) for name, start, _, _ in self.CATEGORICAL], axis=1)
        drawn = np.stack([records['walk'], *((records['buttons'] >> button) & 1 for button in BUTTON_GROUPS)], axis=1)
        flags = self.values[:, DRAWN_FLAGS]
        logs = np.concatenate([self.classes[rows, chosen], log_sigmoid(np.where(drawn, flags, -flags))], axis=1)
        slope = np.zeros_like(self.values)
        slope[:, CLASSES] = -np.exp(self.classes)
        slope[rows, chosen] += 1.0
        slope[:, DRAWN_FLAGS] = drawn - sigmoid(flags)
        log_prob, gradient = {}, {}
        for number, group in enumerate(GROUPS):
            log_prob[group] = logs[:, OUTPUT_GROUP[FIRST_OUTPUTS] == number].sum(axis=1) * mask[group]
            gradient[group] = slope * (mask[group][:, None] & (OUTPUT_GROUP == number))
        return log_prob, gradient

    def kl_by_part(self, reference):
        """KL divergence from the reference's distributions to these, per
        decision for each head and flag by its first output, and its gradient
        with respect to the scaled logits. The second attack button is left
        out."""
        gradient = np.zeros_like(self.values)
        difference = self.classes - reference.classes
        probability = np.exp(self.classes)
        heads = np.add.reduceat(probability * difference, HEAD_STARTS, axis=1)
        gradient[:, CLASSES] = probability * (difference - heads[:, HEAD_OF_CLASS])
        own, other = self.values[:, DRAWN_FLAGS], reference.values[:, DRAWN_FLAGS]
        probability = sigmoid(own)
        flags = (probability * (log_sigmoid(own) - log_sigmoid(other))
                 + (1.0 - probability) * (log_sigmoid(-own) - log_sigmoid(-other)))
        gradient[:, DRAWN_FLAGS] = probability * (1.0 - probability) * (own - other)
        return dict(zip(FIRST_OUTPUTS.tolist(), np.concatenate([heads, flags], axis=1).T)), gradient

    def kl(self, reference):
        """The same summed over the parts."""
        parts, gradient = self.kl_by_part(reference)
        return sum(parts.values()), gradient

    def view_kl(self, reference):
        """The part of kl that is the view's."""
        view = slice(bt.OUTPUT_YAW, bt.OUTPUT_FORWARD)
        own = self.classes[:, view]
        return (np.exp(own) * (own - reference.classes[:, view])).sum(axis=1)

    def penalty(self, reference, weight, held=None, key_weight=0.0):
        """The KL that the weight goes with, that of the movement keys of the
        decisions held, which goes with key_weight instead, and the gradient
        of both, weighted."""
        parts, gradient = self.kl_by_part(reference)
        total = sum(parts.values())
        keys = np.zeros(len(total))
        if held is None or not held.any():
            return total, keys, weight * gradient
        keys[held] = (parts[bt.OUTPUT_FORWARD] + parts[bt.OUTPUT_SIDE])[held]
        weights = np.full(gradient.shape, weight)
        weights[np.ix_(held, KEY_COLUMNS)] = key_weight
        return total - keys, keys, weights * gradient


# The heads' classes come first among the outputs, then the flags. Of those the policy draws all but the second attack.
CLASSES = slice(bt.OUTPUT_YAW, bt.OUTPUT_WALK)
if np is not None:
    HEAD_STARTS = np.array([start for _, start, _, _ in Heads.CATEGORICAL])
    HEAD_OF_CLASS = np.repeat(np.arange(len(HEAD_STARTS)), [size for _, _, size, _ in Heads.CATEGORICAL])
    DRAWN_FLAGS = np.array([bt.OUTPUT_WALK, *(bt.OUTPUT_BUTTONS + button for button in BUTTON_GROUPS)])
    FIRST_OUTPUTS = np.concatenate([HEAD_STARTS, DRAWN_FLAGS])
    # The group of every output, the second attack among the buttons.
    OUTPUT_GROUP = np.array([GROUPS.index(group) for group in (
        *(group for _, _, size, group in Heads.CATEGORICAL for _ in range(size)), 'move',
        *(BUTTON_GROUPS.get(button, 'buttons') for button in range(bt.BUTTON_COUNT)))])


def class_logs(values):
    """The log probabilities of all CLASSES by outputs, those of two heads of one size at a time."""
    result = np.empty((len(values), bt.OUTPUT_WALK), values.dtype)
    for _, start, size, _ in Heads.CATEGORICAL[::2]:
        pair = slice(start, start + 2 * size)
        result[:, pair] = log_softmax(values[:, pair].reshape(len(values), 2, size)).reshape(len(values), 2 * size)
    return result


class Adam:
    def __init__(self, parameters, rate):
        self.parameters = parameters
        self.rate = rate
        self.first = [np.zeros_like(value) for value in parameters]
        self.second = [np.zeros_like(value) for value in parameters]
        self.step = 0

    def update(self, gradients, max_norm=None):
        beta1, beta2, epsilon = 0.9, 0.999, 1e-8
        if max_norm is not None:
            norm = np.sqrt(sum(float((grad * grad).sum()) for grad in gradients))
            if norm > max_norm:
                gradients = [grad * (max_norm / norm) for grad in gradients]
        self.step += 1
        for index, grad in enumerate(gradients):
            self.first[index] = beta1 * self.first[index] + (1.0 - beta1) * grad
            self.second[index] = beta2 * self.second[index] + (1.0 - beta2) * grad * grad
            corrected = self.first[index] / (1.0 - beta1 ** self.step)
            spread = self.second[index] / (1.0 - beta2 ** self.step)
            self.parameters[index] -= (self.rate * corrected / (np.sqrt(spread) + epsilon)).astype(np.float32)


def value_network(hidden, rng):
    return bt.Network([bt.FEATURE_COUNT, *hidden, 1], rng)


def predict(network, standardize, features, batch=16384):
    out = np.zeros(len(features))

    def fill(start):
        out[start:start + batch] = network.forward(standardize(features[start:start + batch]))[-1][:, 0]

    bt.spread(fill, range(0, len(features), batch))
    return out


def fit_values(network, standardize, features, targets, epochs, batch, rate, rng, log):
    optimizer = Adam(network.parameters(), rate)
    for epoch in range(epochs):
        order = rng.permutation(len(features))
        total = 0.0
        for start in range(0, len(order), batch):
            index = np.sort(order[start:start + batch])

            def learn(rows):
                activations = network.forward(standardize(features[rows]))
                error = activations[-1][:, 0] - targets[rows]
                return (network.backward(activations, (error / len(index))[:, None].astype(np.float32)),
                        float((error * error).sum()))

            gradients, squares = bt.add_parts(learn, index)
            total += squares
            optimizer.update(gradients)
        log(f'value epoch {epoch + 1}: mean squared error {total / len(order):.4f}')


def save_state(path, value, kl_weight, style=None):
    arrays = {f'w{index}': weights for index, weights in enumerate(value.weights)}
    arrays.update({f'b{index}': bias for index, bias in enumerate(value.biases)})
    if style is not None:
        arrays.update({f'style_w{index}': weights for index, weights in enumerate(style.network.weights)})
        arrays.update({f'style_b{index}': bias for index, bias in enumerate(style.network.biases)})
        arrays.update(style_layers=np.int64(len(style.network.weights)), style_mean=style.standardize.mean,
                      style_scale=style.standardize.scale)
    partial = Path(str(path) + '.partial.npz')
    np.savez(partial, kl_weight=np.float64(kl_weight), layers=np.int64(len(value.weights)), **arrays)
    partial.replace(path)


def load_network(data, prefix, layers):
    network = bt.Network.__new__(bt.Network)
    network.weights = [data[f'{prefix}w{index}'].astype(np.float32) for index in range(layers)]
    network.biases = [data[f'{prefix}b{index}'].astype(np.float32) for index in range(layers)]
    return network


def load_state(path):
    """The value network, the KL weight and the discriminator, None if the
    state has none."""
    with np.load(path) as data:
        value = load_network(data, '', int(data['layers']))
        style = None
        if 'style_layers' in data:
            style = Style(load_network(data, 'style_', int(data['style_layers'])),
                          bt.Standardizer(data['style_mean'], data['style_scale']))
        return value, float(data['kl_weight']), style


class Style:
    """A discriminator of the bots' play from players': the logit that the
    STYLE_FEATURES of a decision are a player's."""

    def __init__(self, network, standardize):
        self.network = network
        self.standardize = standardize

    @classmethod
    def create(cls, human_rows, hidden, rng):
        mean = human_rows.astype(np.float64).mean(axis=0)
        std = human_rows.astype(np.float64).std(axis=0)
        scale = np.where(std < bt.CONSTANT_FEATURE_STD, 0.0, 1.0 / np.maximum(std, bt.MIN_FEATURE_STD))
        return cls(bt.Network([human_rows.shape[1], *hidden, 1], rng), bt.Standardizer(mean, scale))

    def logits(self, rows):
        return predict(self.network, self.standardize, rows)

    def fit(self, human_rows, bot_rows, epochs, batch, rate, rng, log):
        rows = np.concatenate([human_rows, bot_rows])
        labels = np.concatenate([np.ones(len(human_rows)), np.zeros(len(bot_rows))])
        optimizer = Adam(self.network.parameters(), rate)
        for epoch in range(epochs):
            order = rng.permutation(len(rows))
            total = 0.0
            for start in range(0, len(order), batch):
                index = np.sort(order[start:start + batch])

                def learn(part):
                    activations = self.network.forward(self.standardize(rows[part]))
                    logit = activations[-1][:, 0].astype(np.float64)
                    target = labels[part]
                    gradient = (sigmoid(logit) - target) / len(index)
                    return (self.network.backward(activations, gradient[:, None].astype(np.float32)),
                            float((np.logaddexp(0.0, logit) - target * logit).sum()))

                gradients, entropy = bt.add_parts(learn, index)
                total += entropy
                optimizer.update(gradients)
            log(f'style epoch {epoch + 1}: cross entropy {total / len(order):.4f}')


def area_under_curve(positive, negative):
    """The chance that a random positive scores above a random negative."""
    scores = np.concatenate([positive, negative])
    ranks = np.empty(len(scores))
    ranks[np.argsort(scores, kind='stable')] = np.arange(1, len(scores) + 1)
    return (ranks[:len(positive)].sum() - len(positive) * (len(positive) + 1) / 2.0) / (
        len(positive) * len(negative))


def style_windows(seconds):
    """The windows, in seconds, that the discriminator's history covers."""
    return (seconds / HISTORY_SHORT_SHARE, seconds) if seconds > 0.0 else ()


def style_columns(visible):
    return (STYLE_VISIBLE_FEATURES, HISTORY_VISIBLE_COLUMNS) if visible else (STYLE_FEATURES, HISTORY_COLUMNS)


def style_width(seconds, visible=False, counts=False):
    current, history = style_columns(visible)
    changes = HISTORY_CHANGES if visible else 0
    return (len(current) + len(style_windows(seconds)) * (len(history) + len(HISTORY_TURNS) + changes + 1)
            + (len(COUNT_WINDOWS) * len(COUNT_KINDS) + 1 if counts else 0))


def style_history(seconds, counts):
    """The seconds of play before a decision that the discriminator needs to judge it."""
    return max(seconds, COUNT_HISTORY if counts else 0.0)


def window_starts(clock, start, length):
    """The first decision of each one's last length seconds within its run."""
    return np.maximum(np.searchsorted(clock, clock - length, side='right'), start)


def answers(state, time, first):
    """Which looks at a state of -1, 0 or 1 find it let go, back at what it was before a rest of at most COUNT_ANSWER
    seconds, and turned round, straight or after such a rest. first is each look's first of its run."""
    count = len(state)
    index = np.arange(count)
    # The last look before this one that found it held, before the run where there is none.
    held = np.concatenate([[-1], np.maximum.accumulate(np.where(state != 0, index, -1))])[:count]
    known = held >= first
    before = np.where(known, state[held], 0)
    rest = time - time[np.minimum(held + 1, count - 1)]
    begins = known & (state != 0) & (rest <= COUNT_ANSWER)
    let_go = known & (state == 0) & (held == index - 1)
    return let_go, begins & (state == before) & (held < index - 1), begins & (state != before)


def change_counts(features, time, start, clock):
    """For each of COUNT_WINDOWS, how often a second each of COUNT_KINDS happened before each decision, the keys and
    turning being those chosen. start and clock are style_rows'."""
    count = len(time)
    index = np.arange(count)
    elapsed = time - time[start]
    look = np.floor(elapsed / COUNT_LOOK + COUNT_TICK_SLACK)
    previous = bt.PREVIOUS_ACTION_OFFSET
    # A decision that does not know the one before holds no keys and no turn, whatever the player did: the first of a
    # life, and in demos one after a long interval or a very fast turn (up to once a minute). It is no look.
    looks = (index == start) | np.concatenate([[True], look[1:] != look[:-1]])
    seen = np.flatnonzero(looks & (features[:, previous] > 0))
    first = np.searchsorted(seen, start[seen])

    # A decision's features hold the turn rate since the one before it, so the view's angle is known between them too.
    rate = features[:, previous + PREVIOUS_STYLE[0]].astype(np.float64) * STYLE_RATE_SCALE
    step = np.diff(time, prepend=time[:1])
    step[index == start] = 0.0
    angle = np.cumsum(rate * step)[seen] - rate[seen] * (elapsed[seen] - look[seen] * COUNT_LOOK)
    turned = np.diff(angle, prepend=angle[:1])
    turned[first == np.arange(len(seen))] = 0.0  # a run's first look has none before it to turn from
    states = [np.where(np.abs(turned) < COUNT_TURN, 0, np.sign(turned))]
    states += [np.sign(features[seen, previous + column]) for column in PREVIOUS_STYLE[2:4]]

    happened = np.zeros((count + 1, len(COUNT_KINDS)), np.int32)
    view, *keys = (answers(state.astype(np.int8), time[seen], first) for state in states)
    for kind, found in enumerate((view[2], *keys[0], *keys[1])):
        happened[seen + 1, kind] = found
    totals = np.cumsum(happened, axis=0, dtype=np.int32)
    return [(totals[index + 1] - totals[window_starts(clock, start, length)]).astype(np.float32) / np.float32(length)
            for length in COUNT_WINDOWS]


def style_rows(features, key, time, seconds, visible=False, counts=False):
    """The discriminator's inputs for decisions in episode order: their
    STYLE_FEATURES, then for each window the means of HISTORY_COLUMNS and of
    the turn rates' size over the decisions of the last so many seconds of
    the same run of play, and the share of the window that run covers. A run
    ends with the episode or a gap of more than MAX_RUN_GAP seconds. Windows
    go by time, not decisions: demos record a decision every 0.04 to 0.06 s,
    bots decide every 1/32 s. Seeing only what a spectator does (visible),
    the columns leave the keys out and the history adds HISTORY_CHANGES.
    With counts, change_counts follow. The last column of any history is the
    share of the longest that the run covers."""
    current, columns = style_columns(visible)
    rows = [np.asarray(features[:, current], np.float32)]
    if seconds <= 0.0 and not counts:
        return rows[0]

    count = len(features)
    position = np.arange(count)
    run_break = np.ones(count, bool)
    if count > 1:
        gap = np.diff(time)
        run_break[1:] = (key[1:] != key[:-1]) | (gap > MAX_RUN_GAP) | (gap <= 0.0)
    start = np.maximum.accumulate(np.where(run_break, position, 0))
    # One increasing clock across runs, each run far from the next.
    elapsed = time - time[start]
    clock = np.cumsum(run_break) * (elapsed.max() + 2.0 * style_history(seconds, counts) + 1.0) + elapsed
    if seconds > 0.0:
        rows += window_means(features[:, columns], time, seconds, visible, run_break, start, clock)
    if counts:
        rows += change_counts(features, time, start, clock)
        rows.append(np.minimum(elapsed / style_history(seconds, counts), 1.0)[:, None].astype(np.float32))
    return np.concatenate(rows, axis=1)


def window_means(history, time, seconds, visible, run_break, start, clock):
    """The means and the covered share of style_rows for each window."""
    position = np.arange(len(time))
    elapsed = time - time[start]
    history = np.asarray(history, np.float64)
    parts = [history, np.abs(history[:, HISTORY_TURNS])]
    if visible:
        motion = history[:, [0, 1, 3]]
        change = np.zeros_like(motion)
        step = np.diff(time)
        change[1:] = np.abs(np.diff(motion, axis=0)) / np.maximum(step, MIN_CHANGE_STEP)[:, None]
        change[run_break] = 0.0
        parts.append(change)
    history = np.concatenate(parts, axis=1)
    totals = np.concatenate([np.zeros((1, history.shape[1])), np.cumsum(history, axis=0)])
    rows = []
    for length in style_windows(seconds):
        low = window_starts(clock, start, length)
        filled = (position - low + 1).astype(np.float64)
        means = (totals[position + 1] - totals[low]) / filled[:, None]
        covered = np.minimum(elapsed / length, 1.0)
        rows += [means.astype(np.float32), covered[:, None].astype(np.float32)]
    return rows


def human_style_rows(paths, maps, count, rng, seconds=0.0, visible=False, weights=None, counts=False):
    """Discriminator inputs (style_rows) of count decisions drawn evenly from
    the demos of the given maps (all maps when none are given). With weights,
    one for each path, as many come from each as its weight says, however
    many decisions it holds. With a history, each drawn decision comes with
    the play before it."""
    history = style_history(seconds, counts)
    chunk = COUNT_HUMAN_CHUNK if counts else HUMAN_CHUNK
    files, shares = [], []
    for paths_of, weight in zip([[path] for path in paths] if weights else [paths], weights or [1.0]):
        found = [bt.TrainingFile(path) for path in bt.expand_paths(paths_of)]
        found = [file for file in found if file.count and (not maps or file.map_name in maps)]
        if not found:
            raise ValueError('no demo decisions on the maps played')
        sizes = np.array([file.count for file in found], np.float64)
        files += found
        shares.append(sizes * (weight / sizes.sum()))
    shares = np.concatenate(shares)
    draws = rng.multinomial(count, shares / shares.sum())
    # Drawn one file after another, then read side by side.
    drawn_starts = []
    for file, drawn in zip(files, draws):
        if not drawn:
            continue
        if history <= 0.0:
            drawn_starts.append((file, np.sort(rng.integers(0, file.count, drawn))))
            continue

        # Stretches of chunk decisions; those at least a window after a
        # stretch's start are drawn, with the play before them as history.
        chunks = max(-(-drawn // (chunk // 2)), 1)
        starts = np.sort(rng.integers(0, max(file.count - chunk, 0) + 1, chunks))
        drawn_starts += [(file, [begin]) for begin in starts]

    def read(drawn):
        file, starts = drawn
        if history <= 0.0:
            return style_rows(file.read(starts)['features'], None, None, 0.0, visible)
        samples = file.read(starts, chunk)
        time = samples['time'].astype(np.float64)
        rows = style_rows(samples['features'], samples['episode'], time, seconds, visible, counts)
        return rows[time >= time[0] + history]

    rows = np.concatenate(bt.spread(read, drawn_starts))
    if not len(rows):
        raise ValueError('no demo play long enough for the style history')
    return rows[rng.permutation(len(rows))[:count]] if history > 0.0 else rows


def style_rewards(style, records, key, args, rng, log):
    """Trains the discriminator on this play against demos and returns what
    it pays each decision: more for looking like a player, centred on the
    decisions played so that it does not pay bots to live or to die."""
    seconds = getattr(args, 'style_seconds', 0.0)
    visible = getattr(args, 'style_visible', False)
    counts = getattr(args, 'style_counts', False)
    bot_rows = style_rows(records['features'], key, records['time'].astype(np.float64), seconds, visible, counts)
    human_rows = human_style_rows(args.humans, args.human_maps, args.style_samples, rng, seconds, visible,
                                  getattr(args, 'human_weights', None), counts)
    if style is not None and style.network.weights[0].shape[1] != bot_rows.shape[1]:
        log(f'style: the saved discriminator reads {style.network.weights[0].shape[1]} inputs, not '
            f'{bot_rows.shape[1]}; starting a new one')
        style = None
    # With a history, only decisions with a whole window of play before them
    # are judged: bots' runs start with each life, demos' where recording
    # broke, and a discriminator that saw how much of its window was filled
    # told them apart by that, which no play can change.
    judged = np.ones(len(bot_rows), bool)
    if style_history(seconds, counts) > 0.0:
        judged = bot_rows[:, -1] >= 1.0
        human_rows = human_rows[human_rows[:, -1] >= 1.0]
        if not judged.any() or not len(human_rows):
            raise ValueError('no play long enough for the style history')
    if counts:
        columns = slice(-1 - len(COUNT_KINDS), -1)  # the longest window's
        means = [60.0 * rows.mean(axis=0) for rows in (bot_rows[judged, columns], human_rows[:, columns])]
        log('style: changes a minute, bots against players: ' + ', '.join(
            f'{kind} {bots:.1f} {players:.1f}' for kind, bots, players in zip(COUNT_KINDS, *means)))
    if style is None:
        style = Style.create(human_rows, args.style_hidden, rng)
    candidates = np.flatnonzero(judged)
    sample = rng.choice(candidates, min(len(candidates), args.style_samples), replace=False)
    held = max(len(sample) // 10, 1)
    log(f'style: before training players and bots are told apart with AUC '
        f'{area_under_curve(style.logits(human_rows[:held]), style.logits(bot_rows[sample[:held]])):.3f}')
    style.fit(human_rows[held:], bot_rows[sample[held:]], args.style_epochs, args.batch, args.style_rate, rng, log)
    logits = np.clip(style.logits(bot_rows), -args.style_clip, args.style_clip)
    log(f'style: mean logit of bots {logits[judged].mean():+.3f} over {judged.mean():.3f} of decisions; '
        f'weight {args.style_weight:g}')
    # Centred within each case of whether an enemy is known and in sight:
    # bots hear of enemies by callouts that demos do not record, so they know
    # of one far more often than players did, and a discriminator that sees
    # it would otherwise pay bots to keep enemies unknown.
    paid = np.where(judged, logits, 0.0)
    features = records['features']
    context = (features[:, ENEMY_PRESENT] > 0).astype(int) * 2 + (features[:, ENEMY_VISIBLE] > 0).astype(int)
    for case in np.unique(context):
        group = judged & (context == case)
        if group.any():
            paid[group] -= paid[group].mean()
    return style, args.style_weight * paid


def model_reference():
    return types.SimpleNamespace(decision_seconds=bt.DECISION_SECONDS,
                                 rate_edges=tuple(float(np.float32(edge)) for edge in bt.RATE_EDGES))


def describe_play(records, key, log):
    rewards = records['reward'].astype(np.float64)
    ends = (records['flags'] & FLAG_END) != 0
    episodes = len(np.unique(key))
    minutes = len(records) * bt.DECISION_SECONDS / 60.0
    log(f'reward per bot-minute {rewards.sum() / max(minutes, 1e-9):+.3f}; positive {rewards[rewards > 0].sum():.1f}, '
        f'negative {rewards[rewards < 0].sum():.1f}; {ends.sum()} of {episodes} episodes ended in death or leaving')
    for name, share in masks(records).items():
        log(f'  {name}: the policy\'s in {share.mean():.3f} of decisions')


def train_iteration(records, key, policy, standardize, reference, reference_standardize, value, kl_weight, args,
                    log=print, rewards=None, fights=None):
    """One iteration. fights, if given, are which decisions are in a fight or
    just after one and the policy whose keys count there, as
    botbrain_rates.FightKeys: args.key_weight holds the movement keys near
    them, in place of the reference's."""
    rng = np.random.default_rng(args.seed)
    if rewards is None:
        rewards = records['reward'].astype(np.float64)
    features = records['features']
    temperature = records['temperature'].astype(np.float64)
    ends = (records['flags'] & FLAG_END) != 0
    mask = masks(records)

    if args.value_warmup > 0:
        values = predict(value, standardize, features)
        _, returns = advantages(values, rewards, key, ends, args.gamma, args.lam)
        fit_values(value, standardize, features, returns, args.value_warmup, args.batch, args.value_rate, rng, log)
    values = predict(value, standardize, features)
    advantage, returns = advantages(values, rewards, key, ends, args.gamma, args.lam)
    log(f'advantages: mean {advantage.mean():+.4f} std {advantage.std():.4f}; returns mean {returns.mean():+.4f}')
    normalized = (advantage - advantage.mean()) / (advantage.std() + 1e-8)

    # What the playing policy gave each drawn part, before any update, and what the reference says, which stays.
    old = np.empty((len(records), len(GROUPS)))
    referred = np.empty((len(records), bt.OUTPUT_COUNT), np.float32)

    def look_up(start):
        part = slice(start, start + args.batch)
        logits = policy.forward(standardize(features[part]))[-1].astype(np.float64)
        heads = Heads(logits, records['offsets'][part], temperature[part])
        log_prob, _ = heads.log_probabilities(records[part], {name: value[part] for name, value in mask.items()})
        old[part] = np.stack(list(log_prob.values()), axis=1)
        referred[part] = reference.forward(reference_standardize(features[part]))[-1]

    bt.spread(look_up, range(0, len(records), args.batch))

    def learn(index, size, last):
        """The policy's gradients over these rows of a batch of so many, and what they add to its sums."""
        batch = records[index]
        batch_mask = {name: value[index] for name, value in mask.items()}
        activations = policy.forward(standardize(batch['features']))
        logits = activations[-1].astype(np.float64)
        heads = Heads(logits, batch['offsets'], temperature[index])
        reference_logits = referred[index].astype(np.float64)
        held = None
        if fights is not None:
            held = fights[0][index]
            if held.any():
                reference_logits[np.ix_(held, KEY_COLUMNS)] = fights[1].columns(batch['features'][held])
        reference_heads = Heads(reference_logits, batch['offsets'], temperature[index])
        log_prob, gradients = heads.log_probabilities(batch, batch_mask)
        adv = normalized[index, None]
        ratio = np.exp(np.clip(np.stack(list(log_prob.values()), axis=1) - old[index], -20.0, 20.0))
        clipped = np.clip(ratio, 1.0 - args.clip, 1.0 + args.clip)
        unclipped = ratio * adv <= clipped * adv
        # The loss is minus the surrogate; its gradient with respect to a
        # group's log probability is -ratio * advantage where the unclipped
        # term is the smaller.
        weight = np.where(unclipped, -ratio * adv, 0.0)
        gradient = sum(gradients[group] * weight[:, number, None] for number, group in enumerate(GROUPS))
        kl, key_kl, kl_gradient = heads.penalty(reference_heads, kl_weight, held,
                                                0.0 if fights is None else args.key_weight)
        turned = others = 0.0
        if last:
            view_kl = heads.view_kl(reference_heads)
            turned, others = view_kl[batch_mask['view']].sum(), view_kl[~batch_mask['view']].sum()
        gradient += kl_gradient
        gradient *= heads.scale / size
        return (policy.backward(activations, gradient.astype(np.float32)),
                np.array([np.minimum(ratio * adv, clipped * adv).sum(), kl.sum(), (~unclipped).sum() / len(GROUPS),
                          key_kl.sum(), turned, others]))

    optimizer = Adam(policy.parameters(), args.policy_rate)
    for epoch in range(args.epochs):
        order = rng.permutation(len(records))
        # The surrogate, the KL, the share clipped, the KL of keys in fights, and the view's KL where the policy turned
        # it and where a rule or looks did.
        sums = np.zeros(6)
        for start in range(0, len(order), args.batch):
            index = np.sort(order[start:start + args.batch])
            gradients, numbers = bt.add_parts(lambda rows: learn(rows, len(index), epoch == args.epochs - 1), index)
            sums += numbers
            optimizer.update(gradients, args.max_norm)
        surrogate, kl, clipped, key_kl, *views = sums
        count = len(order)
        log(f'policy epoch {epoch + 1}: surrogate {surrogate / count:+.4f} kl to reference '
            f'{kl / count:.4f} clipped {clipped / count:.3f}')
        if fights is not None:
            log(f'  keys in fights: kl to the key reference {key_kl / max(fights[0].sum(), 1):.4f} in '
                f'{fights[0].mean():.3f} of decisions')
        mean_kl = kl / count
        if epoch == args.epochs - 1:
            # What the weight goes by is all of it. Looks that steer keep the view from moving away, so the same KL then
            # stands for keys that moved farther.
            turned = mask['view'].sum()
            own, others = np.array(views) / np.maximum((turned, count - turned), 1)
            log(f'  of it the view {own:.4f} where the policy turned it and {others:.4f} where it did not; keys and '
                f'buttons {mean_kl - sum(views) / count:.4f}')

    fit_values(value, standardize, features, returns, args.value_epochs, args.batch, args.value_rate, rng, log)

    # Hold the policy within a band of KL around the reference.
    if mean_kl > 2.0 * args.target_kl:
        kl_weight *= 1.5
    elif mean_kl < 0.5 * args.target_kl:
        kl_weight /= 1.5
    log(f'kl weight now {kl_weight:.4g}')
    return kl_weight


def add_key_arguments(parser):
    """The options that name another policy for the keys of fights."""
    parser.add_argument('--key-reference',
                        help='model whose forward and side keys count while an enemy is in sight or just gone and up '
                             'to 3 s after a shot. To make a start policy, the one learned from demos; in self-play '
                             'that one brings standing in sight back, so name the start policy there')
    parser.add_argument('--key-seconds', type=float, default=DEMO_SECONDS,
                        help='how long the decisions were that it learned from; its chances to leave a key are made '
                             'those within a bot\'s decision, 1/32 s')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('inputs', nargs='+', help='.bbroll files or directories of them')
    parser.add_argument('--policy', required=True, help='the model that played')
    parser.add_argument('--reference', required=True, help='the model to stay near, learned from demos')
    parser.add_argument('--state', required=True, help='value network and KL weight, kept between iterations')
    parser.add_argument('--output', required=True, help='model file to write')
    parser.add_argument('--gamma', type=float, default=0.995, help='discount per decision (1/32 s)')
    parser.add_argument('--lam', type=float, default=0.95)
    parser.add_argument('--clip', type=float, default=0.2)
    parser.add_argument('--epochs', type=int, default=3)
    parser.add_argument('--batch', type=int, default=4096)
    parser.add_argument('--policy-rate', type=float, default=2e-5)
    parser.add_argument('--value-rate', type=float, default=3e-4)
    parser.add_argument('--value-epochs', type=int, default=2)
    parser.add_argument('--value-hidden', type=int, nargs='+', default=[256, 256])
    parser.add_argument('--fresh-value-epochs', type=int, default=6,
                        help='value epochs before the policy update when the state is new')
    parser.add_argument('--kl-weight', type=float, default=0.1, help='starting KL weight for a new state')
    parser.add_argument('--target-kl', type=float, default=0.05,
                        help='KL to the reference per decision that the weight adapts toward')
    parser.add_argument('--max-norm', type=float, default=1.0, help='gradient norm clip')
    parser.add_argument('--humans', nargs='+', help='.bbtrain demos or directories of them, for the style reward')
    parser.add_argument('--human-weights', nargs='+', type=float, metavar='WEIGHT',
                        help='how much each path of --humans counts for the style reward; by default each decision '
                             'counts alike')
    parser.add_argument('--human-maps', nargs='+', help='maps whose demos the style reward compares with')
    parser.add_argument('--style-weight', type=float, default=0.002,
                        help='reward per decision for each unit of the discriminator\'s logit')
    parser.add_argument('--style-samples', type=int, default=400000, help='decisions of each side per iteration')
    parser.add_argument('--style-hidden', type=int, nargs='+', default=[128, 128])
    parser.add_argument('--style-epochs', type=int, default=1)
    parser.add_argument('--style-rate', type=float, default=1e-3)
    parser.add_argument('--style-clip', type=float, default=4.0, help='bound on the logit paid')
    parser.add_argument('--style-seconds', type=float, default=0.0,
                        help='seconds of play before each decision that the discriminator also sees; 0 for none')
    parser.add_argument('--style-counts', action='store_true',
                        help='show the discriminator also how often the view and the movement keys changed in the last '
                             '0.5 and 2 s before each decision')
    parser.add_argument('--style-visible', action='store_true',
                        help='show the discriminator only what a spectator sees: no keys, but how motion changes')
    parser.add_argument('--rates', help='people\'s chances (tools/botbrain_rates.py table) to move the policy\'s to '
                                        'after the policy epochs; --humans then also hold it in their situations')
    parser.add_argument('--rate-epochs', type=int, default=3)
    parser.add_argument('--rate-rate', type=float, default=2e-4, help='learning rate of the rate epochs')
    parser.add_argument('--rate-limit', type=float, default=6.0,
                        help='factor by which the odds of a change against going on may move in an iteration')
    parser.add_argument('--rate-parts', choices=('all', 'view', 'keys'), default='all',
                        help='what the rate epochs move to people\'s chances; the rest stays as the policy epochs '
                             'left it')
    parser.add_argument('--rate-turn-back', type=float, default=1.0,
                        help='the share of people\'s quick turns back that the rate epochs ask for while nobody is in '
                             'sight')
    add_key_arguments(parser)
    parser.add_argument('--key-weight', type=float, default=1.0,
                        help='weight of the KL to the keys of --key-reference; unlike that to --reference it stays as '
                             'it is')
    parser.add_argument('--threads', type=int, default=bt.THREADS,
                        help='threads that share the work; what is learned does not depend on it')
    parser.add_argument('--seed', type=int, default=0)
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    if args.threads < 1:
        parser.error('--threads must be positive')
    bt.THREADS = args.threads
    if args.human_weights and (len(args.human_weights) != len(args.humans or ())
                               or not all(0.0 < weight < float('inf') for weight in args.human_weights)):
        parser.error('--human-weights needs a positive number for each path of --humans')
    if args.style_counts and not args.humans:
        parser.error('--style-counts needs --humans')
    if args.style_counts and args.style_visible:
        parser.error('--style-counts counts the keys that --style-visible leaves out')
    if args.rates and not args.humans:
        parser.error('--rates needs --humans, whose situations hold the policy')
    if args.rates and (args.rate_epochs < 1 or not args.rate_rate > 0.0 or not args.rate_limit > 1.0):
        parser.error('--rate-epochs and --rate-rate must be positive and --rate-limit above 1')
    if not 0.0 < args.rate_turn_back <= 1.0:
        parser.error('--rate-turn-back must be above 0 and at most 1')
    if args.epochs < 1 and not args.rates:
        parser.error('--epochs 0 leaves nothing to train without --rates')

    if not 0.0 < args.key_weight < float('inf'):
        parser.error('--key-weight must be positive')
    if args.key_reference and args.epochs < 1:
        parser.error('--key-reference holds the policy epochs, which --epochs 0 leaves out; for a fit alone see '
                     'tools/botbrain_rates.py fit')

    # Read before the minutes of training that a wrong file would waste.
    fitter = rates = fight_keys = None
    if args.rates or args.key_reference:
        import botbrain_rates as fitter  # It imports this module.
        fight_keys = fitter.read_fight_keys(parser, args)
    if args.rates:
        try:
            rates = fitter.Rates.load(args.rates)
        except (OSError, ValueError) as problem:
            parser.error(str(problem))
    started = time.time()
    records, key = read_rollouts(expand_rollout_paths(args.inputs))
    describe_play(records, key, print)
    policy, standardize = bt.read_model(args.policy)
    reference, reference_standardize = bt.read_model(args.reference)
    state = Path(args.state)
    # Without policy epochs nothing pays or judges the play: the state stays as it is.
    learning = args.epochs > 0
    if learning:
        style = None
        if state.exists():
            value, kl_weight, style = load_state(state)
            args.value_warmup = 0
        else:
            value = value_network(args.value_hidden, np.random.default_rng(args.seed))
            kl_weight = args.kl_weight
            args.value_warmup = args.fresh_value_epochs
        rewards = records['reward'].astype(np.float64)
        if args.humans:
            style, paid = style_rewards(style, records, key, args, np.random.default_rng(args.seed + 1), print)
            rewards = rewards + paid
        fights = None
        if fight_keys:
            fights = fitter.fighting_rows(records['features']), fight_keys
        kl_weight = train_iteration(records, key, policy, standardize, reference, reference_standardize, value,
                                    kl_weight, args, rewards=rewards, fights=fights)
    if rates is not None:
        training = fitter.FIT._replace(epochs=args.rate_epochs, rate=args.rate_rate, limit=args.rate_limit,
                                       parts=fitter.PARTS[args.rate_parts], turn_back=args.rate_turn_back)
        fit_started = time.time()
        fitter.fit_records(policy, standardize, records, key, rates, args.humans, args.human_maps, training,
                           np.random.default_rng(args.seed + 2), print)
        print(f'rates fitted in {time.time() - fit_started:.0f} s')
    bt.write_model(args.output, policy, standardize, model_reference())
    if learning:
        save_state(state, value, kl_weight, style)
    print(f'wrote {args.output} ({time.time() - started:.0f} s)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
