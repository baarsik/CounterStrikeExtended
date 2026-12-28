"""Check the tables of people's chances and the training that moves a policy to them, on synthetic play."""
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_rates as rates  # noqa: E402
import botbrain_rl as rl  # noqa: E402
import botbrain_train as trainer  # noqa: E402
from test_botbrain_rl import rollout_bytes  # noqa: E402
from test_botbrain_train import training_bytes  # noqa: E402

np = trainer.np

PREVIOUS = trainer.PREVIOUS_ACTION_OFFSET
BOT_GAP = trainer.DECISION_SECONDS
DEMO_GAP = 0.043
TURN_BIN = 5
TURN_RATE = 40.0
RESTING, AFTER_SMALL, TURNING = rates.RESTING, rates.AFTER[0], rates.TURNING[1]
PLACE = 0  # a feature that tells the bots' situations from people's
OPEN_GROUND = 0.5  # the eye ray ahead, in units of 1024


def feature_rows(count, gap=BOT_GAP, yaw=0.0, pitch=0.0, forward=0, side=0, attack=0, hold=0.3):
    """Features of decisions with nobody about, by what the decision before held; every value one or an array."""
    rows = np.zeros((count, trainer.FEATURE_COUNT), np.float16)
    for column, value in ((rates.PREVIOUS_KNOWN, 1.0), (rates.PREVIOUS_GAP, np.asarray(gap) / BOT_GAP),
                          (rates.PREVIOUS_YAW, np.asarray(yaw) / rates.RATE_DEGREES),
                          (rates.PREVIOUS_PITCH, np.asarray(pitch) / rates.RATE_DEGREES),
                          (rates.PREVIOUS_FORWARD, forward), (rates.PREVIOUS_SIDE, side),
                          (rates.PREVIOUS_ATTACK, attack), (rates.HOLD_FORWARD, hold), (rates.HOLD_SIDE, hold),
                          (rates.HOLD_ATTACK, hold), (rates.HOLD_TURN, hold)):
        rows[:, PREVIOUS + column] = value
    rows[:, rates.EYE_RAYS:rates.WAIST_RAYS + rates.RAYS] = OPEN_GROUND
    return rows


def put_enemy(rows, slot=0, visible=1.0, age=0.0, distance=1000.0, aim=0.0, weapon_unknown=0.0,
              velocity=0.3):
    base = rl.PLAYER_OFFSET + slot * rl.PLAYER_SLOT_FEATURES
    for column, value in ((0, 1.0), (rates.SLOT_VISIBLE, visible), (rates.SLOT_AGE, age / rates.MEMORY_SECONDS),
                          (rates.SLOT_DISTANCE, distance / rates.DISTANCE_UNITS),
                          (rates.SLOT_AIM_YAW, aim / rates.AIM_YAW_DEGREES),
                          (rates.SLOT_WEAPON_UNKNOWN, weapon_unknown), (rates.SLOT_VELOCITY.start, velocity)):
        rows[:, base + column] = value
    return rows


def before_a_round(rows):
    """The same decisions, but 5 s before a round starts, 100 units from a spawn and at a stand."""
    rows[:, rates.TIME_LEFT] = 5.0 / rates.ROUND_SECONDS
    rows[:, rates.SPAWNS[1]], rows[:, rates.SPAWNS[1] + 1] = 1.0, 100.0 / rates.ROUTE_UNITS
    rows[:, rates.SELF_SPEED] = 0.0
    return rows


def people(rng, count, gap, start, back, stop, turn=None):
    """Decisions of people who hold their view still or turn, half and half each way: from rest they start to turn
    with the chance start in each 1/32 s, and turning they turn back or stop with the chances back and stop. gap is
    how long each decision lasts, up to the next, whose features tell it."""
    turn = rng.choice([-1, 0, 0, 1], count) if turn is None else turn
    gap = np.broadcast_to(gap, count)
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    samples['features'] = feature_rows(count, np.append(BOT_GAP, gap[:-1]), yaw=turn * TURN_RATE)
    leaving = np.where(turn == 0, start, back + stop)
    leaves = rng.random(count) < 1.0 - (1.0 - leaving) ** (gap / BOT_GAP)
    backwards = rng.random(count) < back / (back + stop)
    left = np.where(turn == 0, rng.choice([-1, 1], count), np.where(backwards, -turn, 0))
    samples['yaw_bin'] = trainer.RATE_ZERO_BIN + TURN_BIN * np.where(leaves, left, turn)
    samples['pitch_bin'] = trainer.RATE_ZERO_BIN
    samples['forward'] = samples['side'] = 1
    samples['episode'] = 1
    samples['time'] = np.cumsum(gap) - gap
    return samples


def cell(channel, *place):
    """The number of a cell; of keys whose last shot is not given, the one long after any."""
    if channel in rates.KEYS and len(place) < len(rates.CHANNELS[channel].shape):
        place = (*place, rates.LONG_AGO)
    return int(np.ravel_multi_index(place, rates.CHANNELS[channel].shape))


def key_cells(channel, *place):
    """The cells of all last shots at a place of the keys."""
    return [cell(channel, *place, shot) for shot in range(rates.SHOTS)]


def yaw_chances(against, rest, on):
    """Chances by class where every turn is of TURN_RATE."""
    chances = [0.0] * len(rates.CHANNELS['yaw'].classes)
    chances[rates.YAW_REST - 2], chances[rates.YAW_REST], chances[rates.YAW_REST + 2] = against, rest, on
    return chances


def all_speeds(against, rest, on):
    """Chances by class where turns of every speed are as likely."""
    return [against / rates.TURN_SPEEDS] * rates.TURN_SPEEDS + [rest] + [on / rates.TURN_SPEEDS] * rates.TURN_SPEEDS


def three(chances):
    """The chances to turn against, rest and turn on, whatever the speed."""
    rest = rates.YAW_REST
    return np.array([chances[:rest].sum(), chances[rest], chances[rest + 1:].sum()])


def hold_bin(seconds=0.3):
    return int(np.digitize(seconds, rates.HOLD_EDGES))


def empty_rates(**cells):
    """A table without any cell but those given, as channel=[(cell, chances), ...]."""
    chances = {name: np.full((rates.cell_count(name), len(channel.classes)), np.nan)
               for name, channel in rates.CHANNELS.items()}
    for name, filled in cells.items():
        for index, values in filled:
            chances[name][index] = values
    rows = {name: np.zeros((1, rates.cell_count(name)), np.int64) for name in rates.CHANNELS}
    return rates.Rates(chances, rows, {'groups': np.array(['people']), 'weights': np.ones(1),
                                       'shares': np.full((1, 2), 0.5)})


def bot_records(features):
    records = np.zeros(len(features), rl.rollout_dtype())
    records['features'] = features
    records['temperature'] = 1.0
    records['yaw_bin'] = records['pitch_bin'] = trainer.RATE_ZERO_BIN
    records['forward'] = records['side'] = 1
    return records


def small_network(rng, hidden=16):
    """A policy that mostly keeps still and lets go of its keys whatever it sees."""
    network = trainer.Network([trainer.FEATURE_COUNT, hidden, trainer.OUTPUT_COUNT], rng)
    bias = network.biases[-1]
    bias[trainer.OUTPUT_YAW + trainer.RATE_ZERO_BIN] = bias[trainer.OUTPUT_PITCH + trainer.RATE_ZERO_BIN] = 5.0
    bias[trainer.OUTPUT_FORWARD + 1] = bias[trainer.OUTPUT_SIDE + 1] = 2.0
    bias[trainer.OUTPUT_WALK:] = -3.0
    return network


def plain_standardizer():
    return trainer.Standardizer(np.zeros(trainer.FEATURE_COUNT), np.ones(trainer.FEATURE_COUNT))


def mean_chance(channel, values, play, rows):
    mean = rates.class_chances(channel, values, play.cells.turns_right)[rows].mean(axis=0)
    return three(mean) if channel == 'yaw' else mean


@unittest.skipIf(np is None, 'numpy is not installed')
class LayoutTest(unittest.TestCase):
    def test_features_are_the_ones_named(self):
        names = trainer.feature_names()
        for column, name in ((PREVIOUS + rates.PREVIOUS_KNOWN, 'previous.known'),
                             (PREVIOUS + rates.PREVIOUS_GAP, 'previous.gap'),
                             (PREVIOUS + rates.PREVIOUS_YAW, 'previous.yaw_rate'),
                             (PREVIOUS + rates.PREVIOUS_PITCH, 'previous.pitch_rate'),
                             (PREVIOUS + rates.PREVIOUS_FORWARD, 'previous.forward'),
                             (PREVIOUS + rates.PREVIOUS_SIDE, 'previous.side'),
                             (PREVIOUS + rates.PREVIOUS_ATTACK, 'previous.attack'),
                             (PREVIOUS + rates.HOLD_FORWARD, 'previous.hold_forward'),
                             (PREVIOUS + rates.HOLD_SIDE, 'previous.hold_side'),
                             (PREVIOUS + rates.HOLD_ATTACK, 'previous.hold_attack'),
                             (PREVIOUS + rates.HOLD_TURN, 'previous.hold_turn'), (rl.GEOMETRY_OFFSET, 'ray.eye0')):
            self.assertEqual(names[column], name)
        for column, name in ((rates.SELF_SPEED, 'self.speed'), (rates.TIME_LEFT, 'round.time_left'),
                             (rates.EYE_RAYS + rates.RAYS - 1, 'ray.eye15'), (rates.WAIST_RAYS, 'ray.waist0'),
                             *((spawn + column, f'{goal}.{part}')
                               for spawn, goal in zip(rates.SPAWNS, ('goal2', 'goal3'))
                               for column, part in enumerate(('known', 'distance')))):
            self.assertEqual(names[column], name)
        for slot in range(rates.ENEMY_SLOTS):
            base = rl.PLAYER_OFFSET + slot * rl.PLAYER_SLOT_FEATURES
            for column, name in ((0, 'present'), (rates.SLOT_VISIBLE, 'visible'), (rates.SLOT_AGE, 'age'),
                                 (rates.SLOT_DISTANCE, 'distance'), (rates.SLOT_AIM_YAW, 'aim_yaw'),
                                 (rates.SLOT_AIM_PITCH, 'aim_pitch'), (rates.SLOT_WEAPON_UNKNOWN, 'weapon0'),
                                 *zip(range(trainer.FEATURE_COUNT)[rates.SLOT_VELOCITY],
                                      ('vel_fwd', 'vel_left', 'vel_up'))):
                self.assertEqual(names[base + column], f'enemy{slot}.{name}')

    def test_classes_cover_each_head_once(self):
        for name, start, size in (('yaw', trainer.OUTPUT_YAW, trainer.RATE_BIN_COUNT),
                                  ('pitch', trainer.OUTPUT_PITCH, trainer.RATE_BIN_COUNT),
                                  ('forward', trainer.OUTPUT_FORWARD, trainer.MOVE_CLASS_COUNT),
                                  ('side', trainer.OUTPUT_SIDE, trainer.MOVE_CLASS_COUNT)):
            covered = [output for columns in rates.CHANNELS[name].columns
                       for output in range(trainer.OUTPUT_COUNT)[columns]]
            self.assertEqual(covered, list(range(start, start + size)))
        fast = rates.CHANNELS['pitch'].columns[-1].start - trainer.OUTPUT_PITCH - trainer.RATE_ZERO_BIN
        self.assertEqual(trainer.RATE_EDGES[fast - 1], rates.FAST_RATE)

    def test_situations(self):
        rows = feature_rows(8)
        rows[1:, rl.GEOMETRY_OFFSET] = 79.0 / rates.DISTANCE_UNITS
        put_enemy(rows[2:3], visible=0.0, age=3.0)
        put_enemy(rows[3:4], slot=2, visible=0.0, age=1.0)
        # Called out by a teammate a moment ago, not seen.
        put_enemy(rows[4:5], visible=0.0, age=1.0, weapon_unknown=1.0)
        put_enemy(rows[5:6], slot=1)
        put_enemy(rows[5:6], visible=0.0, age=1.0)
        rows[6, PREVIOUS + rates.PREVIOUS_KNOWN] = 0.0
        rows[7, PREVIOUS + rates.PREVIOUS_GAP] = 3.9
        cells = rates.find_cells(rows)
        self.assertEqual(list(cells.situation[:6]),
                         [rates.QUIET, rates.WALL, rates.KNOWN, rates.GONE, rates.KNOWN, rates.SIGHT])
        self.assertEqual(list(cells.known), [True] * 6 + [False] * 2)
        self.assertEqual(list(cells.index['yaw'][6:]), [-1, -1])
        self.assertEqual(list(cells.index['fire'] >= 0), [False] * 5 + [True] + [False] * 2)

    def test_callouts_are_known_not_just_gone(self):
        """A teammate's callout leaves the weapon the bot saw earlier, but the enemy stands still and is half a second
        old or more."""
        rows = feature_rows(5)
        put_enemy(rows[0:1], visible=0.0, age=1.0, velocity=0.0)
        put_enemy(rows[1:2], visible=0.0, age=0.5, velocity=0.0)
        # Seen a moment ago, standing still; and seen a while ago, moving in any direction.
        put_enemy(rows[2:3], visible=0.0, age=0.4, velocity=0.0)
        put_enemy(rows[3:4], visible=0.0, age=1.0, velocity=0.0)
        rows[3, rl.PLAYER_OFFSET + rates.SLOT_VELOCITY.start + 1] = -0.1
        # A callout beside an enemy that is just gone changes nothing.
        put_enemy(rows[4:5], visible=0.0, age=1.0, velocity=0.0)
        put_enemy(rows[4:5], slot=1, visible=0.0, age=1.5)
        self.assertEqual(list(rates.find_cells(rows).situation),
                         [rates.KNOWN, rates.KNOWN, rates.GONE, rates.GONE, rates.GONE])

    def test_states_holds_and_fire(self):
        rows = feature_rows(3, yaw=np.array([0.0, 40.0, -40.0]), pitch=np.array([-200.0, 30.0, 0.0]),
                            forward=np.array([1, 0, -1]), attack=np.array([0, 1, 1]), hold=np.array([0.05, 1.5, 4.0]))
        put_enemy(rows, distance=1000.0, aim=np.array([0.5, 3.0, 20.0]))
        cells = rates.find_cells(rows)
        sight = rates.SIGHT
        self.assertEqual(list(cells.index['yaw']), [cell('yaw', sight, RESTING, 0), cell('yaw', sight, TURNING, 4),
                                                    cell('yaw', sight, TURNING, 6)])
        self.assertEqual(list(cells.turns_right), [False, False, True])
        self.assertEqual(list(cells.index['pitch']), [cell('pitch', sight, 0, 0), cell('pitch', sight, 3, 1),
                                                      cell('pitch', sight, 2, 1)])
        # The hold of attack is that of the keys here: up for 0.05 s, then down.
        self.assertEqual(list(cells.index['forward']), [cell('forward', sight, 2, 0, 0, 1),
                                                        cell('forward', sight, 1, 4, 0, rates.SHOOTING),
                                                        cell('forward', sight, 0, 6, 0, rates.SHOOTING)])
        self.assertEqual(list(cells.index['fire']), [cell('fire', rates.AGAIN, 2, 0), cell('fire', rates.FIRING, 2, 1),
                                                     cell('fire', rates.FIRING, 2, 2)])
        self.assertTrue(rates.far_cells(cells.index['fire']).all())

    def test_a_first_shot_is_apart_from_firing_on(self):
        rows = put_enemy(feature_rows(4, attack=np.array([0, 0, 0, 1]), hold=np.array([0.9, 1.0, 4.0, 4.0])))
        self.assertEqual(list(rates.find_cells(rows).index['fire']),
                         [cell('fire', state, 2, 0) for state in (rates.AGAIN, rates.FIRST, rates.FIRST, rates.FIRING)])

    def test_the_last_shot_tells_key_cells_apart(self):
        rows = feature_rows(6, attack=np.array([1, 0, 0, 0, 0, 0]))
        rows[:, PREVIOUS + rates.HOLD_ATTACK] = [4.0, 0.1, 0.5, 2.9, 3.1, 0.1]
        rows[5, PREVIOUS + rates.PREVIOUS_KNOWN] = 0.0
        cells = rates.find_cells(rows)
        shots = [rates.SHOOTING, 1, 2, 2, rates.LONG_AGO, rates.LONG_AGO]
        self.assertEqual(list(cells.shot), shots)
        for name in rates.KEYS:
            self.assertEqual(list(cells.index[name][:5]),
                             [cell(name, rates.QUIET, 1, hold_bin(), 0, shot) for shot in shots[:5]])
        # The view and fire have no such axis.
        self.assertEqual(len(set(cells.index['yaw'][:5])), 1)
        # Demos and rollouts tell it by the same inputs, whichever class reads them.
        for side in (rates.Play(bot_records(rows)), rates.People(rows)):
            np.testing.assert_array_equal(side.cells.shot, cells.shot)

    def test_the_pace_tells_key_cells_apart_away_from_fights(self):
        def moments(rows, situation):
            cells = rates.find_cells(rows)
            shape = rates.CHANNELS['side'].shape
            for name in rates.KEYS:
                places = np.unravel_index(cells.index[name], shape)
                self.assertEqual(set(places[0]), {situation})
            return list(places[-1])

        speeds = np.array([0.0, 59.0, 61.0, 159.0, 161.0, 250.0])
        paces = [rates.LONG_AGO + pace for pace in (0, 0, 1, 1, 2, 2)]
        rows = feature_rows(len(speeds), hold=4.0)
        rows[:, rates.SELF_SPEED] = speeds / rates.SPEED_UNITS
        self.assertEqual(moments(rows, rates.QUIET), paces)
        self.assertEqual(len(set(rates.find_cells(rows).index['yaw'])), 1)
        self.assertEqual(set(rates.find_cells(rows).shot), {rates.LONG_AGO})
        # An enemy known of from longer ago is no fight.
        self.assertEqual(moments(put_enemy(rows.copy(), visible=0.0, age=3.0), rates.KNOWN), paces)
        # In fights and shortly after them the last shot counts alone.
        self.assertEqual(set(moments(put_enemy(rows.copy()), rates.SIGHT)), {rates.LONG_AGO})
        self.assertEqual(set(moments(put_enemy(rows.copy(), visible=0.0, age=1.0), rates.GONE)), {rates.LONG_AGO})
        rows[:, PREVIOUS + rates.HOLD_ATTACK] = 0.5
        self.assertEqual(set(moments(rows, rates.QUIET)), {2})

    def test_fights_are_sights_their_end_and_the_time_after_a_shot(self):
        rows = feature_rows(8, hold=4.0)
        put_enemy(rows[1:2])
        put_enemy(rows[2:3], visible=0.0, age=1.0)
        put_enemy(rows[3:4], visible=0.0, age=3.0)
        rows[4:, PREVIOUS + rates.HOLD_ATTACK] = [2.0, 3.5, 2.0, 2.0]
        before_a_round(rows[6:7])  # the button was up since the life began
        rows[7, PREVIOUS + rates.PREVIOUS_KNOWN] = 0.0
        self.assertEqual(list(rates.in_fights(rates.find_cells(rows))),
                         [False, True, True, False, True, False, False, False])

    def test_turns_are_told_by_speed(self):
        rate = np.array([20.0, 35.0, 149.0, 150.0, 600.0, -20.0, -150.0])
        cells = rates.find_cells(feature_rows(7, yaw=rate))
        slow, middling, fast = rates.TURNING
        self.assertEqual(list(cells.index['yaw']),
                         [cell('yaw', rates.QUIET, state, hold_bin())
                          for state in (slow, middling, middling, fast, fast, slow, fast)])
        # The class that goes on as before is the one that holds the present rate, whichever way.
        samples = np.zeros(7, trainer.sample_dtype(trainer.FEATURE_COUNT))
        samples['yaw_bin'] = trainer.RATE_ZERO_BIN + np.sign(rate) * np.digitize(np.abs(rate), trainer.RATE_EDGES)
        samples['pitch_bin'] = trainer.RATE_ZERO_BIN
        chosen = rates.drawn_classes(samples, cells.turns_right)['yaw']
        np.testing.assert_array_equal(chosen, rates.cell_states('yaw')[cells.index['yaw']])
        # Turned about at the same speed it is the mirrored one.
        samples['yaw_bin'] = 2 * trainer.RATE_ZERO_BIN - samples['yaw_bin'].astype(np.int64)
        np.testing.assert_array_equal(rates.drawn_classes(samples, cells.turns_right)['yaw'],
                                      2 * rates.YAW_REST - chosen)

    def last_turns(self, yaw, hold=0.05, change=None):
        yaw = np.asarray(yaw, np.float64)
        features = feature_rows(len(yaw), yaw=yaw, hold=hold)
        episode, time = np.ones(len(yaw)), np.arange(len(yaw)) * BOT_GAP
        if change:
            change(features, episode, time)
        return features, rates.last_turns(features, episode, time)

    def test_the_turn_before_a_rest_is_remembered(self):
        # A decision's row tells the rate it found, of the time before it: 4 decisions at 320 degrees a second.
        features, last = self.last_turns([0, 0, 320, 320, 320, 320, 0, 0, -64, 0, 64, -64, 0])
        turned = 320 * BOT_GAP
        np.testing.assert_allclose(last, [0, 0, 0, 0, 0, 0, 4 * turned, 4 * turned, 0, -turned / 5, 0, 0, -turned / 5],
                                   rtol=1e-3)
        cells = rates.find_cells(features, last)
        after = rates.AFTER
        states = np.unravel_index(cells.index['yaw'], rates.CHANNELS['yaw'].shape)[1]
        self.assertEqual(list(states[[0, 1, 6, 7, 9, 12]]), [RESTING, RESTING, after[2], after[2], after[0], after[0]])
        # A rest after a turn to the right swaps the sides: to turn back is to the left.
        self.assertEqual(list(cells.turns_right[[0, 6, 9]]), [False, False, True])
        samples = np.zeros(len(last), trainer.sample_dtype(trainer.FEATURE_COUNT))
        samples['yaw_bin'] = trainer.RATE_ZERO_BIN + 1
        chosen = rates.drawn_classes(samples, cells.turns_right)['yaw']
        self.assertEqual(list(chosen[[6, 9]]), [rates.YAW_REST + 1, rates.YAW_REST - 1])
        # A second after the turn it is a rest as any other, and so without the turns before.
        for given in (rates.find_cells(self.last_turns([0, 0, 320, 0], hold=1.0)[0], np.full(4, 40.0)),
                      rates.find_cells(features)):
            self.assertEqual(given.index['yaw'][0] // rates.HOLDS % rates.CHANNELS['yaw'].shape[1], RESTING)
            self.assertFalse(given.turns_right[0])

    def test_turns_not_seen_whole_are_not_remembered(self):
        yaw = [0, 0, 320, 320, 0, 0]

        def other_life(features, episode, time):
            episode[3:] = 2

        def pause(features, episode, time):
            time[3:] += 0.5

        def unknown(features, episode, time):
            features[4, PREVIOUS + rates.PREVIOUS_KNOWN] = 0.0

        self.assertGreater(self.last_turns(yaw)[1][-1], 0.0)
        for change in (other_life, pause, unknown):
            self.assertFalse(self.last_turns(yaw, change=change)[1].any(), change.__name__)
        # The recording starts within the turn.
        self.assertFalse(self.last_turns([320, 320, 0, 0])[1].any())
        self.assertFalse(self.last_turns([0, 320, 0])[1][:2].any())
        self.assertEqual(len(rates.last_turns(feature_rows(1), np.ones(1), np.zeros(1))), 1)

    def test_keys_held_in_vain(self):
        near, far = 40.0 / rates.DISTANCE_UNITS, 70.0 / rates.DISTANCE_UNITS
        hold = np.full(9, 0.3)
        hold[2] = 0.05
        rows = feature_rows(9, forward=np.array([1, 1, 1, 1, 1, 1, 0, -1, 1]),
                            side=np.array([0, 0, 0, 0, 0, 0, 1, 0, 1]), hold=hold)
        rows[:6, rates.EYE_RAYS] = near
        rows[1, rates.SELF_SPEED] = 60.0 / rates.SPEED_UNITS  # gets on
        rows[3, rates.EYE_RAYS] = far
        rows[3, rates.WAIST_RAYS] = near  # a ledge only the legs meet
        put_enemy(rows[4:5])
        rows[5, rates.EYE_RAYS] = far
        rows[6, rates.EYE_RAYS + 12] = near  # right
        rows[7, rates.EYE_RAYS] = near  # ahead, but the keys go back
        rows[8, rates.EYE_RAYS + 14] = near  # half right
        cells = rates.find_cells(rows)

        def situations(name):
            return list(np.unravel_index(cells.index[name], rates.CHANNELS[name].shape)[0])

        wall, vain = rates.WALL, rates.VAIN
        self.assertEqual(situations('forward'), [vain, wall, wall, vain, rates.SIGHT, wall, rates.QUIET, wall, vain])
        # A key that is up is not held in vain.
        self.assertEqual(situations('side'), [wall, wall, wall, wall, rates.SIGHT, wall, vain, wall, vain])
        self.assertEqual(rates.find_cells(rows).situation[0], wall)

    def test_the_other_pair_of_keys_tells_cells_apart(self):
        rows = feature_rows(4, forward=np.array([0, 1, 0, -1]), side=np.array([0, 0, -1, 1]))
        cells = rates.find_cells(rows)
        for name, states, others in (('forward', (1, 2, 1, 0), (0, 0, 1, 1)), ('side', (1, 1, 0, 2), (0, 1, 0, 1))):
            self.assertEqual(list(cells.index[name]), [cell(name, rates.QUIET, state, hold_bin(), other, 2)
                                                       for state, other in zip(states, others)])

    def test_the_time_before_a_round_is_a_situation_of_the_view(self):
        rows = before_a_round(feature_rows(8, yaw=np.array([0.0, 40.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]), forward=1))
        rows[2, rates.TIME_LEFT] = 0.5
        rows[3, rates.SELF_SPEED] = 1.0
        rows[4, rates.SPAWNS[1] + 1] = 0.5
        rows[5, rates.SPAWNS[1]] = 0.0  # no way to it is known
        # The end of a round, not its start: somebody is in sight, or known.
        put_enemy(rows[6:7])
        put_enemy(rows[7:8], visible=0.0, age=3.0)
        cells = rates.find_cells(rows, np.array([20.0, 0, 0, 0, 0, 0, 0, 0]))
        before, quiet = rates.BEFORE, rates.QUIET
        self.assertEqual(list(cells.situation), [before, before, *[quiet] * 4, rates.SIGHT, rates.KNOWN])
        self.assertEqual(list(cells.index['yaw'][:3]),
                         [cell('yaw', before, rates.AFTER[1], hold_bin()), cell('yaw', before, TURNING, hold_bin()),
                          cell('yaw', quiet, RESTING, hold_bin())])
        self.assertEqual(list(cells.index['pitch'][:3]), [cell('pitch', before, 2, 0), cell('pitch', before, 2, 1),
                                                          cell('pitch', quiet, 2, 0)])
        # Nobody can walk then, so the keys tell nothing, not even that they are held in vain.
        rows[:, rates.EYE_RAYS] = 0.0
        cells = rates.find_cells(rows)
        for name in ('forward', 'side'):
            self.assertEqual(list(cells.index[name] >= 0), [False] * 2 + [True] * 6)
        self.assertEqual(list(cells.index['fire'] >= 0), [False] * 6 + [True, False])
        self.assertFalse(rates.vain_cells('forward', cells.index['forward'])[:2].any())


@unittest.skipIf(np is None, 'numpy is not installed')
class TableTest(unittest.TestCase):
    START, BACK, STOP = 0.08, 0.03, 0.12

    def table(self, groups, recordings=10, rows=20000, maps=None):
        with tempfile.TemporaryDirectory() as directory:
            given = []
            for number, (name, weight, samples) in enumerate(groups):
                path = Path(directory, f'g{number}.bbtrain')
                path.write_bytes(training_bytes(samples))
                given.append((name, weight, [str(path)]))
            return rates.build_table(given, maps, recordings, rows, 0, log=lambda _: None)

    def check(self, table, start, back, stop):
        # People here never rest for long: all their rests follow a small turn.
        quiet = table.chances['yaw'][cell('yaw', rates.QUIET, AFTER_SMALL, hold_bin())]
        np.testing.assert_allclose(quiet, yaw_chances(start / 2, 1.0 - start, start / 2), atol=0.007)
        turning = table.chances['yaw'][cell('yaw', rates.QUIET, TURNING, hold_bin())]
        np.testing.assert_allclose(turning, yaw_chances(back, stop, 1.0 - back - stop), atol=0.012)

    def test_known_chances_come_back_whatever_the_spacing(self):
        rng = np.random.default_rng(1)
        uneven = rng.choice([0.032, 0.043, 0.06], 20000)
        for gap in (BOT_GAP, DEMO_GAP, uneven):
            table = self.table([('all', 1.0, people(rng, 20000, gap, self.START, self.BACK, self.STOP))])
            self.check(table, self.START, self.BACK, self.STOP)
            self.assertAlmostEqual(float(table.facts['spacing'][0]), float(np.mean(gap)), places=3)

    def test_the_time_of_a_choice_is_that_up_to_the_next_decision(self):
        """People here rest for long decisions and turn for short ones, so the gap before each is the other kind's."""
        rng = np.random.default_rng(17)
        turn = np.tile([0, 1, 0, -1], 5000)
        gap = np.where(turn == 0, 0.06, 0.032)
        table = self.table([('all', 1.0, people(rng, 20000, gap, self.START, self.BACK, self.STOP, turn))])
        self.check(table, self.START, self.BACK, self.STOP)

    def test_decisions_without_the_one_that_followed_do_not_count(self):
        gap = np.array([0.03, 0.04, 0.05, 0.06, 0.05, 0.04, 0.03, 0.05])
        samples = people(np.random.default_rng(18), 8, gap, 0.1, 0.1, 0.1)
        samples['episode'][3:] = 2  # the third row's next is of another life
        samples['time'][6:] += 0.05  # a decision is missing after the sixth
        samples['features'][5, PREVIOUS + rates.PREVIOUS_KNOWN] = 0.0  # what the fifth lasted is not told
        gaps = rates.own_gaps(samples, rates.find_cells(samples['features']))
        np.testing.assert_allclose(gaps, [0.03, 0.04, 0.0, 0.06, 0.0, 0.0, 0.03, 0.0], atol=1e-4)
        # Late in a recording times are rounded to 8 ms.
        samples['time'] += 100_000.0
        np.testing.assert_allclose(rates.own_gaps(samples, rates.find_cells(samples['features'])), gaps)

    def test_leaving_chance_of_uneven_decisions(self):
        rng = np.random.default_rng(2)
        spacing = rng.uniform(0.5, 3.0, 200_000)
        for chance in (0.002, 0.1, 0.6):
            leaves = rng.random(len(spacing)) < 1.0 - (1.0 - chance) ** spacing
            self.assertAlmostEqual(rates.leaving_chance(leaves, spacing) / chance, 1.0,
                                   delta=0.15 if chance < 0.01 else 0.02)
        self.assertEqual(rates.leaving_chance(np.zeros(5, bool), np.ones(5)), 0.0)
        self.assertEqual(rates.leaving_chance(np.ones(5, bool), np.ones(5)), 1.0)

    def test_groups_count_by_weight_not_by_rows(self):
        rng = np.random.default_rng(3)
        many = people(rng, 20000, DEMO_GAP, 0.04, 0.02, 0.10)
        few = people(rng, 16000, BOT_GAP, 0.12, 0.06, 0.20)
        # Only the second group ever knew of an enemy: there it counts alone.
        put_enemy(few['features'][:4000], visible=0.0, age=3.0)
        table = self.table([('many', 1.0, many), ('few', 3.0, few)])
        self.check(table, 0.25 * 0.04 + 0.75 * 0.12, 0.25 * 0.02 + 0.75 * 0.06, 0.25 * 0.10 + 0.75 * 0.20)
        known = cell('yaw', rates.KNOWN, AFTER_SMALL, hold_bin())
        self.assertEqual(table.rows['yaw'][0, known], 0)
        self.assertAlmostEqual(table.chances['yaw'][known, rates.YAW_REST], 1.0 - 0.12, delta=0.03)
        self.assertEqual(table.rows['yaw'].sum(axis=1).tolist(), [19999, 15999])

    def test_the_view_before_a_round_is_counted_apart(self):
        rng = np.random.default_rng(20)
        samples = people(rng, 20000, DEMO_GAP, 0.04, 0.02, 0.10)
        samples[10000:] = people(rng, 10000, DEMO_GAP, 0.16, 0.06, 0.20)
        samples['time'] = np.arange(20000) * DEMO_GAP
        before_a_round(samples['features'][10000:])
        table = self.table([('all', 1.0, samples)])
        self.check(table, 0.04, 0.02, 0.10)
        waiting = table.chances['yaw'][cell('yaw', rates.BEFORE, AFTER_SMALL, hold_bin())]
        np.testing.assert_allclose(waiting, yaw_chances(0.08, 0.84, 0.08), atol=0.012)
        self.assertEqual(table.rows['yaw'].sum(), 19999)
        self.assertEqual(table.rows['forward'].sum(), 10000)

    def test_few_rows_make_no_cell_and_names_stay_out(self):
        rng = np.random.default_rng(4)
        samples = people(rng, 2000, DEMO_GAP, 0.1, 0.1, 0.1)
        put_enemy(samples['features'][:rates.MIN_PEOPLE_ROWS - 1])
        table = self.table([('all', 1.0, samples)])
        for name in rates.CHANNELS:
            rows = table.rows[name][0]
            if name in rates.KEYS:
                rows = np.repeat(rows.reshape(-1, rates.MOMENTS).sum(axis=1), rates.MOMENTS)
            np.testing.assert_array_equal(np.isnan(table.chances[name]).any(axis=1), rows < rates.MIN_PEOPLE_ROWS)
        self.assertGreater(table.rows['fire'].sum(), 0)
        self.assertEqual(table.facts['recording_rows'].tolist(), [2000])
        self.assertRegex(str(table.facts['recordings'][0]), '^[0-9a-f]{16}$')

    def test_keys_are_counted_apart_by_the_last_shot(self):
        """Where nobody has the rows for a last shot, the cell takes the chances of all of them together."""
        rng = np.random.default_rng(21)
        count = 20000
        samples = people(rng, count, BOT_GAP, 0.1, 0.1, 0.1)
        firing = np.arange(count) % 2 == 0
        features = samples['features']
        features[:, PREVIOUS + rates.PREVIOUS_ATTACK] = firing
        features[~firing, PREVIOUS + rates.HOLD_ATTACK] = 4.0
        few = np.arange(1, 2 * rates.MIN_PEOPLE_ROWS - 1, 2)
        features[few, PREVIOUS + rates.HOLD_ATTACK] = 0.1
        samples['forward'] = np.where(rng.random(count) < np.where(firing, 0.02, 0.2), 2, 1)
        table = self.table([('all', 1.0, samples)])
        place = (rates.QUIET, 1, hold_bin(), 0)
        chances = table.chances['forward'][key_cells('forward', *place), 2]
        np.testing.assert_allclose(chances[[rates.SHOOTING, rates.LONG_AGO]], [0.02, 0.2], atol=0.01)
        np.testing.assert_allclose(chances[1:3], 0.11, atol=0.01)
        # Chances taken from others are whole, too.
        known = table.chances['forward'][~np.isnan(table.chances['forward'][:, 0])]
        np.testing.assert_allclose(known.sum(axis=1), 1.0, atol=1e-6)
        self.assertEqual(table.rows['forward'][0, key_cells('forward', *place)].tolist(),
                         [count // 2, len(few), 0, count // 2 - len(few) - 1])

    def test_keys_are_counted_apart_by_the_pace(self):
        rng = np.random.default_rng(23)
        count = 30000
        samples = people(rng, count, BOT_GAP, 0.1, 0.1, 0.1)
        pace = np.arange(count) % 3
        samples['features'][:, PREVIOUS + rates.HOLD_ATTACK] = 4.0
        samples['features'][:, rates.SELF_SPEED] = np.array([0.0, 100.0, 220.0])[pace] / rates.SPEED_UNITS
        samples['forward'] = np.where(rng.random(count) < np.array([0.02, 0.1, 0.3])[pace], 2, 1)
        table = self.table([('all', 1.0, samples)])
        cells = [cell('forward', rates.QUIET, 1, hold_bin(), 0, rates.LONG_AGO + pace) for pace in range(3)]
        np.testing.assert_allclose(table.chances['forward'][cells, 2], [0.02, 0.1, 0.3], atol=0.015)

    def test_a_group_without_the_rows_leaves_a_last_shot_to_the_other(self):
        rng = np.random.default_rng(22)
        groups = []
        for shot, chance in ((True, 0.02), (False, 0.3)):
            samples = people(rng, 8000, BOT_GAP, 0.1, 0.1, 0.1)
            samples['features'][:, PREVIOUS + rates.PREVIOUS_ATTACK] = shot
            samples['features'][:, PREVIOUS + rates.HOLD_ATTACK] = 4.0
            samples['forward'] = np.where(rng.random(8000) < chance, 2, 1)
            groups.append((str(shot), 1.0, samples))
        chances = self.table(groups).chances['forward']
        cells = key_cells('forward', rates.QUIET, 1, hold_bin(), 0)
        np.testing.assert_allclose(chances[cells, 2], [0.02, 0.16, 0.16, 0.3], atol=0.015)

    def test_maps_are_chosen_whatever_their_spelling(self):
        samples = people(np.random.default_rng(5), 1000, DEMO_GAP, 0.1, 0.1, 0.1)
        self.table([('all', 1.0, samples)], maps=['ROOM'])
        with self.assertRaises(ValueError):
            self.table([('all', 1.0, samples)], maps=['elsewhere'])

    def test_a_table_survives_its_file_and_others_are_refused(self):
        table = self.table([('all', 1.0, people(np.random.default_rng(6), 2000, DEMO_GAP, 0.1, 0.1, 0.1))])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, 'r.npz')
            table.save(path)
            loaded = rates.Rates.load(path)
            for name in rates.CHANNELS:
                np.testing.assert_array_equal(loaded.chances[name], table.chances[name])
                np.testing.assert_array_equal(loaded.rows[name], table.rows[name])
            with np.load(path) as data:
                arrays = dict(data)
            for name, edges in (('hold_edges', rates.HOLD_EDGES), ('shot_edges', rates.SHOT_EDGES),
                                ('pace_edges', rates.PACE_EDGES)):
                np.savez(path, **{**arrays, name: np.array(edges) * 2.0})
                with self.assertRaisesRegex(ValueError, f'made with other {name.replace("_", " ")}'):
                    rates.Rates.load(path)
            # An older table has other arrays as well: only its version counts.
            old = {name: arrays[name] for name in ('yaw_chance', 'hold_edges')}
            for others in ({**arrays, 'version': np.int64(rates.TABLE_VERSION + 1)}, {**old, 'version': np.int64(3)},
                           {**old, 'version': np.int64(4)}, {**old, 'version': np.int64(5)}):
                np.savez(path, **others)
                with self.assertRaisesRegex(ValueError, f"of version {others['version']}, not of version"):
                    rates.Rates.load(path)
            for contents in (b'', b'no table'):
                path.write_bytes(contents)
                with self.assertRaisesRegex(ValueError, 'not a table'):
                    rates.Rates.load(path)


@unittest.skipIf(np is None, 'numpy is not installed')
class CorrectionTest(unittest.TestCase):
    def test_reaches_the_mean_over_unlike_rows(self):
        rng = np.random.default_rng(7)
        masses = np.exp(rng.standard_normal((5000, 3)) * 2.0 + [0.0, 3.0, 0.0])
        target = np.array([0.02, 0.9, 0.08])
        correction = rates.solve_correction(masses, target, 1, 1000.0)
        odds = masses * np.exp(correction)
        np.testing.assert_allclose((odds / odds.sum(axis=1, keepdims=True)).mean(axis=0), target, atol=1e-4)
        self.assertEqual(correction[1], 0.0)

    def test_stops_at_the_limit_and_still_reaches_the_rest(self):
        masses = np.tile([0.3, 0.4, 0.3], (100, 1))
        limit = 6.0
        # The first class would have to fall by a factor of 300 against the second.
        target = np.array([0.001, 0.599, 0.4])
        correction = rates.solve_correction(masses, target, 1, limit)
        self.assertAlmostEqual(correction[0], -np.log(limit))
        odds = masses[0] * np.exp(correction)
        self.assertAlmostEqual(odds[2] / odds.sum(), target[2], places=3)
        never = rates.solve_correction(masses, np.array([0.0, 1.0, 0.0]), 1, limit)
        np.testing.assert_allclose(never, [-np.log(limit), 0.0, -np.log(limit)])

    def test_cells_people_lack_or_bots_seldom_enter_are_left_alone(self):
        rng = np.random.default_rng(8)
        features = feature_rows(1000, hold=np.repeat([0.3, 1.5, 3.0], [500, 450, 50]))
        target = [0.05, 0.9, 0.05]
        table = empty_rates(yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin(hold)), all_speeds(*target))
                                 for hold in (0.3, 3.0)])
        play = rates.Play(bot_records(features))
        values = rng.standard_normal((1000, trainer.OUTPUT_COUNT)).astype(np.float32)
        added = rates.corrections(values, play, table, 1e5, log=lambda _: None)
        self.assertTrue(added[:500, trainer.OUTPUT_YAW:trainer.OUTPUT_PITCH].any())
        self.assertFalse(added[500:].any())
        self.assertFalse(added[:, trainer.OUTPUT_PITCH:].any())
        np.testing.assert_allclose(mean_chance('yaw', values + added, play, slice(500)), target, atol=1e-3)

    def test_against_and_with_follow_the_turn(self):
        rng = np.random.default_rng(9)
        turn = np.repeat([1.0, -1.0], 400)
        table = empty_rates(yaw=[(cell('yaw', rates.QUIET, TURNING, hold_bin()),
                                  all_speeds(0.02, 0.08, 0.9))])
        play = rates.Play(bot_records(feature_rows(800, yaw=turn * TURN_RATE)))
        values = rng.standard_normal((800, trainer.OUTPUT_COUNT)).astype(np.float32)
        values += rates.corrections(values, play, table, 1000.0, log=lambda _: None)
        chance = np.exp(rl.log_softmax(values[:, :trainer.RATE_BIN_COUNT].astype(np.float64)))
        left = chance[:, trainer.RATE_ZERO_BIN + 1:].sum(axis=1)
        self.assertAlmostEqual(np.where(turn > 0, left, 1.0 - left - chance[:, trainer.RATE_ZERO_BIN]).mean(), 0.9,
                               places=3)

    def test_fire_moves_the_button(self):
        features = put_enemy(feature_rows(600, attack=np.repeat([0, 1], 300)))
        table = empty_rates(fire=[(cell('fire', rates.AGAIN, 2, 0), [0.95, 0.05]),
                                  (cell('fire', rates.FIRING, 2, 0), [0.2, 0.8])])
        play = rates.Play(bot_records(features))
        values = np.zeros((600, trainer.OUTPUT_COUNT), np.float32)
        added = rates.corrections(values, play, table, 100.0, log=lambda _: None)
        attack = trainer.OUTPUT_BUTTONS + rl.BUTTON_ATTACK
        chance = rl.sigmoid(added[:, attack])
        np.testing.assert_allclose([chance[:300].mean(), chance[300:].mean()], [0.05, 0.8], atol=1e-3)
        self.assertFalse(np.delete(added, attack, axis=1).any())

    def test_overruled_decisions_do_not_count(self):
        records = bot_records(feature_rows(1000))
        records['overruled'][500:] = rl.PART_VIEW
        table = empty_rates(yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin()), all_speeds(0.05, 0.9, 0.05))])
        play = rates.Play(records)
        values = np.zeros((1000, trainer.OUTPUT_COUNT), np.float32)
        # Were these to count, the mean chance to rest would be far higher.
        values[500:, trainer.RATE_ZERO_BIN] = 20.0
        added = rates.corrections(values, play, table, 1000.0, log=lambda _: None)
        self.assertFalse(added[500:].any())
        np.testing.assert_allclose(mean_chance('yaw', values + added, play, slice(500)), [0.05, 0.9, 0.05], atol=1e-3)
        _, gradient = rates.distance_to(values, values + 1.0 + added[::-1], play.mask)
        self.assertFalse(gradient[500:, :trainer.OUTPUT_FORWARD].any())
        held = bot_records(put_enemy(feature_rows(10)))
        held['flags'] = rl.FLAG_FIRE_HELD
        self.assertFalse(rates.Play(held).mask['fire'].any())

    def test_odds_are_those_drawn_from(self):
        """The recorded offsets and the temperature count, unless the offsets are of rules now off."""
        records = bot_records(feature_rows(400))
        records['offsets'][:, trainer.RATE_ZERO_BIN] = 1.5
        records['temperature'] = 0.5
        network, standardize = small_network(np.random.default_rng(10)), plain_standardizer()
        logits = network.forward(standardize(records['features']))[-1]
        heads = rl.Heads(logits.astype(np.float64), records['offsets'], records['temperature'].astype(np.float64))
        values = rates.Play(records).values(rates.forward_with(network, standardize))
        np.testing.assert_allclose(values, heads.values, rtol=1e-5, atol=1e-5)
        alone = rates.Play(records, ignore_offsets=True).values(rates.forward_with(network, standardize))
        np.testing.assert_allclose(values[:, trainer.RATE_ZERO_BIN] - alone[:, trainer.RATE_ZERO_BIN], 3.0, rtol=1e-5)

    def test_gradient_matches_finite_differences(self):
        rng = np.random.default_rng(11)
        values, target = rng.standard_normal((2, 4, trainer.OUTPUT_COUNT))
        mask = {part: rng.integers(0, 2, 4).astype(np.float64) for part in rl.GROUPS}
        for weights in (None, mask):
            _, gradient = rates.distance_to(values, target, weights)
            step = 1e-6
            for column in (0, trainer.OUTPUT_PITCH + 3, trainer.OUTPUT_FORWARD, trainer.OUTPUT_SIDE + 2,
                           *range(trainer.OUTPUT_WALK, trainer.OUTPUT_COUNT)):
                moved = values.copy()
                moved[2, column] += step
                back = values.copy()
                back[2, column] -= step
                numeric = (rates.distance_to(moved, target, weights)[0]
                           - rates.distance_to(back, target, weights)[0]) / (2.0 * step)
                self.assertAlmostEqual(gradient[2, column], numeric, places=5)

    def test_every_part_counts_by_its_own_weight(self):
        rng = np.random.default_rng(44)
        values, target = rng.standard_normal((2, 5, trainer.OUTPUT_COUNT))
        whole, plain = rates.distance_to(values, target, None)
        buttons = trainer.OUTPUT_BUTTONS
        # The second attack is held with the buttons.
        outputs = {'view': range(trainer.OUTPUT_FORWARD),
                   'move': [*range(trainer.OUTPUT_FORWARD, buttons), buttons + rl.BUTTON_JUMP,
                            buttons + rl.BUTTON_DUCK],
                   'fire': [buttons + rl.BUTTON_ATTACK],
                   'buttons': [buttons + button for button in (rl.BUTTON_ATTACK2, rl.BUTTON_RELOAD, rl.BUTTON_USE)]}
        total = 0.0
        for part, columns in outputs.items():
            alone = {name: rng.random(5) * (name == part) for name in rl.GROUPS}
            _, gradient = rates.distance_to(values, target, alone)
            wanted = np.zeros_like(plain)
            wanted[:, columns] = plain[:, columns] * alone[part][:, None]
            np.testing.assert_allclose(gradient, wanted, atol=1e-12)
            only = {name: np.full(5, float(name == part)) for name in rl.GROUPS}
            total += rates.distance_to(values, target, only)[0]
        self.assertAlmostEqual(total, whole, places=9)


@unittest.skipIf(np is None, 'numpy is not installed')
class FitTest(unittest.TestCase):
    TARGET = (0.06, 0.88, 0.06)
    LONG = (0.01, 0.98, 0.01)

    def setUp(self):
        self.rng = np.random.default_rng(12)
        self.network, self.standardize = small_network(self.rng), plain_standardizer()
        self.features = feature_rows(6000, hold=np.tile([0.3, 1.5], 3000))
        self.features[:, PLACE] = 1.0
        self.held = feature_rows(3000, hold=np.tile([0.3, 1.5], 1500))
        self.held[:, PLACE] = -1.0
        self.table = empty_rates(yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin(0.3)), all_speeds(*self.TARGET)),
                                      (cell('yaw', rates.QUIET, RESTING, hold_bin(1.5)), all_speeds(*self.LONG))])
        self.training = rates.Training(epochs=40, rate=1e-2, limit=20.0, held_share=0.333, held_correction=0.0)

    def fit(self, records, **options):
        play = rates.Play(records, **options)
        rates.fit(self.network, self.standardize, play, self.table, self.held, self.training, self.rng,
                  log=lambda _: None)
        return play, play.values(rates.forward_with(self.network, self.standardize))

    def test_moves_the_chances_and_leaves_the_rest(self):
        forward = rates.forward_with(self.network, self.standardize)
        old, old_held = forward(self.features), forward(self.held)
        play, values = self.fit(bot_records(self.features))
        for first, target in ((0, self.TARGET), (1, self.LONG)):
            rows = slice(first, None, 2)
            np.testing.assert_allclose(mean_chance('yaw', values, play, rows), target, atol=0.006)
            self.assertGreater(abs(mean_chance('yaw', old, play, rows)[1] - target[1]), 0.03)
        everyone = rates.Play(bot_records(self.held))
        np.testing.assert_allclose(mean_chance('yaw', forward(self.held), everyone, slice(None)),
                                   mean_chance('yaw', old_held, everyone, slice(None)), atol=0.01)
        # What the table says nothing of stays, in the bots' situations as well.
        for name in ('forward', 'side'):
            np.testing.assert_allclose(mean_chance(name, values, play, slice(None)),
                                       mean_chance(name, old, play, slice(None)), atol=0.01)

    def test_people_are_held_to_their_own_chances_as_far_as_asked(self):
        """In people's situations as well the mean chance becomes theirs, whatever it takes there."""
        forward = rates.forward_with(self.network, self.standardize)
        everyone = rates.Play(bot_records(self.held))
        rows = slice(0, None, 2)
        start = mean_chance('yaw', forward(self.held), everyone, rows)
        self.assertGreater(abs(start[1] - self.TARGET[1]), 0.03)
        weights, biases = [[value.copy() for value in values] for values in (self.network.weights, self.network.biases)]
        after = []
        for share in (0.0, 0.5, 1.0):
            for values, old in ((self.network.weights, weights), (self.network.biases, biases)):
                for value, first in zip(values, old):
                    value[...] = first
            self.training = self.training._replace(held_correction=share)
            self.fit(bot_records(self.features))
            after.append(mean_chance('yaw', forward(self.held), everyone, rows)[1])
        self.assertAlmostEqual(after[0], start[1], delta=0.03)
        self.assertAlmostEqual(after[2], self.TARGET[1], delta=0.01)
        self.assertGreater(abs(after[1] - after[0]), 0.01)
        self.assertGreater(abs(after[1] - after[2]), 0.01)

    def test_overruled_decisions_do_not_train(self):
        """The rules' decisions look like the bots' own here, and their odds would hold the network back."""
        records = bot_records(self.features)
        records['overruled'][3000:] = rl.PART_VIEW
        play, values = self.fit(records)
        for first, target in ((0, self.TARGET), (1, self.LONG)):
            np.testing.assert_allclose(mean_chance('yaw', values, play, slice(first, 3000, 2)), target, atol=0.01)

    def test_the_odds_drawn_reach_the_target_not_the_network(self):
        records = bot_records(self.features)
        records['offsets'][:, trainer.RATE_ZERO_BIN] = -2.0
        records['temperature'] = 0.8
        self.training = self.training._replace(epochs=80)
        play, values = self.fit(records)
        np.testing.assert_allclose(mean_chance('yaw', values, play, slice(0, None, 2)), self.TARGET, atol=0.01)
        alone = rates.forward_with(self.network, self.standardize)(self.features)
        self.assertGreater(mean_chance('yaw', alone, play, slice(0, None, 2))[1], self.TARGET[1] + 0.02)

    def test_the_gradient_is_that_of_the_odds_drawn(self):
        """Logits were divided by a temperature of each decision's own, and so is what goes back through them."""
        records = bot_records(self.features[:60])
        records['temperature'] = np.tile([0.5, 1.0, 2.0], 20)
        play = rates.Play(records)
        network = self.network
        network.weights, network.biases = [[value.astype(np.float64) for value in values]
                                           for values in (network.weights, network.biases)]
        target = self.rng.standard_normal((60, trainer.OUTPUT_COUNT))
        weights = rates.training_weights(play)

        def distance():
            logits = network.forward(self.standardize(play.features(slice(None))))[-1]
            return rates.distance_to(play.scale_logits(logits, slice(None)), target, weights)[0] / len(play)

        held = rates.People(self.held)
        with mock.patch.object(rl.Adam, 'update') as update:
            rates.train_toward(network, self.standardize, play, target, held,
                               np.zeros((len(held), trainer.OUTPUT_COUNT)),
                               self.training._replace(epochs=1, held_share=0.0), self.rng, log=lambda _: None)
        (gradients, _), step = update.call_args.args, 1e-5
        for values, gradient in zip(network.parameters(), gradients, strict=True):
            flat = values.reshape(-1)
            for index in self.rng.choice(len(flat), min(len(flat), 5), replace=False):
                kept = flat[index]
                flat[index] = kept + step
                above = distance()
                flat[index] = kept - step
                below = distance()
                flat[index] = kept
                self.assertAlmostEqual(gradient.reshape(-1)[index], (above - below) / (2.0 * step), places=6)

    def test_rows_with_an_enemy_in_sight_come_first(self):
        records = bot_records(feature_rows(1000))
        put_enemy(records['features'][:100], slot=3)
        rows = rates.choose_rows(records['features'], 300, self.rng)
        self.assertEqual((len(rows), len(np.unique(rows)), (rows < 100).sum()), (300, 300, 100))
        self.assertEqual((rates.choose_rows(records['features'], 100, self.rng) < 100).sum(), 50)
        put_enemy(records['features'][:900], slot=3)
        self.assertEqual((rates.choose_rows(records['features'], 500, self.rng) < 900).sum(), 400)
        self.assertEqual(len(rates.choose_rows(records['features'], 5000, self.rng)), 1000)

    def test_rows_after_a_shot_come_next(self):
        records = bot_records(feature_rows(1000, hold=4.0))
        features = records['features']
        put_enemy(features[:100])
        features[100:150, PREVIOUS + rates.PREVIOUS_ATTACK] = 1.0
        features[150:300, PREVIOUS + rates.HOLD_ATTACK] = 2.0

        followed = 300

        def taken(count):
            rows = rates.choose_rows(features, count, self.rng, after_shots=True)
            self.assertEqual((len(rows), len(np.unique(rows))), (count, count))
            return int((rows < 100).sum()), int(((rows >= 100) & (rows < followed)).sum())

        self.assertEqual(taken(700), (100, 200))
        # Half of the rows at most, and those in sight before the others.
        self.assertEqual(taken(400), (100, 100))
        self.assertEqual(taken(160), (80, 0))
        # Where there are too few other rows, these make up the rest.
        followed = 950
        features[300:followed, PREVIOUS + rates.HOLD_ATTACK] = 2.0
        self.assertEqual(taken(500), (100, 350))
        self.assertLess((rates.choose_rows(features, 160, self.rng) >= 100).sum(), 81)

    def test_the_trainer_and_the_fit_draw_rows_after_a_shot(self):
        """A tenth of the play follows a shot, and all of it is among the fifth that is drawn."""
        features = feature_rows(1000, hold=4.0)
        features[::10, PREVIOUS + rates.HOLD_ATTACK] = 2.0
        records = bot_records(features)
        with mock.patch.object(rates, 'PLAY_ROWS', 200), mock.patch.object(rates, 'held_people'), \
                mock.patch.object(rates, 'fit') as fit:
            rates.fit_records(self.network, self.standardize, records, records['episode'], self.table, [], None,
                              self.training, self.rng)
        shots = {'trainer': fit.call_args.args[2].cells.shot}
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'r.bbroll').write_bytes(rollout_bytes(records))
            read, _ = rates.sample_rollouts([directory], 200, self.rng, log=lambda _: None)
        shots['fit'] = rates.find_cells(read['features']).shot
        for name, shot in shots.items():
            self.assertEqual((len(shot), (shot != rates.LONG_AGO).sum()), (200, 100), name)

    def test_people_with_an_enemy_in_sight_hold_first(self):
        samples = np.zeros(6000, trainer.sample_dtype(trainer.FEATURE_COUNT))
        put_enemy(samples['features'][::20], slot=2)
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'a.bbtrain').write_bytes(training_bytes(samples))
            held = rates.held_people([directory], None, self.rng, rows=1000)
        visible = held.rows[:, rl.PLAYER_OFFSET + 2 * rl.PLAYER_SLOT_FEATURES + rates.SLOT_VISIBLE] > 0
        # Of three times as many read, one in twenty sees somebody.
        self.assertEqual((len(held), int(visible.sum())), (1000, 150))

    def test_report_gives_chances_a_second_and_shares(self):
        features = put_enemy(feature_rows(800, attack=np.tile([0, 1], 400), forward=np.repeat([0, 1], 400)))
        # A fifth of those who do not fire have not for a while.
        features[::10, PREVIOUS + rates.HOLD_ATTACK] = 2.0
        place = (rates.SIGHT, 1, hold_bin(), 0)
        self.table = empty_rates(
            fire=[(cell('fire', rates.FIRST, 2, 0), [0.98, 0.02]), (cell('fire', rates.AGAIN, 2, 0), [0.88, 0.12]),
                  (cell('fire', rates.FIRING, 2, 0), [0.3, 0.7])],
            side=[(key_cells('side', *place), [0.0, 1.0, 0.0]),
                  (key_cells('side', rates.SIGHT, 1, hold_bin(), 1), [0.0, 1.0, 0.0])],
            forward=[(key_cells('forward', *place), [0.0, 0.95, 0.05]),
                     (key_cells('forward', rates.SIGHT, 2, hold_bin(), 0), [0.02, 0.18, 0.8])])
        lines = []
        play = rates.Play(bot_records(features))
        results = rates.report([('policy', np.zeros((800, trainer.OUTPUT_COUNT), np.float32))], play, self.table,
                               lines.append)
        table, shares, _ = results['people']
        labels = [measure.label for measure in rates.MEASURES]
        self.assertAlmostEqual(table[labels.index('let go of forward'), rates.SIGHT], 0.18 * 32)
        self.assertAlmostEqual(table[labels.index('forward to back'), rates.SIGHT], 0.02 * 32)
        self.assertTrue(np.isnan(table[:, rates.QUIET]).all())
        # In balance as much time begins as ends: 0.05 leave, 0.18 enter; 0.1 enter, 0.3 leave.
        np.testing.assert_allclose(shares, [np.nan, np.nan, 0.02 * 32, 0.12 * 32, 0.18 / 0.23, 0.25])
        np.testing.assert_allclose(results['policy'][1], [np.nan, np.nan, 0.5 * 32, 0.5 * 32, 1 / 9, 0.5])
        self.assertTrue(all(len(line) < 140 for line in lines))

    def test_a_view_that_looks_turned_is_neither_fitted_nor_reported(self):
        """Looks mark the view of the decisions they steer as not the policy's. With all parts fitted, its own turns
        count alone, in the corrections and in the report, while the keys of every decision count."""
        steered = np.arange(1200) % 3 > 0
        features = feature_rows(1200, forward=1)
        records = bot_records(features)
        records['overruled'][steered] = rl.PART_VIEW
        values = np.zeros((1200, trainer.OUTPUT_COUNT), np.float32)
        for head in (trainer.OUTPUT_YAW, trainer.OUTPUT_PITCH):
            values[steered, head + trainer.RATE_ZERO_BIN] = 9.0
        values[steered, trainer.OUTPUT_FORWARD + 1] = 2.0
        table = empty_rates(yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin()), all_speeds(0.05, 0.9, 0.05))],
                            pitch=[(cell('pitch', rates.QUIET, 2, 0), [0.0, 0.1, 0.8, 0.1, 0.0])],
                            forward=[(key_cells('forward', rates.QUIET, 2, hold_bin(), 0), [0.0, 0.1, 0.9])])
        play, own = rates.Play(records), rates.Play(records[~steered])
        added = rates.corrections(values, play, table, 1000.0, log=lambda _: None)
        self.assertFalse(added[steered, :trainer.OUTPUT_FORWARD].any())
        alone = rates.corrections(values[~steered], own, table, 1000.0, log=lambda _: None)
        np.testing.assert_array_equal(added[~steered, :trainer.OUTPUT_FORWARD], alone[:, :trainer.OUTPUT_FORWARD])
        self.assertTrue(alone[:, trainer.OUTPUT_YAW:trainer.OUTPUT_FORWARD].any(axis=1).all())
        self.assertTrue(added[:, trainer.OUTPUT_FORWARD:trainer.OUTPUT_SIDE].any(axis=1).all())
        self.assertFalse(rates.training_weights(play)['view'][steered].any())

        def told(play, values):
            table_of, _, _ = rates.report([('policy', values)], play, table, lambda _: None)['policy']
            return dict(zip((measure.label for measure in rates.MEASURES), table_of[:, rates.QUIET]))

        both, mine = told(play, values), told(own, values[~steered])
        for label in ('start turning', 'start pitching'):
            self.assertAlmostEqual(both[label], mine[label])
            self.assertGreater(both[label], 20.0)
        self.assertGreater(both['let go of forward'], 1.3 * mine['let go of forward'])

    def test_report_tells_turns_and_keys_in_vain(self):
        yaw = np.repeat([0.0, 40.0, -200.0], 300)
        features = feature_rows(900, yaw=yaw, forward=1)
        features[:, rates.EYE_RAYS] = 0.0
        last = np.where(yaw == 0.0, -20.0, 0.0)
        fast = np.zeros(7)
        fast[[0, rates.YAW_REST, -2, -1]] = 0.01, 0.09, 0.2, 0.7
        rested = np.array([0.0, 0.0, 0.03, 0.92, 0.04, 0.01, 0.0])
        self.table = empty_rates(
            yaw=[(cell('yaw', rates.WALL, rates.AFTER[1], hold_bin()), rested),
                 (cell('yaw', rates.WALL, TURNING, hold_bin()), yaw_chances(0.02, 0.08, 0.9)),
                 (cell('yaw', rates.WALL, rates.TURNING[2], hold_bin()), fast)],
            forward=[(key_cells('forward', rates.VAIN, 2, hold_bin(), 0), [0.05, 0.1, 0.85])])
        play = rates.Play(bot_records(features), last=last)
        table, numbers, _ = rates.report([('policy', np.zeros((900, trainer.OUTPUT_COUNT), np.float32))], play,
                                      self.table, lambda _: None)['people']
        labels = [measure.label.strip() for measure in rates.MEASURES]
        for label, chance in (('start turning', 0.08), ('back within 1 s', 0.03), ('on within 1 s', 0.05),
                              ('turn back', 0.015), ('stop turning', 0.085), ('turn fast', 0.0), ('slow down', 0.2)):
            self.assertAlmostEqual(table[labels.index(label), rates.WALL], chance * 32, places=6, msg=label)
        self.assertAlmostEqual(numbers[0], 0.15 * 32)

    def test_report_tells_how_stands_are_left_by_the_last_shot(self):
        """Only stands count, by the chance that either pair of keys is pressed; walking rows do not."""
        features = feature_rows(1200, attack=np.tile([1, 0], 600), forward=np.repeat([0, 1], 600), hold=4.0)
        put_enemy(features[300:600])
        long = hold_bin(4.0)
        cells = {'forward': [], 'side': []}
        for situation, by_shot in ((rates.QUIET, (0.1, 0.3)), (rates.SIGHT, (0.05, 0.2))):
            for shot, chance in zip((rates.SHOOTING, rates.LONG_AGO), by_shot):
                cells['forward'].append((cell('forward', situation, 1, long, 0, shot), [0.0, 1.0 - chance, chance]))
                cells['side'].append((cell('side', situation, 1, long, 0, shot), [0.25, 0.5, 0.25]))
        self.table = empty_rates(**cells)
        lines = []
        results = rates.report([('policy', np.zeros((1200, trainer.OUTPUT_COUNT), np.float32))],
                               rates.Play(bot_records(features)), self.table, lines.append)
        stands = results['people'][2]
        self.assertEqual(stands.shape, (len(rates.STAND_SITUATIONS), rates.SHOTS))
        nobody = [np.nan] * 2
        expected = {rates.QUIET: [0.55, *nobody, 0.65], rates.GONE: [np.nan] * 4, rates.SIGHT: [0.525, *nobody, 0.6]}
        for row, situation in zip(stands, rates.STAND_SITUATIONS):
            np.testing.assert_allclose(row, np.array(expected[situation]) * rates.DECISIONS_A_SECOND)
        # One key of three each: a stand is kept with one chance in nine.
        np.testing.assert_allclose(results['policy'][2][0, [rates.SHOOTING, rates.LONG_AGO]], 32 * 8 / 9)
        first = next(number for number, line in enumerate(lines) if line.startswith('leaving a stand'))
        self.assertEqual([line.split('  ')[0] for line in lines[first + 2:first + 5]],
                         ['quiet', 'just gone', 'in sight'])
        for name in rates.SHOT_NAMES:
            self.assertIn(name, lines[first])

    def test_a_stand_is_one_of_both_pairs_of_keys(self):
        """Who holds a key of one pair does not stand, though people's chances are known there for both."""
        features = feature_rows(900, forward=np.repeat([0, 1, 0], 300), side=np.repeat([0, 0, 1], 300), hold=4.0)
        long = hold_bin(4.0)
        keep, leave = [0.05, 0.9, 0.05], [0.5, 0.0, 0.5]
        cells = [(cell(name, rates.QUIET, state, long, other), chances) for name in rates.KEYS
                 for state, other, chances in ((1, 0, keep), (1, 1, leave), (2, 0, leave))]
        half = len(cells) // 2
        self.table = empty_rates(forward=cells[:half], side=cells[half:])
        play = rates.Play(bot_records(features))
        people = rates.table_chances(play, self.table)
        for name in rates.KEYS:
            self.assertFalse(np.isnan(people[name]).any())
        stands = rates.report([], play, self.table, lambda _: None)['people'][2]
        self.assertAlmostEqual(stands[rates.STAND_SITUATIONS.index(rates.QUIET), rates.LONG_AGO],
                               (1.0 - 0.9 * 0.9) * rates.DECISIONS_A_SECOND)

    def test_report_tells_the_time_before_a_round_apart(self):
        features = feature_rows(600)
        before_a_round(features[300:])
        self.table = empty_rates(yaw=[(cell('yaw', situation, RESTING, hold_bin()), all_speeds(*chances))
                                      for situation, chances in ((rates.QUIET, self.TARGET),
                                                                 (rates.BEFORE, self.LONG))])
        lines = []
        table, _, _ = rates.report([], rates.Play(bot_records(features)), self.table, lines.append)['people']
        starts = table[[measure.label for measure in rates.MEASURES].index('start turning')]
        np.testing.assert_allclose(starts[[rates.QUIET, rates.BEFORE]], [0.12 * 32, 0.02 * 32])
        self.assertIn(rates.VIEW_SITUATIONS[rates.BEFORE], lines[0])

    def test_fewer_quick_turns_back(self):
        quiet, sight = rates.QUIET, rates.SIGHT
        turning, rested = [0.1, 0.02, 0.03, 0.15, 0.2, 0.4, 0.1], [0.04, 0.02, 0.05, 0.8, 0.05, 0.02, 0.02]
        places = [(quiet, TURNING), (quiet, AFTER_SMALL), (quiet, RESTING), (sight, TURNING), (rates.WALL, TURNING),
                  (rates.BEFORE, TURNING)]
        cells = [cell('yaw', *place, hold_bin()) for place in places]
        table = empty_rates(yaw=[*zip(cells[:4], (turning, rested, rested, turning)), (cells[5], turning)])
        fewer = rates.fewer_turns_back(table, 0.5).chances['yaw']
        # What is no longer turned back goes on: at the speed it had, or at rest.
        np.testing.assert_allclose(fewer[cells[0]], [0.05, 0.01, 0.03, 0.15, 0.2, 0.46, 0.1])
        np.testing.assert_allclose(fewer[cells[1]], [0.02, 0.01, 0.05, 0.83, 0.05, 0.02, 0.02])
        np.testing.assert_array_equal(fewer[cells[5]], fewer[cells[0]])
        for untouched in cells[2:5]:
            np.testing.assert_array_equal(fewer[untouched], table.chances['yaw'][untouched])
        np.testing.assert_allclose(table.chances['yaw'][cells[0]], turning)
        self.assertIs(rates.fewer_turns_back(table, 1.0), table)

        # A fit asks for them.
        features = feature_rows(4000, yaw=TURN_RATE)
        self.table = empty_rates(yaw=[(cells[0], turning)])
        self.held = features
        self.training = self.training._replace(limit=1e4, held_share=0.0, turn_back=0.5)
        play, values = self.fit(bot_records(features))
        chances = rates.class_chances('yaw', values, play.cells.turns_right).mean(axis=0)
        np.testing.assert_allclose(chances, fewer[cells[0]], atol=0.02)

    def test_keys_held_in_vain_count_more(self):
        features = feature_rows(6, forward=np.array([1, 1, 1, 0, 0, 1]), side=np.array([0, 0, 0, 1, 0, 0]))
        features[:, PREVIOUS + rates.HOLD_ATTACK] = 4.0
        features[1:, rates.EYE_RAYS:rates.EYE_RAYS + rates.RAYS] = 0.0
        records = bot_records(features)
        records['overruled'][2] = rl.PART_MOVE
        records['overruled'][5] = rl.PART_VIEW
        weights = rates.training_weights(rates.Play(records))
        more = rates.VAIN_WEIGHT
        self.assertGreater(more, 1.0)
        self.assertEqual(weights['move'].tolist(), [1, more, 0, more, 1, more])
        self.assertEqual(weights['view'].tolist(), [1, 1, 1, 1, 1, 0])

    def test_rows_after_a_shot_out_of_sight_count_more(self):
        features = feature_rows(6, hold=4.0)
        features[:5, PREVIOUS + rates.HOLD_ATTACK] = [0.1, 2.0, 2.0, 2.0, 3.5]
        put_enemy(features[2:3])
        records = bot_records(features)
        records['overruled'][3] = rl.PART_MOVE
        weights = rates.training_weights(rates.Play(records))
        more = rates.AFTER_SHOT_WEIGHT
        self.assertGreater(more, 1.0)
        self.assertEqual(weights['move'].tolist(), [more, more, 1, 0, 1, 1])
        self.assertEqual(weights['view'].tolist(), [1] * 6)
        self.assertEqual(weights['fire'].tolist(), [1] * 6)

    def test_people_are_held_to_what_was_asked_for(self):
        """In people's situations too a fit asks for fewer turns back, and corrects only the parts it moves."""
        features = feature_rows(4000, yaw=TURN_RATE, forward=1)
        turning = yaw_chances(0.2, 0.2, 0.6)
        self.table = empty_rates(yaw=[(cell('yaw', rates.QUIET, TURNING, hold_bin()), turning)],
                                 forward=[(key_cells('forward', rates.QUIET, 2, hold_bin(), 0), [0.02, 0.5, 0.48])])
        self.held = features
        old = rates.forward_with(self.network, self.standardize)(features)
        targets = []

        def keep(network, standardize, play, target, held, held_target, *rest):
            targets.append((target, held_target))

        with mock.patch.object(rates, 'train_toward', keep):
            for name in ('view', 'all'):
                self.training = self.training._replace(limit=1e6, held_correction=1.0, turn_back=0.5,
                                                       parts=rates.PARTS[name])
                play, _ = self.fit(bot_records(features))
        for pair in targets:
            for target in pair:
                np.testing.assert_allclose(mean_chance('yaw', target, play, slice(None)), [0.1, 0.2, 0.7], atol=1e-3)
        for target in targets[0]:
            np.testing.assert_array_equal(target[:, trainer.OUTPUT_FORWARD:], old[:, trainer.OUTPUT_FORWARD:])
        for target in targets[1]:
            np.testing.assert_allclose(mean_chance('forward', target, play, slice(None)), [0.02, 0.5, 0.48], atol=1e-3)

    def test_parts_are_fitted_alone(self):
        features = feature_rows(4000, forward=1)
        self.table = empty_rates(
            yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin()), all_speeds(*self.TARGET))],
            forward=[(key_cells('forward', rates.QUIET, 2, hold_bin(), 0), [0.02, 0.5, 0.48])])
        self.features = self.held = features
        self.assertEqual(sorted(rates.PARTS['view'] + rates.PARTS['keys']), sorted(rl.GROUPS))
        start = [value.copy() for value in self.network.parameters()]
        for name, moved, held in (('view', 'yaw', 'forward'), ('keys', 'forward', 'yaw')):
            for value, first in zip(self.network.parameters(), start):
                value[...] = first
            old = rates.forward_with(self.network, self.standardize)(features)
            self.training = self.training._replace(parts=rates.PARTS[name], held_share=0.0)
            play, values = self.fit(bot_records(features))
            wanted = {'yaw': self.TARGET, 'forward': (0.02, 0.5, 0.48)}[moved]
            np.testing.assert_allclose(mean_chance(moved, values, play, slice(None)), wanted, atol=0.01)
            np.testing.assert_allclose(mean_chance(held, values, play, slice(None)),
                                       mean_chance(held, old, play, slice(None)), atol=0.005)

    def test_the_bots_turns_are_known_whatever_the_rows_chosen(self):
        """Files hold decisions of several bots side by side; the turn before a rest is of the same bot's."""
        records = bot_records(feature_rows(10, yaw=np.repeat([0.0, 0.0, 320.0, 0.0, 0.0], 2) * np.tile([1, -1], 5)))
        records['episode'] = np.tile([5, 9], 5)
        records['time'] = np.repeat(np.arange(5) * BOT_GAP, 2)
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, 'r.bbroll').write_bytes(rollout_bytes(records))
            read, last = rates.sample_rollouts([directory], 100, self.rng, log=lambda _: None)
        self.assertEqual(len(read), 10)
        turned = 320 * BOT_GAP
        for episode, way in ((5, 1.0), (9, -1.0)):
            mine = read['episode'] == episode
            order = np.argsort(read['time'][mine])
            np.testing.assert_allclose(last[mine][order], [0.0, 0.0, 0.0, way * turned, way * turned], rtol=1e-3)


@unittest.skipIf(np is None, 'numpy is not installed')
class FightKeysTest(unittest.TestCase):
    """The keys of another policy, in and just after fights."""

    def setUp(self):
        self.rng = np.random.default_rng(24)
        self.standardize = plain_standardizer()
        self.features = feature_rows(400, forward=np.tile([0, 1, -1, 0], 100), side=np.tile([0, 0, 1, -1], 100),
                                     hold=4.0)
        self.features[:, PLACE] = self.rng.standard_normal(400)
        self.fighting = np.arange(400) < 200
        put_enemy(self.features[:200])

    def network(self):
        network = small_network(self.rng)
        network.biases[-1][trainer.OUTPUT_FORWARD:trainer.OUTPUT_WALK] = self.rng.standard_normal(6) * 2.0
        return network

    def test_the_chance_to_leave_is_that_of_a_shorter_decision(self):
        """Repeated as often as decisions fit, both leave a key as often, and leave it for the same keys."""
        logits = self.rng.standard_normal((50, 3)) * 3.0
        held = self.rng.integers(0, 3, 50)
        rows = np.arange(50)
        for seconds in (trainer.DECISION_SECONDS, 0.044, 0.1):
            old = np.exp(rl.log_softmax(logits))
            new = np.exp(rates.within_a_decision(logits, held, seconds))
            np.testing.assert_allclose(new.sum(axis=1), 1.0)
            np.testing.assert_allclose(new[rows, held] ** (seconds / trainer.DECISION_SECONDS), old[rows, held])
            for others in (new, old):
                others[rows, held] = 0.0
                others /= others.sum(axis=1, keepdims=True)
            np.testing.assert_allclose(new, old)
        # A key all but certain to be held, or to be let go, keeps finite odds.
        for sure in ([[200.0, 0.0, 0.0]], [[-800.0, 0.0, 0.0]]):
            for key in range(3):
                self.assertTrue(np.isfinite(rates.within_a_decision(np.array(sure), np.array([key]), 0.044)).all())

    def test_the_key_held_is_the_one_kept_for_longer(self):
        """The shorter decision raises the chance of the key that the inputs say is held, forward as well as back."""
        network = self.network()
        network.weights[-1][:] = 0.0
        chances = np.array([0.2, 0.5, 0.3])
        for start in rates.KEY_HEADS.values():
            network.biases[-1][start:start + trainer.MOVE_CLASS_COUNT] = np.log(chances)
        held = np.array([1, -1, 0])
        logits = rates.FightKeys(network, self.standardize, 0.044).logits(
            feature_rows(3, forward=held, side=-held))
        for name, keys in (('forward', held), ('side', -held)):
            for row, key in enumerate(keys + 1):
                stay = chances[key] ** (trainer.DECISION_SECONDS / 0.044)
                wanted = chances * (1.0 - stay) / (1.0 - chances[key])
                wanted[key] = stay
                np.testing.assert_allclose(np.exp(logits[name][row]), wanted, rtol=1e-5, err_msg=f'{name} {key}')

    def test_only_the_keys_of_fights_are_the_others(self):
        own, other = self.network(), self.network()
        forward = rates.forward_with(own, self.standardize)
        keys = rates.FightKeys(other, self.standardize, trainer.DECISION_SECONDS)
        mixed = keys.teacher(forward)(self.features)
        plain, others = forward(self.features), rates.forward_with(other, self.standardize)(self.features)
        np.testing.assert_array_equal(mixed[~self.fighting], plain[~self.fighting])
        rest = np.ones(trainer.OUTPUT_COUNT, bool)
        for start in rates.KEY_HEADS.values():
            columns = slice(start, start + trainer.MOVE_CLASS_COUNT)
            rest[columns] = False
            np.testing.assert_allclose(rl.log_softmax(mixed[self.fighting, columns]),
                                       rl.log_softmax(others[self.fighting, columns]), atol=1e-5)
        np.testing.assert_array_equal(mixed[:, rest], plain[:, rest])

    def test_a_fit_learns_them_and_the_table_still_counts(self):
        own, other = self.network(), self.network()
        forward = rates.forward_with(own, self.standardize)
        keys = rates.FightKeys(other, self.standardize, 0.044)
        old, wanted = forward(self.features), keys.teacher(forward)(self.features)
        table = empty_rates(yaw=[(cell('yaw', rates.QUIET, RESTING, hold_bin(4.0)), all_speeds(0.1, 0.8, 0.1))])
        training = rates.Training(epochs=1500, rate=1e-2, limit=20.0, held_share=0.3, held_correction=0.0)
        play = rates.Play(bot_records(self.features))
        rates.fit(own, self.standardize, play, table, self.features, training, self.rng, lambda _: None,
                  teacher=keys.teacher(forward))
        values = forward(self.features)
        for name in rates.KEYS:
            chances = [rates.class_chances(name, each, play.cells.turns_right) for each in (values, wanted, old)]
            for rows in (self.fighting, ~self.fighting):
                self.assertLess(np.abs(chances[0] - chances[1])[rows].mean(), 0.03)
            self.assertGreater(np.abs(chances[1] - chances[2])[self.fighting].mean(), 0.1)
        np.testing.assert_allclose(mean_chance('yaw', values, play, ~self.fighting), [0.1, 0.8, 0.1], atol=0.03)


@unittest.skipIf(np is None, 'numpy is not installed')
class CommandTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        folder = self.folder = Path(self.directory.name)
        rng = np.random.default_rng(13)
        samples = people(rng, 3000, DEMO_GAP, 0.05, 0.02, 0.1)
        samples['features'][:, PLACE] = -1.0
        (folder / 'a.bbtrain').write_bytes(training_bytes(samples))
        (folder / 'b.bbtrain').write_bytes(training_bytes(people(rng, 3000, BOT_GAP, 0.1, 0.04, 0.2)))
        played = bot_records(feature_rows(3000, yaw=np.tile([0.0, 40.0], 1500)))
        played['features'][:, PLACE] = 1.0
        (folder / 'r.bbroll').write_bytes(rollout_bytes(played))
        self.networks = {}
        for name in ('view', 'keys', 'other'):
            standardize = plain_standardizer()
            if name == 'other':
                standardize.scale[300] = 0.0
            self.networks[name] = small_network(rng)
            self.networks[name].biases[-1] += rng.standard_normal(trainer.OUTPUT_COUNT).astype(np.float32)
            trainer.write_model(folder / f'{name}.bbmodel', self.networks[name], standardize, rl.model_reference())

    def run_main(self, *arguments):
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertEqual(rates.main([str(argument) for argument in arguments]), 0)
        return output.getvalue()

    def refuse(self, *arguments):
        errors = io.StringIO()
        with redirect_stderr(errors), redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
            rates.main([str(argument) for argument in arguments])
        return errors.getvalue()

    def test_table_fit_show_and_merge(self):
        folder = self.folder
        table = folder / 'rates.npz'
        self.run_main('table', '--output', table, '--group', 'pros', 1, folder / 'a.bbtrain',
                      '--group', 'public', 1, folder / 'b.bbtrain')
        loaded = rates.Rates.load(table)
        self.assertEqual(loaded.facts['groups'].tolist(), ['pros', 'public'])
        common = ('--rates', table, '--humans', folder / 'a.bbtrain', '--held-correction', 0, '--epochs', 2)
        text = self.run_main('fit', *common, '--policy', folder / 'view.bbmodel', '--output', folder / 'fit.bbmodel',
                             '--', folder / 'r.bbroll')
        self.assertIn('start turning', text)
        fitted, _ = trainer.read_model(folder / 'fit.bbmodel')
        self.assertFalse(np.array_equal(fitted.weights[0], self.networks['view'].weights[0]))
        self.assertIn('policy', self.run_main('show', '--rates', table, '--policy', folder / 'fit.bbmodel',
                                              folder / 'r.bbroll'))

        self.run_main('merge', *common[:-1], 60, '--rate', 1e-2, '--view', folder / 'view.bbmodel', '--keys',
                      folder / 'keys.bbmodel', '--output', folder / 'merged.bbmodel', '--', folder / 'r.bbroll')
        merged, standardize = trainer.read_model(folder / 'merged.bbmodel')
        held = trainer.TrainingFile(folder / 'a.bbtrain').samples['features']
        everyone = rates.Play(bot_records(held))
        chances = {name: {channel: rates.class_chances(channel, everyone.values(
            rates.forward_with(network, standardize)), everyone.cells.turns_right) for channel in rates.CHANNELS}
                   for name, network in {**self.networks, 'merged': merged}.items()}

        def apart(first, second, channel):
            return np.abs(chances[first][channel] - chances[second][channel]).mean()

        for channel, teacher, other in (('yaw', 'view', 'keys'), ('pitch', 'view', 'keys'), ('forward', 'keys', 'view'),
                                        ('side', 'keys', 'view'), ('fire', 'keys', 'view')):
            self.assertLess(apart('merged', teacher, channel), 0.3 * apart(teacher, other, channel), channel)

        self.assertIn('standardize', self.refuse('merge', *common, '--view', folder / 'view.bbmodel', '--keys',
                                                 folder / 'other.bbmodel', '--output', folder / 'x.bbmodel', '--',
                                                 folder / 'r.bbroll'))
        self.assertFalse((folder / 'x.bbmodel').exists())

    def test_a_fit_takes_the_keys_of_fights_from_another_policy(self):
        folder = self.folder
        table = folder / 'rates.npz'
        self.run_main('table', '--output', table, folder / 'a.bbtrain')
        played = rl.read_rollout(folder / 'r.bbroll')
        put_enemy(played['features'])
        (folder / 'r.bbroll').write_bytes(rollout_bytes(played))
        common = ('fit', '--rates', table, '--humans', folder / 'a.bbtrain', '--policy', folder / 'view.bbmodel',
                  '--output', folder / 'x.bbmodel')
        text = self.run_main(*common, '--epochs', 60, '--rate', 1e-2, '--held-correction', 0, '--key-reference',
                             folder / 'keys.bbmodel', '--key-seconds', BOT_GAP, '--', folder / 'r.bbroll')
        self.assertIn('leaving a stand', text)
        learned, standardize = trainer.read_model(folder / 'x.bbmodel')
        play = rates.Play(played)
        chances = {name: rates.class_chances('side', play.values(rates.forward_with(network, standardize)),
                                             play.cells.turns_right).mean(axis=0)
                   for name, network in {**self.networks, 'learned': learned}.items()}
        np.testing.assert_allclose(chances['learned'], chances['keys'], atol=0.03)
        self.assertGreater(np.abs(chances['view'] - chances['keys']).max(), 0.1)

        with mock.patch.object(rates, 'fit') as fit:
            self.run_main(*common, '--', folder / 'r.bbroll')
        self.assertIsNone(fit.call_args.kwargs['teacher'])
        for value in ('0', '-1', 'nan', '1.5'):
            self.assertIn('--key-seconds', self.refuse(*common, '--key-reference', folder / 'keys.bbmodel',
                                                       f'--key-seconds={value}', '--', folder / 'r.bbroll'))

    def test_offsets_count_unless_ignored(self):
        """Rollouts of rules still on tell odds with the rules' share, which --ignore-offsets takes away: then all is
        as if there had been none."""
        folder = self.folder
        table = folder / 'rates.npz'
        self.run_main('table', '--output', table, folder / 'a.bbtrain')
        records = rl.read_rollout(folder / 'r.bbroll')
        records['offsets'][:, trainer.RATE_ZERO_BIN] = 2.0
        (folder / 'ruled.bbroll').write_bytes(rollout_bytes(records))
        policy = ('--policy', folder / 'view.bbmodel')
        shown, models = {}, {}
        for name, rollout, options in (('none', 'r', ()), ('counted', 'ruled', ()),
                                       ('ignored', 'ruled', ('--ignore-offsets',))):
            shown[name] = self.run_main('show', '--rates', table, *policy, *options, folder / f'{rollout}.bbroll')
            for command, start in (('fit', policy), ('merge', ('--view', folder / 'view.bbmodel', '--keys',
                                                               folder / 'keys.bbmodel'))):
                self.run_main(command, '--rates', table, *options, *start, '--epochs', 1, '--output',
                              folder / 'x.bbmodel', '--humans', folder / 'a.bbtrain', '--',
                              folder / f'{rollout}.bbroll')
                models[command, name] = (folder / 'x.bbmodel').read_bytes()
        self.assertEqual(shown['none'], shown['ignored'])
        self.assertNotEqual(shown['none'], shown['counted'])
        for command in ('fit', 'merge'):
            self.assertEqual(models[command, 'none'], models[command, 'ignored'])
            self.assertNotEqual(models[command, 'none'], models[command, 'counted'])

    def test_wrong_held_corrections_are_refused(self):
        for value in ('-0.1', '1.1', 'nan'):
            self.assertIn('--held-correction', self.refuse(
                'fit', '--rates', self.folder / 'none.npz', '--policy', self.folder / 'view.bbmodel', '--output',
                self.folder / 'x.bbmodel', '--humans', self.folder, f'--held-correction={value}', '--', self.folder))

    def test_a_wrong_share_of_turns_back_is_refused(self):
        for value in ('0', '-0.5', '1.1', 'nan'):
            self.assertIn('--turn-back', self.refuse(
                'fit', '--rates', self.folder / 'none.npz', '--policy', self.folder / 'view.bbmodel', '--output',
                self.folder / 'x.bbmodel', '--humans', self.folder, f'--turn-back={value}', '--', self.folder))

    def test_the_commands_options_reach_the_fit(self):
        folder = self.folder
        self.run_main('table', '--output', folder / 'rates.npz', folder / 'a.bbtrain')
        records = rl.read_rollout(folder / 'r.bbroll')
        records['time'] = np.arange(len(records)) * BOT_GAP
        (folder / 'r.bbroll').write_bytes(rollout_bytes(records))
        with mock.patch.object(rates, 'fit') as fit:
            self.run_main('fit', '--rates', folder / 'rates.npz', '--policy', folder / 'view.bbmodel', '--output',
                          folder / 'x.bbmodel', '--humans', folder / 'a.bbtrain', '--parts', 'view', '--turn-back',
                          0.3, '--', folder / 'r.bbroll')
        play, held, training = (fit.call_args.args[place] for place in (2, 4, 5))
        self.assertEqual((training.parts, training.turn_back), (('view',), 0.3))
        # Bots here turn every other decision and people rest after turns: both remember them.
        for side in (play, held):
            state = np.unravel_index(side.cells.index['yaw'], rates.CHANNELS['yaw'].shape)[1]
            self.assertGreater(np.isin(state, rates.AFTER).sum(), 500)

    def test_wrong_groups_are_refused(self):
        folder = self.folder
        for arguments in (('--group', 'pros', 1, folder, '--', folder), (), ('--group', 'pros', 'many', folder),
                          ('--group', 'pros', 0, folder), ('--group', 'pros', 1)):
            self.assertIn('error', self.refuse('table', '--output', folder / 'x.npz', *arguments))


if __name__ == '__main__':
    unittest.main()
