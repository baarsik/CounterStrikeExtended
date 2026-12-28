#!/usr/bin/env python3
"""Learn from people how a hand turns the view to a look and holds it there.

botbrain_intent.py says where a bot looks next, how long the turn takes and when
the look is left. How the view gets there, and what it does while it rests, are
drawn here: two small networks give the next yaw rate and then, knowing it, the
next pitch rate, 32 times a second, from the way left to the look, the time left,
the last rates and how still and how busy the hand has been. Steps and odds are
learned from people in demos (.bbtrain), and nothing is added to what is drawn.
src/botbrain/hand.cpp does the same on a server; docs/bot-brain.md has the layout.
botbrain_intent.py trains hands and writes them into its files.
"""
from pathlib import Path
import sys
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_rl as rl  # noqa: E402
import botbrain_train as bt  # noqa: E402

np = bt.np

# A step of the hand is a decision of the bot.
STEP = bt.DECISION_SECONDS
EDGES = np.array(bt.RATE_EDGES, np.float32) if np is not None else None
BINS, ZERO_BIN = bt.RATE_BIN_COUNT, bt.RATE_ZERO_BIN
MAX_RATE = 3200.0

# Inputs, in this order: see hand_inputs().
BACK = 4
WAY_DEGREES = (1.5, 8.0, 50.0)
FRESH_SECONDS = 0.15
STILL_SECONDS = 0.3
BUSY_SECONDS = (1.0, 4.0, 16.0)
SPEED_UNITS = 250.0
INPUTS = 2 * len(WAY_DEGREES) + 2 * BACK + 7 + 3 + 6 + 2 * len(BUSY_SECONDS)


def squashed(rate):
    """A rate on a scale on which what a hand does at any speed looks alike."""
    return np.sign(rate) * np.log1p(np.abs(rate) / EDGES[0]) / 5.0


def rate_bin(rate):
    return ZERO_BIN + (np.sign(rate) * np.searchsorted(EDGES, np.abs(rate), side='right')).astype(int)


def rate_in(bins, uniform):
    """A rate of each bin, by a uniform number even over its logarithm: slower turns are the more frequent ones."""
    size = np.abs(bins - ZERO_BIN)
    low = EDGES[np.maximum(size, 1) - 1].astype(np.float64)
    high = np.append(EDGES[1:], MAX_RATE)[np.maximum(size, 1) - 1].astype(np.float64)
    return np.where(size > 0, np.sign(bins - ZERO_BIN) * low * (high / low) ** uniform, 0.0)


class Turning(NamedTuple):
    """What the look says at a step, each an array over the lanes: the degrees left to its end, the time since the
    look before was left and that until the turn should be over (0 at rest), the turn's size, and how the bot moves."""
    way: np.ndarray  # (lanes, 2): yaw, pitch
    since: np.ndarray
    until: np.ndarray
    size: np.ndarray
    motion: np.ndarray  # (lanes, 3): speed, forward and left, units a second


class Hands:
    """What many hands remember of how they turned the view."""

    def __init__(self, count):
        self.rates = np.zeros((count, BACK, 2))  # the latest first
        self.still = np.zeros((count, 3))  # seconds without yaw, without pitch, without either
        self.busy = np.zeros((count, len(BUSY_SECONDS), 2))

    def moved(self, rates):
        """Takes in the rates, (lanes, 2), of a step, whoever turned the view."""
        rates = np.where(np.abs(rates) < EDGES[0], 0.0, rates)
        self.rates = np.concatenate([rates[:, None], self.rates[:, :-1]], axis=1)
        rests = np.concatenate([rates == 0.0, (rates == 0.0).all(axis=1, keepdims=True)], axis=1)
        self.still = np.where(rests, self.still + STEP, 0.0)
        share = np.exp(-STEP / np.array(BUSY_SECONDS))[:, None]
        self.busy = self.busy * share + (1.0 - share) * np.abs(squashed(rates))[:, None]


def hand_inputs(hands, turning):
    """What the network of yaw rates is told; (lanes, INPUTS)."""
    way, since, until = turning.way, turning.since, np.maximum(turning.until, 0.0)
    turns = until > 0.0
    columns = [np.tanh(way[:, axis] / degrees) for axis in range(2) for degrees in WAY_DEGREES]
    columns += [squashed(hands.rates[:, back, axis]) for axis in range(2) for back in range(BACK)]
    columns += [np.exp(-since / FRESH_SECONDS), np.exp(-since), turns, np.minimum(until, 1.0)]
    columns += [np.where(turns, squashed(way[:, axis] / np.maximum(until, STEP)), 0.0) for axis in range(2)]
    columns += [np.log1p(turning.size) / 5.0]
    columns += [turning.motion[:, axis] / SPEED_UNITS for axis in range(3)]
    columns += [np.exp(-hands.still[:, axis] / STILL_SECONDS) for axis in range(3)]
    columns += [np.log1p(hands.still[:, axis]) for axis in range(3)]
    columns += [hands.busy[:, index, axis] for index in range(len(BUSY_SECONDS)) for axis in range(2)]
    return np.stack(columns, axis=1).astype(np.float32)


def mirrored(inputs):
    """The inputs of the same step left for right."""
    inputs = inputs.copy()
    ways = 2 * len(WAY_DEGREES)
    timing = ways + 2 * BACK
    motion = timing + 7
    inputs[:, [*range(len(WAY_DEGREES)), *range(ways, ways + BACK), timing + 4, motion + 2]] *= -1.0
    return inputs


def with_yaw(inputs, yaw_bins):
    """What the network of pitch rates is told: the same, and the bin of the yaw rate."""
    chosen = np.zeros((len(inputs), BINS), np.float32)
    chosen[np.arange(len(inputs)), yaw_bins] = 1.0
    return np.concatenate([inputs, chosen], axis=1)


class HandModel:
    """The network of yaw rates and that of pitch rates, each with its Standardizer."""

    def __init__(self, yaw, pitch):
        self.parts = (yaw, pitch)

    def logits(self, part, inputs):
        network, standardize = self.parts[part]
        return network.forward(standardize(inputs))[-1]

    def draw(self, inputs, rng):
        """The next rates of every lane, (lanes, 2)."""
        rates = np.zeros((len(inputs), 2))
        for part in range(2):
            bins = draw_bins(self.logits(part, inputs), rng.random(len(inputs)))
            rates[:, part] = rate_in(bins, rng.random(len(inputs)))
            if part == 0:
                inputs = with_yaw(inputs, bins)
        return rates


def draw_bins(logits, uniform):
    logits = logits.astype(np.float64)
    sums = np.cumsum(np.exp(logits - logits.max(axis=1, keepdims=True)), axis=1)
    return (sums < uniform[:, None] * sums[:, -1:]).sum(axis=1).clip(0, logits.shape[1] - 1)


# The bot's looks begin so long after an enemy was in sight (PauseSeconds of bot.cpp).
PAUSE_SECONDS = 1.5
MOVED_UNITS = 10.0
FEATURE_VELOCITY, FEATURE_SPEED = (0, 1), 3
LONG_AGO = 9.0


class Lane(NamedTuple):
    """One life of a person cut into steps: what a Turning holds, the rates of each step, and whether it is learned."""
    way: np.ndarray
    since: np.ndarray
    until: np.ndarray
    size: np.ndarray
    motion: np.ndarray
    rates: np.ndarray
    learned: np.ndarray


# A look's end is known in hindsight, as the middle of where the view then stayed. A view that is to rest there had
# to come to exactly there, and a hand that learned so never rested, always being a little off. So the end that it is
# told misses the middle by this much, once for each look.
MISS_DEGREES = 1.0
# So is the time a turn takes. A hand told the very time knows no turn that is late, and once late it flicked: the
# time it is told is off by a factor whose logarithm spreads by this much.
MISS_TIME = 0.15
# And a hand sets out and settles a little after it is told to, up to this long. Told in hindsight when the view began
# to move, it answered at once, and every new look began with a jerk.
LAG_SECONDS = 0.1
# A way to the next look that leaves the direct one by more than this, and a tenth of the turn, is a swing out and back.
ASTRAY_DEGREES, ASTRAY_SHARE = 5.0, 0.1
# A turn may end so much later than it should and is still part of the way to the look.
SETTLE_SECONDS = 0.5


def is_direct(stretch, look, after):
    """Whether the view went from one look to the next without straying far from the way between them."""
    for angles, begin, end in ((stretch.yaw, look.yaw, after.yaw), (stretch.pitch, look.pitch, after.pitch)):
        path = angles[look.leave:after.arrive + 1]
        room = ASTRAY_DEGREES + ASTRAY_SHARE * abs(end - begin)
        if len(path) and (path.min() < min(begin, end) - room or path.max() > max(begin, end) + room):
            return False
    return True


# On the way to a look people stop now and then and swing back, or drift on before they set out. A hand that learned
# from steps faster than AWAY_RATE away from an end farther than AWAY_DEGREES went on that way ever faster, once it
# moved away from an end itself: past it, or when a new look began on the other side.
AWAY_DEGREES, AWAY_RATE = 8.0, 50.0


def turns_away(way, rates):
    """Whether each step of a lane turns away from the look's end at speed."""
    return (np.abs(way[:, 0]) > AWAY_DEGREES) & (-np.sign(way[:, 0]) * rates[:, 0] > AWAY_RATE)


def lane_of(stretch, rng):
    """The Lane of a Stretch of botbrain_intent.py, or None: its decisions are of uneven length, the steps are not."""
    times, looks = stretch.times, stretch.looks
    walked = np.flatnonzero(stretch.samples['features'][:, FEATURE_SPEED] * SPEED_UNITS > MOVED_UNITS)
    if not looks or not len(walked):
        return None
    at = np.arange(times[0] + rng.random() * STEP, times[-1] - STEP, STEP)
    if len(at) < 2 * BACK:
        return None
    gaps = np.diff(times)
    ends = np.append(at, at[-1] + STEP)

    def stepped(rate):
        gone = np.concatenate([[0.0], np.cumsum(rate[:-1].astype(np.float64) * gaps)])
        return np.diff(np.interp(ends, times, gone)) / STEP

    rates = np.stack([stepped(stretch.samples['yaw_rate']), stepped(stretch.samples['pitch_rate'])], axis=1)
    last = len(times) - 1
    left = np.array([times[min(look.leave, last)] for look in looks[:-1]])
    arrived = np.array([times[look.arrive] for look in looks])
    lag = np.minimum(rng.uniform(0.0, LAG_SECONDS, len(left)), 0.5 * (left - arrived[:-1]))
    arrived[1:] = left + (arrived[1:] - left) * np.exp(rng.normal(0.0, MISS_TIME, len(left))) - lag
    left = left - lag
    # A swing out and back again without a rest between is no turn to a look.
    direct = np.array([True] + [is_direct(stretch, look, after) for look, after in zip(looks, looks[1:])])
    goals = np.array([[look.yaw, look.pitch] for look in looks])
    goals = goals + rng.normal(0.0, MISS_DEGREES, goals.shape)
    which = np.searchsorted(left, at, side='right')
    way = goals[which] - np.stack([np.interp(at, times, stretch.yaw), np.interp(at, times, stretch.pitch)], axis=1)
    since = np.where(which > 0, at - np.append(left, 0.0)[which - 1], LONG_AGO)
    sizes = np.concatenate([[0.0], np.hypot(*np.diff(goals, axis=0).T)])
    # A person who sees an enemy at the end of a step may have turned to him in it.
    seen = np.flatnonzero(stretch.in_sight)
    before = np.searchsorted(times[seen], at + STEP, side='left')
    last_seen = np.concatenate([[-np.inf], times[seen]])[before]
    row = np.searchsorted(times, at, side='right') - 1
    motion = stretch.samples['features'][row][:, [FEATURE_SPEED, *FEATURE_VELOCITY]].astype(np.float64) * SPEED_UNITS
    learned = ((at - last_seen > PAUSE_SECONDS) & (at >= times[walked[0]])
               & (direct[which] | (at > arrived[which] + SETTLE_SECONDS)) & ~turns_away(way, rates))
    turning = (way, since, np.maximum(arrived[which] - at, 0.0), sizes[which], motion, rates)
    return Lane(*(values.astype(np.float32) for values in turning), learned)


# What a person's hand does past the end of a look at speed is not in the recordings, as it stops in time. How it stops
# is: the steps in which a turn faster than BRAKING_RATE is within so much of its end, or as far as it goes in
# BRAKING_SECONDS, and loses speed, to less than BRAKING_LEFT of it. They are learned a second time, told of an end that
# lies PASSED_DEGREES behind already, and of no time left or up to PASSED_SECONDS. With steps among them that
# hardly lose speed, a hand that learned made-up turns at an even speed went on past their ends.
BRAKING_RATE = 30.0
BRAKING_DEGREES, BRAKING_SECONDS = 8.0, 0.09
BRAKING_LEFT = 0.7
PASSED_DEGREES = (4.0, 180.0)
PASSED_SECONDS = 0.4


def braking_of(lane, rng):
    """The lane with only the steps in which its hand brakes learned, told of an end that it has passed."""
    last = np.concatenate([[0.0], lane.rates[:-1, 0]])
    ahead, speed = lane.way[:, 0] * np.sign(last), np.abs(last)
    brakes = (lane.learned & (speed > BRAKING_RATE) & (np.abs(lane.rates[:, 0]) < BRAKING_LEFT * speed) & (ahead > -3.0)
              & (ahead <= np.maximum(BRAKING_DEGREES, BRAKING_SECONDS * speed)))
    count = len(last)
    way, until = lane.way.copy(), lane.until.copy()
    passed = np.exp(rng.uniform(*np.log(PASSED_DEGREES), count))
    way[brakes, 0] = (-np.sign(last) * passed)[brakes]
    left = np.where(rng.random(count) < 0.5, 0.0, rng.uniform(0.0, PASSED_SECONDS, count))
    until[brakes] = left[brakes]
    return lane._replace(way=way, until=until, learned=brakes)


def examples(lanes, keep, rng):
    """The inputs, (rows, INPUTS), and rate bins, (rows, 2), of a share keep of the learned steps."""
    lanes = sorted(lanes, key=lambda lane: -len(lane.since))
    lengths = np.array([len(lane.since) for lane in lanes])
    hands = Hands(len(lanes))
    kept_inputs, kept_bins = [], []
    for step in range(lengths[0]):
        count = np.searchsorted(-lengths, -step, side='left')
        if count < len(hands.still):
            for name, value in vars(hands).items():
                setattr(hands, name, value[:count])
        now = [np.array([getattr(lane, name)[step] for lane in lanes[:count]]) for name in Lane._fields]
        *turning, rates, learned = now
        turning = Turning(*turning)
        chosen = np.flatnonzero(learned & (rng.random(count) < keep))
        if len(chosen):
            kept_inputs.append(hand_inputs(hands, turning)[chosen])
            kept_bins.append(rate_bin(rates[chosen]))
        hands.moved(rates)
    return np.concatenate(kept_inputs), np.concatenate(kept_bins)


class HandTraining(NamedTuple):
    hidden: tuple = (128, 128)
    steps: int = 16000
    batch: int = 1024
    # Steps of braking_of() beside every batch, as a share of it.
    braking: float = 0.16
    learning_rate: float = 2e-3


def fit_hand(inputs, bins, training, rng, log=print, braking=None):
    """A HandModel of these steps, of those of braking if there are any, and of the mirror images of both."""
    held_out = max(1, min(len(inputs) // 20, 100000))
    order = rng.permutation(len(inputs))
    known, unknown = order[held_out:], order[:held_out]
    besides = round(training.braking * training.batch)
    parts = []
    for part in range(2):
        def told(chosen, turned, beside=None):
            rows, answers = inputs[chosen], bins[chosen]
            if beside is not None:
                rows = np.concatenate([rows, braking[0][beside]])
                answers = np.concatenate([answers, braking[1][beside]])
            rows = np.concatenate([rows[~turned], mirrored(rows[turned])])
            answers = np.concatenate([answers[~turned], answers[turned]])
            answers[(~turned).sum():, 0] = BINS - 1 - answers[(~turned).sum():, 0]
            return (rows if part == 0 else with_yaw(rows, answers[:, 0])), answers[:, part]

        sample = known[:200000]
        rows, _ = told(sample, rng.random(len(sample)) < 0.5)
        spread = rows.std(axis=0)
        standardize = bt.Standardizer(rows.mean(axis=0), np.where(spread < 1e-6, 0.0, 1.0 / np.maximum(spread, 0.1)))
        network = bt.Network([rows.shape[1], *training.hidden, BINS], rng)
        optimizer = rl.Adam(network.parameters(), training.learning_rate)

        def losses(rows, answers):
            activations = network.forward(standardize(rows))
            logs = bt.log_softmax(activations[-1])
            gradient = np.exp(logs)
            index = np.arange(len(rows))
            gradient[index, answers] -= 1.0
            return activations, gradient / len(rows), -logs[index, answers].mean()

        for step in range(training.steps):
            chosen, beside = known[rng.integers(0, len(known), training.batch)], None
            if braking is not None:
                beside = rng.integers(0, len(braking[0]), besides)
            optimizer.rate = training.learning_rate * (0.5 + 0.5 * np.cos(np.pi * step / training.steps)) + 1e-5
            turned = len(chosen) + (0 if beside is None else len(beside))
            activations, gradient, _ = losses(*told(chosen, rng.random(turned) < 0.5, beside))
            optimizer.update(network.backward(activations, gradient), 1.0)
        loss = np.mean([losses(*told(chosen, np.zeros(len(chosen), bool)))[2]
                        for chosen in np.array_split(unknown, max(1, held_out // 4096))])
        log(f'{("yaw", "pitch")[part]} rates of a hand: {loss:.3f} nats a step not learned from')
        parts.append((network, standardize))
    return HandModel(*parts)


# The most steps learned from, some 0.7 GB.
MAX_EXAMPLES = 3000000


def train_hand(stretches, rng, training=HandTraining(), keep=0.25, log=print):
    """A HandModel of people's Stretches, of which only the steps are kept while they are read."""
    lanes = [lane for lane in (lane_of(stretch, rng) for stretch in stretches)
             if lane is not None and lane.learned.any()]
    if not lanes:
        raise SystemExit('No quiet time to learn a hand from in these recordings')
    keep = min(keep, MAX_EXAMPLES / sum(int(lane.learned.sum()) for lane in lanes))
    # Lives in groups, as all together would not fit in memory.
    groups = [examples(lanes[first:first + 2000], keep, rng) for first in range(0, len(lanes), 2000)]
    inputs, bins = (np.concatenate(part) for part in zip(*groups))
    log(f'{len(inputs)} steps of {len(lanes)} lives to learn a hand from')
    braking = [lane for lane in (braking_of(lane, rng) for lane in lanes) if lane.learned.any()]
    if braking and training.braking:
        groups = [examples(braking[first:first + 2000], 1.0, rng) for first in range(0, len(braking), 2000)]
        braking = tuple(np.concatenate(part) for part in zip(*groups))
        log(f'{len(braking[0])} steps to learn from how it brakes')
    else:
        braking = None
    return fit_hand(inputs, bins, training, rng, log, braking)
