#!/usr/bin/env python3
"""Move a bot brain policy's chances to start, stop and turn back to people's.

A policy that decides 32 times a second and draws every decision starts and
stops things more often than the people it learned from: a small error in a
chance that is asked for so often adds up. This reads from demos (.bbtrain) how
often people leave what they are doing, by situation and by how long they have
been doing it, and trains the policy for some seconds so that its mean chance in
each of those cells is theirs, in the situations the bots themselves were in
(.bbroll). What it does in people's situations is held near where it was. It
also moves how fast the view turns, without which turns grew longer in training.

    python3 tools/botbrain_rates.py table --output rates.npz --maps de_dust2 de_nuke -- demos/train
    python3 tools/botbrain_rates.py table --output rates.npz --group pros 1 demos/train --group public 1 demos/public
    python3 tools/botbrain_rates.py fit --rates rates.npz --policy in.bbmodel --output out.bbmodel \\
        --humans demos/train --ignore-offsets rollouts/
    python3 tools/botbrain_rates.py fit --rates rates.npz --policy in.bbmodel --key-reference demos.bbmodel \\
        --output out.bbmodel --humans demos/train -- rollouts/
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

TABLE_VERSION = 6
DECISIONS_A_SECOND = round(1.0 / bt.DECISION_SECONDS)

# Situations, the last that applies: with an enemy known the wall ahead does not count.
SITUATIONS = ('quiet', 'wall ahead', 'enemy known', 'just gone', 'in sight')
QUIET, WALL, KNOWN, GONE, SIGHT = range(len(SITUATIONS))
# The view knows one more, which comes before quiet and a wall: the time before a round.
VIEW_SITUATIONS = (*SITUATIONS, 'before a round')
BEFORE = len(SITUATIONS)
# The keys know one more, which comes before all but an enemy in sight: a key held in vain, against a wall.
KEY_SITUATIONS = (*SITUATIONS, 'in vain')
VAIN = len(SITUATIONS)
WALL_UNITS = 80.0
# Held in vain is a key that has moved nobody: slower than this, a wall this near where the keys go. For the first
# tenth of a second nobody has got under way yet, wall or not.
VAIN_SPEED, VAIN_UNITS, VAIN_SECONDS = 40.0, 60.0, 0.1
GONE_SECONDS = 2.0
# How old an enemy that a teammate calls out is to the bot at first (Observer::Observe in src/botbrain/features.cpp),
# less what half precision can take off.
CALLOUT_SECONDS = 0.5 - 0.005
# Features' units, as in src/botbrain/features.cpp.
DISTANCE_UNITS = 1024.0
MEMORY_SECONDS = 5.0
RATE_DEGREES = 360.0
SPEED_UNITS = 250.0
ROUTE_UNITS = 4096.0
ROUND_SECONDS = 120.0
AIM_YAW_DEGREES = 180.0
AIM_PITCH_DEGREES = 90.0

# How long the present state was held, in seconds; the feature stops at 4.
HOLD_EDGES = (0.1, 0.25, 0.5, 1.0, 2.0, 3.9)
HOLDS = len(HOLD_EDGES) + 1
DISTANCE_EDGES = (500.0, 900.0, 1300.0)
AIM_EDGES = (1.0, 5.0)
# When the attack key was last down, for the keys: now, up to so many seconds ago, or longer. People who see an enemy
# leave a stand half as readily while they fire as after it, and self-play came to stand on after a shot where people go
# again, which the mean over all of them hides. Demos and bots tell it by the same two inputs: attack, and for how long
# it is down or up. A knife's or a grenade's attack counts as well. In quiet two in five of professionals' decisions up
# to 3 s after an attack follow one of these, but they then leave a stand as often as after a gun's (3.2 and 3.1 times a
# second).
SHOT_EDGES = (0.3, 3.0)
SHOT_NAMES = ('firing', *(f'up to {edge:g} s' for edge in SHOT_EDGES), 'longer')
SHOTS = len(SHOT_NAMES)
SHOOTING, LONG_AGO = 0, SHOTS - 1
# How fast somebody goes, for the keys away from fights. Within a tenth of a second of letting go of every key, people
# press a side key again 12 times a second at a run and 3 times at a stand, and they let go of a side key just pressed
# five times as readily at a stand. The mean over both asked bots at a run for what people do at a stand: they let go,
# rolled out and ran on.
PACE_EDGES = (60.0, 160.0)
# What the keys' last axis tells: the last shot, and where that was long ago and no enemy is in sight or just gone, the
# pace.
MOMENT_NAMES = (*SHOT_NAMES, *(f'longer, over {edge:g} units/s' for edge in PACE_EDGES))
MOMENTS = len(MOMENT_NAMES)
# Who fired less than this ago is firing on: beyond 1300 units, 1 to 5 degrees off, professionals press attack again
# 1.7 to 2 times a second but open fire 0.5 times.
AGAIN_SECONDS = 1.0
# The states of the attack key: up for longer than that, up for less, down.
FIRST, AGAIN, FIRING = range(3)
# The table's "beyond 900 units" are the distance bins from this one on.
FAR = DISTANCE_EDGES.index(900.0) + 1
# Turns are slow, middling or fast by these rates, bounds of bins. Without them a policy whose turns began and ended as
# often as people's came to turn faster and so farther, and swung back twice as often.
TURN_EDGES = (35.0, 150.0)
TURN_SPEEDS = len(TURN_EDGES) + 1
# Who has come to rest less than this ago may go on turning or turn back; the size of the turn before, in degrees, and
# how long ago it ended say how likely each is. After a second people turn back about as often as on.
LAST_TURN_SECONDS = 1.0
LAST_TURN_EDGES = (10.0, 30.0)
LAST_TURNS = len(LAST_TURN_EDGES) + 1
# What the view does: rests for long, or with the last turn unknown; rests after a turn of each size; turns at each
# speed.
RESTING = 0
AFTER = tuple(range(1, 1 + LAST_TURNS))
TURNING = tuple(range(1 + LAST_TURNS, 1 + LAST_TURNS + TURN_SPEEDS))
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
SELF_SPEED, TIME_LEFT = 3, 54
# Rays go round to the left from the view.
RAYS = 16
EYE_RAYS, WAIST_RAYS = rl.GEOMETRY_OFFSET, rl.GEOMETRY_OFFSET + RAYS
# The way to the two spawns, among the goals.
SPAWNS = tuple(rl.GEOMETRY_OFFSET + rl.GEOMETRY_FEATURES + 1 + 8 * goal for goal in (2, 3))
# Before a round starts nobody can walk: a sixth of professionals' decisions, one in fifteen of the bots', whose servers
# wait 3 s. Neither demos nor the inputs mark that time, but the round's clock then shows what is left of it, and
# everybody stands at a spawn. The keys do nothing then and are left out. The view turns as it does at no other time:
# people look round slowly and seldom, so that in the cells of a round they would lower what is asked for there.
FREEZE_SECONDS, FREEZE_SPEED, FREEZE_ROUTE = 24.0, 5.0, 500.0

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
# One in twelve of the bots' decisions in self-play follows a shot by up to SHOT_EDGES[-1], two in three of those with
# nobody in sight. They are taken with those in sight, and for the keys those out of sight count as this many. In
# replays of play that no fit saw, bots stood 25.1 % of the 5 s after a sight before a fit with --key-reference, and
# 19.6, 19.4, 19.0 and 18.6 % after one with a weight of 1, 2, 4 and 8.
AFTER_SHOT_WEIGHT = 8.0
# Bots hold a key in vain in one decision of two hundred, so few that a fit moved those a tenth of the way to people's
# chances to let go. For the keys each counts as this many.
VAIN_WEIGHT = 8.0
FORWARD_ROWS = 16384

# The logarithm of the least chance that a key of another policy's is given.
LEAST_LOG = -30.0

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
# The first and last bin of each speed of a turn, counted from the zero bin.
TURN_BINS = tuple(zip((1, *(bt.RATE_EDGES.index(edge) + 1 for edge in TURN_EDGES)),
                      (*(bt.RATE_EDGES.index(edge) for edge in TURN_EDGES), LAST_BIN)))
# The class of the view's rest: before it the turns against, the fastest first, after it those on, the slowest first.
YAW_REST = TURN_SPEEDS
CHANNELS = {
    # Turning: against the present turn, rest, on with it; from rest against or on with the turn before, and where that
    # is long ago or not known right and left. Left and right turns are one.
    'yaw': Channel('view', (*(f'against {speed}' for speed in ('fast', 'middling', 'slow')), 'rest',
                            *(f'with {speed}' for speed in ('slow', 'middling', 'fast'))),
                   (*(bins(bt.OUTPUT_YAW, -last, -first) for first, last in reversed(TURN_BINS)),
                    bins(bt.OUTPUT_YAW, 0, 0), *(bins(bt.OUTPUT_YAW, first, last) for first, last in TURN_BINS)),
                   (len(VIEW_SITUATIONS), 1 + LAST_TURNS + TURN_SPEEDS, HOLDS), 1,
                   (*(YAW_REST,) * (1 + LAST_TURNS), *range(YAW_REST + 1, YAW_REST + 1 + TURN_SPEEDS))),
    'pitch': Channel('view', ('fast up', 'slow up', 'rest', 'slow down', 'fast down'),
                     (bins(bt.OUTPUT_PITCH, -LAST_BIN, -FAST_BIN), bins(bt.OUTPUT_PITCH, 1 - FAST_BIN, -1),
                      bins(bt.OUTPUT_PITCH, 0, 0), bins(bt.OUTPUT_PITCH, 1, FAST_BIN - 1),
                      bins(bt.OUTPUT_PITCH, FAST_BIN, LAST_BIN)),
                     (len(VIEW_SITUATIONS), 5, 2), 1, (0, 1, 2, 3, 4)),
    # The axis of two is whether a key of the other pair is held: people who see an enemy leave a stand by strafing
    # twice as readily with neither held as they change strafes, and bots who were asked for the mean stood longer.
    # The last one is the last shot, or the pace.
    'forward': Channel('move', ('back', 'none', 'forward'),
                       tuple(slice(bt.OUTPUT_FORWARD + key, bt.OUTPUT_FORWARD + key + 1) for key in range(3)),
                       (len(KEY_SITUATIONS), 3, HOLDS, 2, MOMENTS), 1, (0, 1, 2)),
    'side': Channel('move', ('left', 'none', 'right'),
                    tuple(slice(bt.OUTPUT_SIDE + key, bt.OUTPUT_SIDE + key + 1) for key in range(3)),
                    (len(KEY_SITUATIONS), 3, HOLDS, 2, MOMENTS), 1, (0, 1, 2)),
    # The class without outputs stands for the button up. Only with an enemy in sight: elsewhere the library holds
    # nearly all the fire drawn.
    'fire': Channel('fire', ('hold', 'fire'), (None, slice(bt.OUTPUT_BUTTONS + rl.BUTTON_ATTACK,
                                                          bt.OUTPUT_BUTTONS + rl.BUTTON_ATTACK + 1)),
                    (3, len(DISTANCE_EDGES) + 1, len(AIM_EDGES) + 1), 0, (0, 0, 1)),
}
KEYS = ('forward', 'side')
# The outputs of each, and the input that tells which key is held.
KEY_HEADS = {'forward': bt.OUTPUT_FORWARD, 'side': bt.OUTPUT_SIDE}
KEY_INPUTS = {'forward': PREVIOUS_FORWARD, 'side': PREVIOUS_SIDE}
# The table's edges, stored with it: one made with others is refused.
EDGES = {'hold_edges': HOLD_EDGES, 'shot_edges': SHOT_EDGES, 'pace_edges': PACE_EDGES,
         'distance_edges': DISTANCE_EDGES, 'aim_edges': AIM_EDGES,
         'turn_edges': TURN_EDGES, 'last_turn_edges': (*LAST_TURN_EDGES, LAST_TURN_SECONDS),
         'limits': (WALL_UNITS, GONE_SECONDS, STILL_RATE, FAST_RATE, MIN_GAP, MAX_GAP, AGAIN_SECONDS, VAIN_SPEED,
                    VAIN_UNITS, VAIN_SECONDS, FREEZE_SECONDS, FREEZE_SPEED, FREEZE_ROUTE)}


def cell_count(name):
    return math.prod(CHANNELS[name].shape)


def cell_states(name):
    """For each cell of a channel, the class that keeps what is held."""
    channel = CHANNELS[name]
    state = np.unravel_index(np.arange(cell_count(name)), channel.shape)[channel.state_axis]
    return np.array(channel.keeps)[state]


class Cells(NamedTuple):
    """Where decisions stand in the table: per channel the cell, -1 for none, and which turn right, or did before the
    rest they are in, so that their yaw classes swap. known tells which followed another decision closely, gap how
    closely in seconds; how long a decision itself lasted is what the next one says (own_gaps). shot is when the last
    shot was, by SHOT_NAMES."""
    index: dict
    turns_right: object
    known: object
    gap: object
    situation: object
    shot: object


def last_turns(features, episode, time):
    """For every decision of recordings in order the turn before the present rest: its degrees, positive to the left,
    or 0 where the view turns or the turn did not begin within the same run of decisions. The policy's inputs do not
    hold it: they tell a rest and its length, not what came before."""
    previous = bt.PREVIOUS_ACTION_OFFSET
    rate = np.asarray(features[:, previous + PREVIOUS_YAW], np.float64) * RATE_DEGREES
    gap = np.asarray(features[:, previous + PREVIOUS_GAP], np.float64) * bt.DECISION_SECONDS
    known = np.asarray(features[:, previous + PREVIOUS_KNOWN]) > 0.0
    step = np.diff(np.asarray(time, np.float64), prepend=0.0)
    follows = known & (gap > MIN_GAP) & (gap < MAX_GAP) & (np.abs(step - gap) < TIME_ROUNDING)
    follows[1:] &= episode[1:] == episode[:-1]
    follows[:1] = False
    way = np.where(np.abs(rate) < STILL_RATE, 0, np.sign(rate)).astype(np.int8)
    changes = np.ones(len(way), bool)
    changes[1:] = ~follows[1:] | ~follows[:-1] | (way[1:] != way[:-1])
    first = np.flatnonzero(changes)
    swept = np.add.reduceat(rate * gap, first)
    # Where a state began within the run of decisions: the one before was seen as well.
    begun = follows[first] & np.append(False, follows[first[1:] - 1])
    before = np.zeros(len(first))
    before[1:] = np.where((way[first[1:]] == 0) & begun[1:] & begun[:-1], swept[:-1], 0.0)
    return np.repeat(before, np.diff(np.append(first, len(way)))).astype(np.float32)


def held_in_vain(features, forward, side):
    """Whether keys are held (-1, 0 or 1, forward and right positive) toward a wall that lets nobody pass."""
    ray = np.round(np.degrees(np.arctan2(-side, forward)) * RAYS / 360.0).astype(np.int64) % RAYS
    rows = np.arange(len(features))
    reach = np.minimum(features[rows, EYE_RAYS + ray], features[rows, WAIST_RAYS + ray]).astype(np.float32)
    return (((forward != 0) | (side != 0)) & (reach * DISTANCE_UNITS < VAIN_UNITS)
            & (features[:, SELF_SPEED].astype(np.float32) * SPEED_UNITS < VAIN_SPEED))


def before_round(features):
    """Whether the round has not started yet, as far as features tell, those of demos and of bots alike."""
    route = np.full(len(features), np.inf, np.float32)
    for spawn in SPAWNS:
        route = np.where(features[:, spawn] > 0.0, np.minimum(route, features[:, spawn + 1] * ROUTE_UNITS), route)
    return ((features[:, TIME_LEFT].astype(np.float32) * ROUND_SECONDS < FREEZE_SECONDS) & (route < FREEZE_ROUTE)
            & (features[:, SELF_SPEED].astype(np.float32) * SPEED_UNITS < FREEZE_SPEED))


def find_cells(features, last=None):
    """The cells of decisions by their features, and by last_turns where that is known."""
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
    situation[before_round(features)] = BEFORE
    situation[present.any(axis=1)] = KNOWN
    situation[gone] = GONE
    situation[sees] = SIGHT

    gap = np.where(previous[:, PREVIOUS_KNOWN] > 0.0, previous[:, PREVIOUS_GAP] * bt.DECISION_SECONDS, 0.0)
    known = (gap > MIN_GAP) & (gap < MAX_GAP)
    yaw = previous[:, PREVIOUS_YAW] * RATE_DEGREES
    pitch = previous[:, PREVIOUS_PITCH] * RATE_DEGREES
    turning = (np.abs(yaw) >= STILL_RATE).astype(np.int64)
    last = np.zeros(len(features), np.float32) if last is None else np.asarray(last)
    recent = (turning == 0) & (last != 0.0) & (previous[:, HOLD_TURN] < LAST_TURN_SECONDS)
    view = np.where(turning > 0, TURNING[0] + np.digitize(np.abs(yaw), TURN_EDGES),
                    np.where(recent, AFTER[0] + np.digitize(np.abs(last), LAST_TURN_EDGES), RESTING))
    turns_right = (yaw <= -STILL_RATE) | (recent & (last < 0.0))
    pitch_class = 2 + np.sign(pitch).astype(np.int64) * ((np.abs(pitch) >= STILL_RATE).astype(np.int64)
                                                          + (np.abs(pitch) >= FAST_RATE))
    forward = np.sign(previous[:, PREVIOUS_FORWARD]).astype(np.int64) + 1
    side = np.sign(previous[:, PREVIOUS_SIDE]).astype(np.int64) + 1

    def held(column):
        return np.digitize(previous[:, column], HOLD_EDGES)

    vain = held_in_vain(features, forward - 1, side - 1) & ~sees
    shot = last_shots(previous)
    calm = (shot == LONG_AGO) & (situation != SIGHT) & (situation != GONE)
    pace = np.digitize(features[:, SELF_SPEED].astype(np.float32) * SPEED_UNITS, PACE_EDGES)
    moment = np.where(calm, LONG_AGO + pace, shot)

    def keys(own, column, other):
        stuck = vain & (own != 1) & (previous[:, column] >= VAIN_SECONDS)
        return np.where(stuck, VAIN, situation), own, held(column), (other != 1).astype(np.int64), moment

    # The enemy fought comes first of those in sight.
    first = enemies[np.arange(len(features)), visible.argmax(axis=1)]
    distance = np.digitize(first[:, SLOT_DISTANCE] * DISTANCE_UNITS, DISTANCE_EDGES)
    error = np.digitize(np.hypot(first[:, SLOT_AIM_YAW] * AIM_YAW_DEGREES,
                                 first[:, SLOT_AIM_PITCH] * AIM_PITCH_DEGREES), AIM_EDGES)
    firing = np.where(previous[:, PREVIOUS_ATTACK] > 0.0, FIRING,
                      np.where(previous[:, HOLD_ATTACK] < AGAIN_SECONDS, AGAIN, FIRST))
    axes = {'yaw': (situation, view, held(HOLD_TURN)), 'pitch': (situation, pitch_class, turning),
            'forward': keys(forward, HOLD_FORWARD, side), 'side': keys(side, HOLD_SIDE, forward),
            'fire': (firing, distance, error)}
    # BEFORE is another situation of the keys, VAIN, by its number.
    walking = known & (situation != BEFORE)
    counted = {'yaw': known, 'pitch': known, 'forward': walking, 'side': walking, 'fire': known & sees}
    index = {name: np.where(counted[name], np.ravel_multi_index(axes[name], channel.shape), -1)
             for name, channel in CHANNELS.items()}
    return Cells(index, turns_right, known, gap, situation, shot)


def last_shots(previous):
    """When the attack key was last down, by SHOT_NAMES, from the inputs that tell of the decision before."""
    up = 1 + np.digitize(previous[:, HOLD_ATTACK], SHOT_EDGES)
    return np.where(previous[:, PREVIOUS_KNOWN] <= 0.0, LONG_AGO,
                    np.where(previous[:, PREVIOUS_ATTACK] > 0.0, SHOOTING, up))


def in_fights(cells):
    """Which decisions are in a fight or just after one: an enemy is in sight or just gone, or a shot was at most
    SHOT_EDGES[-1] ago. A life begins with the attack key up, so the time before a round does not count."""
    near = (cells.situation == SIGHT) | (cells.situation == GONE) | (cells.shot != LONG_AGO)
    return near & cells.known & (cells.situation != BEFORE)


# People's chances.

def drawn_classes(samples, turns_right):
    """The class people chose, per channel, as the table has them."""
    yaw = samples['yaw_bin'].astype(np.int64) - bt.RATE_ZERO_BIN
    yaw = np.sign(yaw) * np.digitize(np.abs(yaw), [first for first, _ in TURN_BINS])
    pitch = samples['pitch_bin'].astype(np.int64) - bt.RATE_ZERO_BIN
    return {'yaw': np.where(turns_right, -yaw, yaw) + YAW_REST,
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


def cell_chances(name, index, chosen, spacing, joined=1):
    """People's chance of every class within one decision of a bot's, by cell, NaN where there are too few rows, and
    the rows of each cell. joined cells next to each other count as one."""
    channel = CHANNELS[name]
    cells = cell_count(name) // joined
    keeps = cell_states(name)[::joined]
    index = np.where(index >= 0, index // joined, -1)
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
        version = int(arrays.pop('version')) if 'version' in arrays else None
        if version != TABLE_VERSION:
            found = 'not a table of rates' if version is None else f'a table of rates of version {version}'
            raise ValueError(f'{path}: {found}, not of version {TABLE_VERSION}; make one with the command table')
        for name, edges in EDGES.items():
            if not np.array_equal(arrays.pop(name), np.array(edges)):
                raise ValueError(f'{path}: made with other {name.replace("_", " ")}')
        chances = {name: arrays.pop(f'{name}_chance') for name in CHANNELS}
        rows = {name: arrays.pop(f'{name}_rows') for name in CHANNELS}
        for name, channel in CHANNELS.items():
            if chances[name].shape != (cell_count(name), len(channel.classes)):
                raise ValueError(f'{path}: other cells for {name}')
        return cls(chances, rows, arrays)


def fewer_turns_back(rates, share):
    """The table with only this share of people's quick turns back, those of TURN_EDGES[0] and more, while nobody is in
    sight; what is left goes on as it was. A person who turns back quickly has a reason. A policy that decides anew
    each time, and does not know at rest how it turned before, does so at people's rate without one, and swings more."""
    if share == 1.0:
        return rates
    situation, state, _ = np.unravel_index(np.arange(cell_count('yaw')), CHANNELS['yaw'].shape)
    # After a long rest there is nothing to turn back from: against stands for right there.
    cells = np.flatnonzero((situation != SIGHT) & (state != RESTING))
    chances = rates.chances['yaw'].copy()
    quick = slice(0, YAW_REST - 1)
    chances[cells, cell_states('yaw')[cells]] += (1.0 - share) * chances[cells, quick].sum(axis=1)
    chances[cells, quick] *= share
    return Rates({**rates.chances, 'yaw': chances}, rates.rows, rates.facts)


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
    return file.read(shift + chosen * STRETCH_ROWS, STRETCH_ROWS)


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
        cells = find_cells(samples['features'], last_turns(samples['features'], samples['episode'], samples['time']))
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


def vain_cells(name, index):
    """Which decisions hold this key in vain, by their cells of it."""
    return (index >= 0) & (np.unravel_index(np.maximum(index, 0), CHANNELS[name].shape)[0] == VAIN)


def weighted_mean(estimates, weights):
    """The mean of the groups' chances by cell over those that have the rows for it, NaN where none has."""
    stack = np.stack(estimates)
    share = weights[:, None] * ~np.isnan(stack[:, :, 0])
    total = share.sum(axis=0)
    mean = (np.nan_to_num(stack) * share[:, :, None]).sum(axis=0)
    return np.where(total[:, None] > 0.0, mean / np.maximum(total, 1e-12)[:, None], np.nan)


def build_table(groups, maps, recordings, rows, seed, log=print):
    """The table of people's chances from groups of (name, weight, paths). Every group is estimated by itself and a
    cell is the weighted mean of those that have the rows for it, so that a group with more recordings, or longer in
    a situation, does not outvote another. A cell of the keys for which no group has them takes the chances of its
    place whatever the last shot and the pace."""
    rng = np.random.default_rng(seed)
    weights = np.array([weight for _, weight, _ in groups], np.float64)
    if not np.isfinite(weights).all() or (weights <= 0.0).any():
        raise ValueError('the weights of groups must be positive')
    estimates = {name: [] for name in CHANNELS}
    whole = {name: [] for name in KEYS}
    counts = {name: [] for name in CHANNELS}
    facts = {'shares': [], 'spacing': [], 'recordings': [], 'recording_rows': [], 'recording_group': []}
    for number, (name, weight, paths) in enumerate(groups):
        choices, spacing, shares, read = read_group(paths, maps, recordings, rows, rng)
        for channel, (index, chosen) in choices.items():
            chances, cell_rows = cell_chances(channel, index, chosen, spacing)
            estimates[channel].append(chances)
            counts[channel].append(cell_rows)
            if channel in KEYS:
                whole[channel].append(cell_chances(channel, index, chosen, spacing, MOMENTS)[0])
        known = spacing[spacing > 0.0]
        facts['shares'].append(shares)
        facts['spacing'].append(known.mean() * bt.DECISION_SECONDS if len(known) else np.nan)
        facts['recordings'] += [digest for digest, _ in read]
        facts['recording_rows'] += [count for _, count in read]
        facts['recording_group'] += [number] * len(read)
        log(f'{name}: {len(spacing)} decisions of {len(read)} recordings, {1000 * facts["spacing"][-1]:.1f} ms apart, '
            f'weight {weight:g}')

    chances = {name: weighted_mean(values, weights) for name, values in estimates.items()}
    borrowed = {}
    for name, values in whole.items():
        coarse = np.repeat(weighted_mean(values, weights), MOMENTS, axis=0)
        lacking = np.isnan(chances[name][:, 0])
        borrowed[name] = int((lacking & ~np.isnan(coarse[:, 0])).sum())
        chances[name][lacking] = coarse[lacking]
    facts = {name: np.array(values) for name, values in facts.items()}
    facts.update(groups=np.array([name for name, _, _ in groups]), weights=weights, seed=np.int64(seed),
                 maps=np.array(sorted(name.lower() for name in maps or ()), dtype=np.str_))
    rates = Rates(chances, {name: np.stack(values) for name, values in counts.items()}, facts)
    for name, values in chances.items():
        count = int((~np.isnan(values[:, 0])).sum()) - borrowed.get(name, 0)
        note = f', {borrowed[name]} more with those of every last shot' if name in borrowed else ''
        log(f'  {name}: {count} of {len(values)} cells have {MIN_PEOPLE_ROWS} decisions or more{note}')
    return rates


# The policy's chances.

class Play:
    """Decisions bots drew, as rows of records that may be far more: what they drew from, and which parts of the
    command were theirs. last is last_turns of the records, for which they must be whole and in order."""

    def __init__(self, records, rows=None, ignore_offsets=False, last=None):
        self.records = records
        self.rows = np.arange(len(records)) if rows is None else np.asarray(rows)
        self.mask = {part: mask[self.rows] for part, mask in rl.masks(records).items()}
        self.ignore_offsets = ignore_offsets
        self.scale = (1.0 / records['temperature'][self.rows]).astype(np.float32)
        self.cells = find_all_cells(self.features, len(self), None if last is None else last[self.rows])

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
        return np.concatenate(bt.spread(lambda part: self.scale_logits(logits_of(self.features(part)), part),
                                        forward_parts(len(self))))


class People:
    """People's decisions by their features and last_turns, for corrections() as Play is: all of them count, no rule
    had a say, and the odds are the network's own."""

    def __init__(self, features, last=None):
        self.rows = features
        self.mask = {part: np.ones(len(features), bool) for part in rl.GROUPS}
        self.cells = find_all_cells(self.features, len(self), last)

    def __len__(self):
        return len(self.rows)

    def features(self, part):
        return self.rows[part]

    def values(self, logits_of):
        return np.concatenate(bt.spread(lambda part: logits_of(self.rows[part]), forward_parts(len(self))))


def forward_parts(count):
    return [slice(start, start + FORWARD_ROWS) for start in range(0, count, FORWARD_ROWS)]


def find_all_cells(features_of, count, last=None):
    """The cells of count decisions, whose features features_of(slice) gives, a part at a time."""
    return join_cells(bt.spread(lambda part: find_cells(features_of(part), None if last is None else last[part]),
                                forward_parts(count)))


def fighting_rows(features):
    """in_fights of decisions that may be more than fit in memory as 32-bit numbers."""
    return np.concatenate(bt.spread(lambda part: in_fights(find_cells(features[part])), forward_parts(len(features))))


def join_cells(parts):
    return Cells({name: np.concatenate([part.index[name] for part in parts]) for name in CHANNELS},
                 *(np.concatenate([getattr(part, field) for part in parts]) for field in Cells._fields[1:]))


def forward_with(network, standardize):
    return lambda features: network.forward(standardize(features))[-1]


def class_masses(name, values, turns_right):
    """The policy's odds of every class of a channel, up to a common factor, the largest near 1. Classes are in the
    table's order: for a view turning right, or resting after it did, against and with swap sides."""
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


def corrections(values, play, rates, limit, log=print, parts=rl.GROUPS):
    """What to add to the values the bots drew from so that in every cell their mean chance is people's, for the given
    parts of the command. Cells without people's chances or with few of the bots' own decisions get nothing."""
    result = np.zeros_like(values)
    bound = math.log(limit) - 10.0 * SOLVED

    def correct(name):
        """Fills the channel's own columns of the result."""
        channel = CHANNELS[name]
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
        return f'{name} {corrected} ({limited})'

    notes = bt.spread(correct, [name for name, channel in CHANNELS.items() if channel.part in parts])
    log(f'cells corrected (at the limit of {limit:g}): ' + ', '.join(notes))
    return result


# The report.

class Measure(NamedTuple):
    """A line of the table: decisions in any of the states, by the axis that says so, and the classes whose chance
    counts."""
    label: str
    channel: str
    states: tuple
    classes: tuple


BACK, ON = tuple(range(YAW_REST)), tuple(range(YAW_REST + 1, 2 * YAW_REST + 1))
MEASURES = (
    Measure('start turning', 'yaw', (RESTING, *AFTER), BACK + ON),
    Measure('  back within 1 s', 'yaw', AFTER, BACK),
    Measure('  on within 1 s', 'yaw', AFTER, ON),
    Measure('turn back', 'yaw', TURNING, BACK),
    Measure('stop turning', 'yaw', TURNING, (YAW_REST,)),
    Measure('turn fast', 'yaw', TURNING[:-1], (BACK[0], ON[-1])),
    Measure('slow down', 'yaw', TURNING[-1:], ON[:-1]),
    Measure('let go of forward', 'forward', (2,), (1,)),
    Measure('forward to back', 'forward', (2,), (0,)),
    Measure('press forward', 'forward', (1,), (2,)),
    Measure('start strafing', 'side', (1,), (0, 2)),
    Measure('stop strafing', 'side', (0, 2), (1,)),
    Measure('start pitching', 'pitch', (2,), (0, 1, 3, 4)),
)


# How often a stand is left is told by the last shot in these.
STAND_SITUATIONS = (QUIET, GONE, SIGHT)


def table_chances(play, rates):
    """People's chances in the cells the bots' decisions were in, NaN where the table has none."""
    result = {}
    for name in CHANNELS:
        index = play.cells.index[name]
        result[name] = np.where(index[:, None] >= 0, rates.chances[name][index], np.nan)
    return result


def summarize(chances, play, usable):
    """The table's numbers for one set of chances: MEASURES a second by situation, how often keys held in vain are let
    go or turned round and fire is opened beyond 900 units, and what shares of the time standing and firing come to.
    Only decisions in cells that people have count, for everyone, so that the columns compare."""
    lines = np.full((len(MEASURES), len(VIEW_SITUATIONS)), np.nan)
    states = {name: np.unravel_index(np.maximum(play.cells.index[name], 0), channel.shape)[channel.state_axis]
              for name, channel in CHANNELS.items()}
    for number, measure in enumerate(MEASURES):
        chance = chances[measure.channel][:, measure.classes].sum(axis=1)
        for situation in range(len(VIEW_SITUATIONS)):
            rows = (usable[measure.channel] & (play.cells.situation == situation)
                    & np.isin(states[measure.channel], measure.states))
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

    let_go = []
    for name in ('forward', 'side'):
        rows = usable[name] & vain_cells(name, play.cells.index[name])
        let_go.append((1.0 - np.take_along_axis(chances[name], states[name][:, None], axis=1)[rows, 0].mean())
                      * DECISIONS_A_SECOND if rows.any() else np.nan)
    far = usable['fire'] & far_cells(play.cells.index['fire'])
    firing = states['fire'] == FIRING
    fire = chances['fire'][:, 1]
    opened = [fire[rows].mean() * DECISIONS_A_SECOND if rows.any() else np.nan
              for rows in (far & (states['fire'] == state) for state in (FIRST, AGAIN))]
    sight = usable['forward'] & usable['side'] & (play.cells.situation == SIGHT)
    still = lead_to(sight, (states['forward'] == 1) & (states['side'] == 1),
                    chances['forward'][:, 1] * chances['side'][:, 1])
    return lines, np.array([*let_go, *opened, still, lead_to(far, firing, fire)])


def stands_left(chances, play, usable):
    """How often a second a stand, neither pair of keys held, is left, by STAND_SITUATIONS and the last shot."""
    standing = np.ones(len(play), bool)
    kept = np.ones(len(play))
    for name in KEYS:
        state = np.unravel_index(np.maximum(play.cells.index[name], 0), CHANNELS[name].shape)[1]
        standing &= usable[name] & (state == 1)
        kept *= chances[name][:, 1]
    result = np.full((len(STAND_SITUATIONS), SHOTS), np.nan)
    for number, situation in enumerate(STAND_SITUATIONS):
        for shot in range(SHOTS):
            rows = standing & (play.cells.situation == situation) & (play.cells.shot == shot)
            if rows.any():
                result[number, shot] = (1.0 - kept[rows].mean()) * DECISIONS_A_SECOND
    return result


def report(columns, play, rates, log=print):
    """Prints the table: columns is a list of (name, values of play), and people's column follows. Returns by name
    what summarize and stands_left found."""
    people = table_chances(play, rates)
    usable = {name: play.mask[channel.part] & ~np.isnan(people[name][:, 0]) for name, channel in CHANNELS.items()}

    def numbers(column):
        name, values = column
        chances = people if values is None else {
            channel: class_chances(channel, values, play.cells.turns_right) for channel in CHANNELS}
        return name, (*summarize(chances, play, usable), stands_left(chances, play, usable))

    results = bt.spread(numbers, [*columns, ('people', None)])

    def cell(value):
        return f'{"-" if np.isnan(value) else format(value, ".2f"):>7}'

    block = 7 * len(results)
    log(f'{"a second":18}' + ''.join(f' |{name:^{block}}' for name in VIEW_SITUATIONS))
    log(' ' * 18 + (' |' + ''.join(f'{name:>7}' for name, _ in results)) * len(VIEW_SITUATIONS))
    for number, measure in enumerate(MEASURES):
        log(f'{measure.label:18}' + ''.join(
            ' |' + ''.join(cell(lines[number, situation]) for _, (lines, _, _) in results)
            for situation in range(len(VIEW_SITUATIONS))))
    # Self-play drifts here first: the mean over the shots can look right while bots stand on after them.
    log('leaving a stand   ' + ''.join(f' |{name:^{block}}' for name in SHOT_NAMES))
    log('a second, by shot ' + (' |' + ''.join(f'{name:>7}' for name, _ in results)) * SHOTS)
    for number, situation in enumerate(STAND_SITUATIONS):
        log(f'{SITUATIONS[situation]:18}' + ''.join(
            ' |' + ''.join(cell(stands[number, shot]) for _, (_, _, stands) in results) for shot in range(SHOTS)))
    shares = rates.facts['shares']
    weights = rates.facts['weights'][:, None] * ~np.isnan(shares)
    measured = np.nansum(shares * weights, axis=0) / np.maximum(weights.sum(axis=0), 1e-9)
    labels = ('forward or back held in vain, let go or turned round, a second',
              'a side key held in vain, the same',
              'open fire after a second or more, enemy in sight beyond 900 units, a second',
              'fire again within a second, the same',
              'no movement key, enemy in sight, share of the time these chances lead to',
              'firing, enemy in sight beyond 900 units, share of the time these chances lead to')
    for number, label in enumerate(labels):
        note = f' (in demos {measured[number - 4]:.2f})' if number >= 4 else ''
        log(f'{label}: ' + ', '.join(f'{name} {shares[number]:.2f}' for name, (_, shares, _) in results) + note)
    return dict(results)


# Training.

def distance_to(values, target, mask):
    """The KL divergence from the target's distributions to those of the values, summed over the batch, and its
    gradient by the values. mask holds a weight per decision and part of the command, None for all."""
    gradient, apart = np.empty_like(values), np.empty_like(values)
    own, wanted = rl.class_logs(values), rl.class_logs(target)
    chance = np.exp(wanted)
    gradient[:, rl.CLASSES] = np.exp(own) - chance
    apart[:, rl.CLASSES] = chance * (wanted - own)
    # The host runs the second attack button; the output is held where it was.
    flags = slice(bt.OUTPUT_WALK, bt.OUTPUT_COUNT)
    own, wanted = values[:, flags], target[:, flags]
    chance = rl.sigmoid(wanted)
    gradient[:, flags] = rl.sigmoid(own) - chance
    apart[:, flags] = (chance * (rl.log_sigmoid(wanted) - rl.log_sigmoid(own))
                       + (1.0 - chance) * (rl.log_sigmoid(-wanted) - rl.log_sigmoid(-own)))
    if mask is not None:
        weights = np.stack([mask[part] for part in rl.GROUPS], axis=1)[:, rl.OUTPUT_GROUP]
        gradient *= weights
        apart *= weights
    return float(apart.sum()), gradient


# What a fit moves, by name: the rest is held to the odds it had.
PARTS = {'all': rl.GROUPS, 'view': ('view',), 'keys': tuple(part for part in rl.GROUPS if part != 'view')}


class Training(NamedTuple):
    epochs: int
    rate: float
    limit: float
    held_share: float
    held_correction: float
    parts: tuple = rl.GROUPS
    turn_back: float = 1.0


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


def training_weights(play):
    """What every decision of play counts in training, per part of the command: nothing where a rule had its say."""
    weights = {part: mask.astype(np.float32) for part, mask in play.mask.items()}
    cells = play.cells
    weights['move'][in_fights(cells) & (cells.shot != LONG_AGO) & (cells.situation != SIGHT)] = AFTER_SHOT_WEIGHT
    for name in KEYS:
        weights['move'][vain_cells(name, play.cells.index[name])] = VAIN_WEIGHT
    weights['move'][~play.mask['move']] = 0.0
    return weights


def train_toward(network, standardize, play, target, held, held_target, training, rng, log=print):
    """Trains the network to draw from target in the bots' decisions, for the parts that were the policy's, and to give
    held_target in people's, which are training.held_share of every batch."""
    held_rows = round(BATCH * training.held_share / (1.0 - training.held_share))
    steps = training.epochs * -(-len(play) // BATCH)
    optimizer = rl.Adam(network.parameters(), training.rate)
    weights = training_weights(play)

    def learn(part, people, size):
        """The gradients over these rows of play and of people's in a batch of so many, and how far off they are."""
        activations = network.forward(standardize(np.concatenate([play.features(part), held.features(people)])))
        logits = activations[-1]
        distance, gradient = distance_to(play.scale_logits(logits[:len(part)], part), target[part],
                                         {name: weight[part] for name, weight in weights.items()})
        gradient[:, :bt.OUTPUT_BUTTONS] *= play.scale[part][:, None]
        held_distance, held_gradient = distance_to(logits[len(part):], held_target[people], None)
        return (network.backward(activations, np.concatenate([gradient, held_gradient]) / size),
                np.array([distance, held_distance]))

    for epoch in range(training.epochs):
        order = rng.permutation(len(play))
        apart = np.zeros(2)
        held_seen = 0
        for start in range(0, len(order), BATCH):
            part = np.sort(order[start:start + BATCH])
            people = np.sort(rng.integers(0, len(held), held_rows))
            size = len(part) + len(people)
            gradients, distances = bt.add_parts(lambda *rows: learn(*rows, size), part, people)
            apart += distances
            held_seen += len(people)
            optimizer.rate = training.rate * (1.0 - optimizer.step / steps)
            optimizer.update(gradients, MAX_NORM)
        log(f'rate epoch {epoch + 1}: KL to the odds wanted {apart[0] / len(play):.4f}, in people\'s situations '
            f'{apart[1] / max(held_seen, 1):.4f}')


def within_a_decision(logits, held, seconds):
    """The logarithms of a key head's chances within one decision of a bot's, from logits whose chances are for
    decisions of so many seconds: held is the key held before each, and the chance to leave it becomes that of the
    same rate in the shorter time. Which key follows it stays as likely.

    The input that tells how far apart decisions are does not do this: told of 31 ms rather than 44, the policy
    learned from demos leaves forward and side keys 4 and 2 % less often, where 29 % would be right."""
    chances = rl.log_softmax(np.asarray(logits, np.float64))
    rows = np.arange(len(chances))
    stay = np.clip(chances[rows, held], LEAST_LOG, -math.exp(LEAST_LOG))
    shorter = stay * (bt.DECISION_SECONDS / seconds)
    chances[rows, held] = -np.inf
    others = rl.log_softmax(chances)
    result = others + np.log(-np.expm1(shorter))[:, None]
    result[rows, held] = shorter
    return np.maximum(result, LEAST_LOG)


class FightKeys:
    """The forward and side keys of another policy, for the decisions in_fights, as chances within a bot's decision.
    The one learned from demos goes on again after a shot, which self-play unlearns: the game's rewards pay for
    standing while firing, and a policy held to its own start keeps what earlier runs added."""

    def __init__(self, network, standardize, seconds=rl.DEMO_SECONDS):
        self.network = network
        self.standardize = standardize
        self.seconds = seconds

    def logits(self, features):
        """By key, the logarithms of the chances of its classes."""
        values = self.network.forward(self.standardize(features))[-1]
        result = {}
        for name, start in KEY_HEADS.items():
            held = np.sign(features[:, bt.PREVIOUS_ACTION_OFFSET + KEY_INPUTS[name]]).astype(np.int64) + 1
            result[name] = within_a_decision(values[:, start:start + bt.MOVE_CLASS_COUNT], held, self.seconds)
        return result

    def columns(self, features):
        """The same side by side, for the outputs rl.KEY_COLUMNS."""
        logits = self.logits(features)
        return np.concatenate([logits[name] for name in KEYS], axis=1)

    def teacher(self, logits_of):
        """logits_of(features) with these keys in fights."""
        def taught(features):
            values = logits_of(features)
            rows = np.flatnonzero(in_fights(find_cells(features)))
            if len(rows):
                values[np.ix_(rows, rl.KEY_COLUMNS)] = self.columns(features[rows])
            return values
        return taught


def fit(network, standardize, play, rates, held, training, rng, log=print, teacher=None):
    """Moves the network's chances in the bots' decisions to people's, for training.parts of the command, and shows
    them before and after. held are People in whose situations it stays, or their features. teacher gives
    the logits to start from and to hold in people's situations; without one they are the network's own. Those held
    are corrected as well, by the cells' means over people's decisions: a network that must stay where it was there
    stops short of people's chances in the bots' decisions, which it cannot tell from people's."""
    own = forward_with(network, standardize)
    columns = [('before', play.values(own))]
    if teacher:
        columns.append(('taught', play.values(teacher)))
    teacher = teacher or own
    before = columns[-1][1]
    wanted = fewer_turns_back(rates, training.turn_back)
    held = held if isinstance(held, People) else People(held)
    held_target = held.values(teacher)
    if training.held_correction > 0.0:
        held_target += training.held_correction * corrections(held_target, held, wanted, training.limit,
                                                              lambda line: log(f'people\'s situations, {line}'),
                                                              training.parts)
    target = corrections(before, play, wanted, training.limit, log, training.parts)
    target += before
    train_toward(network, standardize, play, target, held, held_target, training, rng, log)
    del target
    return report([*columns, ('after', play.values(own))], play, rates, log)


def held_people(paths, maps, rng, rows=HELD_ROWS, recordings=HELD_RECORDINGS):
    """People's decisions to hold the network by, those with an enemy in sight first."""
    files = open_recordings(paths, maps, recordings, rng)
    each = max(round(rows / len(files)), 1)
    parts, turns = [], []
    for file in files:
        samples = read_stretches(file, HELD_POOL * each, rng)
        chosen = choose_rows(samples['features'], each, rng)
        parts.append(samples['features'][chosen])
        turns.append(last_turns(samples['features'], samples['episode'], samples['time'])[chosen])
    return People(np.concatenate(parts), np.concatenate(turns))


def fit_records(network, standardize, records, key, rates, humans, maps, training, rng, log=print):
    """The fit after an iteration of learning from play, on at most PLAY_ROWS of its decisions. records and key are
    rl.read_rollouts'."""
    play = Play(records, choose_rows(records['features'], PLAY_ROWS, rng, after_shots=True),
                last=last_turns(records['features'], key, records['time']))
    return fit(network, standardize, play, rates, held_people(humans, maps, rng), training, rng, log)


def choose_rows(features, count, rng, after_shots=False):
    """At most count rows of the decisions, in order: those with an enemy in sight first, up to SIGHT_SHARE, and
    within the same share, if asked for, those up to SHOT_EDGES[-1] after a shot. A quarter of people's decisions in
    quiet follow the attack key that closely, so those that hold the network are drawn without."""
    if len(features) <= count:
        return np.arange(len(features))
    visible = rl.PLAYER_OFFSET + SLOT_VISIBLE + rl.PLAYER_SLOT_FEATURES * np.arange(ENEMY_SLOTS)
    sees = np.zeros(len(features), bool)
    for column in visible:
        sees |= features[:, column] > 0
    after = np.zeros(len(features), bool)
    if after_shots:
        previous = slice(bt.PREVIOUS_ACTION_OFFSET, bt.PREVIOUS_ACTION_OFFSET + bt.PREVIOUS_ACTION_FEATURES)
        after = ~sees & (last_shots(features[:, previous]) != LONG_AGO)
    seen, shot, others = (np.flatnonzero(rows) for rows in (sees, after, ~sees & ~after))
    # Where there are too few others, the rest is made up of these again.
    first = min(len(seen) + len(shot), max(round(count * SIGHT_SHARE), count - len(others)))
    taken = min(len(seen), first)
    return np.sort(np.concatenate([rng.choice(rows, number, replace=False) for rows, number in (
        (seen, taken), (shot, first - taken), (others, count - first)) if number]))


def sample_rollouts(paths, count, rng, log=print):
    """At most count decisions, as many from each file as it has or its share, and their last_turns."""
    paths = rl.expand_rollout_paths(paths)
    files = [file for file in map(rl.map_rollout, paths) if len(file)]
    if not files:
        raise ValueError('no rollout records')
    parts, turns = [], []
    for number, file in enumerate(files):
        share = (count - sum(map(len, parts))) // (len(files) - number)
        rows = choose_rows(file['features'], share, rng, after_shots=True)
        # The file holds the bots' decisions side by side.
        order = np.lexsort((file['time'], file['episode']))
        last = np.empty(len(file), np.float32)
        last[order] = last_turns(file['features'][:, :rl.GEOMETRY_OFFSET][order], file['episode'][order],
                                 file['time'][order])
        parts.append(np.array(file[rows]))
        turns.append(last[rows])
    records = np.concatenate(parts)
    log(f'{len(records)} decisions of bots from {len(files)} file(s)')
    return records, np.concatenate(turns)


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
    parser.add_argument('--parts', choices=PARTS, default='all',
                        help='what to move to people\'s chances: the view, the keys and buttons, or both; the rest is '
                             'held where it was')
    parser.add_argument('--turn-back', type=float, default=1.0,
                        help='the share of people\'s quick turns back to ask for while nobody is in sight')
    parser.add_argument('--epochs', type=int, default=defaults.epochs)
    parser.add_argument('--rate', type=float, default=defaults.rate, help='learning rate, falling to 0')
    parser.add_argument('--limit', type=float, default=defaults.limit,
                        help='factor by which the odds of a change against going on may move')
    parser.add_argument('--held-share', type=float, default=defaults.held_share,
                        help='share of every batch that is people\'s decisions')
    parser.add_argument('--held-correction', type=float, default=defaults.held_correction,
                        help='how far people\'s decisions are held to people\'s chances rather than to the odds as '
                             'they were: 0 not at all, 1 all the way')


def read_fight_keys(parser, args):
    """What the options of rl.add_key_arguments ask for, None without a model."""
    if not 0.0 < args.key_seconds <= 1.0:
        parser.error('--key-seconds must be above 0 and at most 1')
    if not args.key_reference:
        return None
    return FightKeys(*bt.read_model(args.key_reference), args.key_seconds)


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
    rl.add_key_arguments(fitting)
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
        training = Training(args.epochs, args.rate, args.limit, args.held_share, args.held_correction,
                            PARTS[args.parts], args.turn_back)
        if training.epochs < 1 or not training.rate > 0.0 or not training.limit > 1.0 or not (
                0.0 < training.held_share < 1.0) or not 0.0 <= training.held_correction <= 1.0:
            parser.error('--epochs and --rate must be positive, --limit above 1, --held-share between 0 and 1 and '
                         '--held-correction from 0 to 1')
        if not 0.0 < training.turn_back <= 1.0:
            parser.error('--turn-back must be above 0 and at most 1')
    fight_keys = read_fight_keys(parser, args) if args.command == 'fit' else None
    try:
        rates = Rates.load(args.rates)
    except (OSError, ValueError) as problem:
        parser.error(str(problem))
    network, standardize = bt.read_model(args.view if args.command == 'merge' else args.policy)
    teacher = None
    if fight_keys:
        teacher = fight_keys.teacher(forward_with(network, standardize))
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
    records, last = sample_rollouts(args.rollouts, args.rows, rng)
    play = Play(records, ignore_offsets=args.ignore_offsets, last=last)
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
