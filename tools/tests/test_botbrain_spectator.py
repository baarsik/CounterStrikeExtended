"""Check what a spectator sees of play, on made-up paths written as a server's play record and as HLTV's snapshots."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_detect as detect
import botbrain_spectator as spectator
from test_botbrain_detect import WINDOW, play, play_bytes, play_rows

np = detect.np
# As snapshot_file.h and botbrain.h have it, not as the tool does.
FRAME = struct.Struct('<fIIIIfIiiff28s28s')
PLAYER = struct.Struct('<iiI3f3f3f3fffii')
ALIVE = 1
DUCKING = 4
NOBODY = 0xFFFFFFFF
# How public servers' HLTV spaces its frames, in seconds, and how finely it stores places and angles.
HLTV_STEPS = (0.034, 0.068, 0.034, 0.069, 0.067)
PLACE_STEP = 1.0 / 32.0
ANGLE_STEP = 360.0 / 65536.0
PITCH_SCALE = 3.0
PLAY_STEPS = (0.04, 0.045, 0.043, 0.05, 0.037)
ROW = 0.05


def snapshot_bytes(frames, version=4, header_bytes=132, flags=1, map_name=b'DE_Test'):
    """A .bbsnap file: frames of (time, [(entity, team, flags, place, pitch, yaw)])."""
    header = struct.pack('<8sII64s32siiIII', b'BBSNAP\0\0', version, header_bytes, map_name, b'cstrike', 48, 0, 32,
                         flags, 0)
    data = [header]
    for time, players in frames:
        data.append(FRAME.pack(time, 0, len(players), NOBODY, 0, 0.0, 0, 0, 0, 0.0, 0.0, b'', b''))
        for entity, team, state, place, pitch, yaw in players:
            # A velocity that is far off, as HLTV's can be: nobody may use it.
            data.append(PLAYER.pack(entity, team, state, *place, 9e3, 9e3, 9e3, pitch, yaw, 0.0, 0.0, 0.0, 0.0,
                                    -1.0, -1.0, 28, -1))
    return b''.join(data)


def clock(steps, begin, end):
    """Times from begin to end, the given steps apart in turn."""
    times = begin + np.concatenate([[0.0], np.cumsum(np.resize(steps, int((end - begin) / min(steps)) + 1))])
    return times[times <= end]


class Way:
    """A made-up way: a speed, the way it goes and the view, each a function of time, in degrees."""

    def __init__(self, speed, heading, yaw, pitch=lambda t: 0.0 * t, up=lambda t: 0.0 * t, end=10.0):
        self.fine = np.arange(0.0, end + 1.0, 0.001)
        self.yaw_of, self.pitch_of, self.up_of = yaw, pitch, up
        angle = np.radians(heading(self.fine))
        self.velocity = np.stack([speed(self.fine) * np.cos(angle), speed(self.fine) * np.sin(angle), up(self.fine)])
        self.place = np.cumsum(self.velocity, axis=1) * 0.001 + np.array([[-700.0], [300.0], [36.0]])

    def places(self, times):
        return np.stack([np.interp(times, self.fine, axis) for axis in self.place], 1)

    def velocities(self, times):
        return np.stack([np.interp(times, self.fine, axis) for axis in self.velocity], 1)

    def play(self, times, entity=3, episode=0, ducking=None):
        """The rows that a server records at these times."""
        rows = play_rows(len(times))
        rows['time'], rows['entity'], rows['episode'] = times, entity, episode
        rows['x'], rows['y'], rows['z'] = self.places(times).T
        velocity, yaw = self.velocities(times), np.radians(self.yaw_of(times))
        rows['velForward'] = velocity[:, 0] * np.cos(yaw) + velocity[:, 1] * np.sin(yaw)
        rows['velLeft'] = velocity[:, 1] * np.cos(yaw) - velocity[:, 0] * np.sin(yaw)
        rows['velUp'] = velocity[:, 2]
        rows['speed'] = np.hypot(velocity[:, 0], velocity[:, 1])
        rows['pitch'] = self.pitch_of(times)
        rows['yawRate'][:-1] = np.diff(self.yaw_of(times)) / np.diff(times)
        rows['pitchRate'][:-1] = np.diff(self.pitch_of(times)) / np.diff(times)
        if ducking is not None:
            rows['ducking'] = ducking(times)
        return rows

    def frames(self, times, entity=3, team=2, ducking=None):
        """What HLTV holds at these times, rounded as it does."""
        places = np.trunc(self.places(times) / PLACE_STEP) * PLACE_STEP
        yaws = np.round(self.yaw_of(times) / ANGLE_STEP) * ANGLE_STEP % 360.0
        pitches = np.round(self.pitch_of(times) / PITCH_SCALE / ANGLE_STEP) * ANGLE_STEP * PITCH_SCALE
        crouched = np.zeros(len(times), bool) if ducking is None else ducking(times)
        return [(time, [(entity, team, ALIVE | (DUCKING if low else 0), place, pitch, yaw)])
                for time, place, pitch, yaw, low in zip(times, places, pitches, yaws, crouched)]


def constant(value):
    return lambda t: np.full(np.shape(t), float(value))


@unittest.skipIf(np is None, 'numpy is not installed')
class SpectatorTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def write(self, name, data):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def from_play(self, *parts):
        return spectator.from_play(self.write('a.bbplay', play_bytes(np.concatenate(parts), b'DE_Test')))[1]

    def from_snapshot(self, frames):
        return spectator.from_snapshot(self.write('a.bbsnap', snapshot_bytes(frames)))[1]

    def both(self, path, end=9.0, ducking=None):
        return (self.from_play(path.play(clock(PLAY_STEPS, 1.0, end), ducking=ducking)),
                self.from_snapshot(path.frames(clock(HLTV_STEPS, 1.0, end), ducking=ducking)))

    def lives(self, rows):
        """The time of the first and the last row of each life."""
        return [(float(life['time'][0]), float(life['time'][-1])) for life in detect.runs(rows)] if len(rows) else []


class SpeedTest(SpectatorTest):
    def test_constant_speed_and_turn(self):
        # A circle, looking 30 degrees to the left of the way; the vertical speed as on a slope.
        path = Way(constant(250.0), lambda t: 90.0 * t, lambda t: 90.0 * t + 30.0, lambda t: 5.0 - 8.0 * t,
                     constant(-60.0))
        for rows in self.both(path):
            self.assertGreater(len(rows), 140)
            # The chord of 0.2 s of this circle is 0.4 per cent shorter than the arc.
            self.assertLess(np.abs(rows['speed'] - 249.0).max(), 1.5)
            self.assertLess(np.abs(rows['velForward'] - 249.0 * np.cos(np.radians(30.0))).max(), 3.0)
            self.assertLess(np.abs(rows['velLeft'] + 249.0 * np.sin(np.radians(30.0))).max(), 4.0)
            self.assertLess(np.abs(rows['velUp'] + 60.0).max(), 0.5)
            self.assertLess(np.abs(rows['yawRate'] - 90.0).max(), 1.0)
            self.assertLess(np.abs(rows['pitchRate'] + 8.0).max(), 0.5)
            self.assertLess(np.abs(rows['pitch'] - (5.0 - 8.0 * rows['time'])).max(), 0.1)

    def test_rows_lie_on_one_grid(self):
        path = Way(constant(200.0), constant(0.0), constant(0.0))
        for rows in self.both(path):
            times = rows['time'].astype(np.float64)
            self.assertLess(np.abs(times / ROW - np.round(times / ROW)).max(), 1e-3)
            self.assertLess(np.abs(np.diff(times) - ROW).max(), 1e-3)

    def test_both_sources_agree(self):
        # Runs, stops, strafes and quick turns; the bounds are for the differences between the sources.
        path = Way(lambda t: np.clip(400.0 * np.sin(1.3 * t), 0.0, 250.0), lambda t: 70.0 * np.sin(0.9 * t),
                     lambda t: 120.0 * np.sin(1.7 * t) + 170.0, lambda t: 10.0 * np.sin(2.1 * t), end=60.0)
        ducking = lambda t: np.sin(0.7 * t) > 0.5
        play, seen = self.both(path, end=60.0, ducking=ducking)
        _, left, right = np.intersect1d(np.round(play['time'] / ROW), np.round(seen['time'] / ROW), return_indices=True)
        self.assertGreater(len(left), 0.97 * max(len(play), len(seen)))
        play, seen = play[left], seen[right]
        for name, bound in {'speed': 4.0, 'velForward': 8.0, 'velLeft': 8.0, 'velUp': 0.5, 'yawRate': 6.0,
                            'pitchRate': 0.6, 'pitch': 0.1}.items():
            self.assertLess(np.abs(play[name] - seen[name]).max(), bound, name)
        self.assertGreater(np.mean(play['ducking'] == seen['ducking']), 0.97)
        self.assertGreater(seen['ducking'].mean(), 0.2)

    def test_late_updates_hardly_show(self):
        # A person's commands reach the server early or late, so that a steady run looks uneven from frame to frame.
        times = clock(HLTV_STEPS, 1.0, 60.0)
        late = np.random.default_rng(1).uniform(-0.008, 0.008, len(times))
        path = Way(constant(250.0), constant(20.0), constant(0.0), end=61.0)
        frames = [(time, players) for time, (_, players) in zip(times, path.frames(times + late))]
        speeds = self.from_snapshot(frames)['speed']
        steps = np.hypot(*np.diff(path.places(times + late)[:, :2], axis=0).T) / np.diff(times)
        self.assertGreater(steps.std(), 25.0)
        self.assertLess(speeds.std(), 9.0)

    def test_yaw_passes_the_full_turn(self):
        path = Way(constant(220.0), lambda t: 350.0 + 5.0 * t, lambda t: 350.0 + 5.0 * t)
        for rows in self.both(path):
            self.assertLess(np.abs(rows['yawRate'] - 5.0).max(), 0.5)
            self.assertLess(np.abs(rows['velLeft']).max(), 2.0)


class LifeTest(SpectatorTest):
    def setUp(self):
        super().setUp()
        self.path = Way(constant(250.0), constant(45.0), constant(45.0))
        self.times = clock(HLTV_STEPS, 0.0, 9.0)
        self.frames = self.path.frames(self.times)

    def change(self, chosen, **fields):
        """The frames with these fields of the player changed where chosen."""
        names = ('entity', 'team', 'state', 'place', 'pitch', 'yaw')
        return [(time, [tuple(fields.get(name, value) for name, value in zip(names, players[0]))]) if hit
                else (time, players) for (time, players), hit in zip(self.frames, chosen)]

    def test_death_ends_a_life(self):
        # A dead player's last place stays; the new life begins elsewhere, or right there.
        dead = (self.times > 4.0) & (self.times < 5.0)
        place = self.path.places(np.array([4.0]))[0]
        first, second = self.lives(self.from_snapshot(self.change(dead, state=0, place=place)))
        # At most a step of HLTV's and one row before the last half span.
        self.assertGreater(first[1], 3.78)
        self.assertLess(first[1], 3.91)
        self.assertGreater(second[0], 5.1)
        self.assertLess(second[0], 5.35)

    def test_the_same_place_again_is_a_new_life_too(self):
        dead = np.arange(len(self.times)) == len(self.times) // 2
        self.assertEqual(len(self.lives(self.from_snapshot(self.change(dead, state=0)))), 2)

    def test_a_gap_ends_a_life(self):
        kept = [frame for frame in self.frames if not 4.0 < frame[0] < 4.16]
        lives = self.lives(self.from_snapshot(kept))
        self.assertEqual(len(lives), 2)
        self.assertLess(lives[0][1], 4.0)
        self.assertGreater(lives[1][0], 4.16)
        # HLTV's own longest step is no gap.
        self.assertEqual(len(self.lives(self.from_snapshot(self.frames))), 1)

    def standing(self, until):
        """Frames of a player who runs from 2 to 3 s and from until on, and stands otherwise; none from 6 to 6.2."""
        way = Way(lambda t: np.where((t > 2.0) & (t < 3.0) | (t > until), 250.0, 0.0), constant(0.0), constant(0.0))
        return [frame for frame in way.frames(self.times) if not 6.0 < frame[0] < 6.2]

    def test_who_stands_after_a_gap_still_plays(self):
        # A play record has no such gap, and so it has these rows.
        rows = self.from_snapshot(self.standing(20.0))
        first, second = self.lives(rows)
        self.assertLess(first[0], 2.3)
        self.assertGreater(first[1], 5.75)
        self.assertLess(second[0], 6.45)
        self.assertGreater(second[1], 8.7)
        # None is made of what lies on both sides of the gap.
        self.assertFalse(((rows['time'] > 5.91) & (rows['time'] < 6.29)).any())

    def test_a_gap_does_not_set_a_player_off(self):
        # He stands until 8 s and the gap comes before; or he is somewhere else after it, in a new round.
        way = Way(lambda t: np.where(t > 8.0, 250.0, 0.0), constant(0.0), constant(0.0))
        frames = [frame for frame in way.frames(self.times) if not 6.0 < frame[0] < 6.2]
        self.assertGreater(self.lives(self.from_snapshot(frames))[0][0], 8.1)
        moved = np.array([200.0, 0.0, 0.0])
        frames = [(time, [(*players[0][:3], players[0][3] + moved * (time > 6.1), *players[0][4:])])
                  for time, players in self.standing(20.0)]
        (_, last), = self.lives(self.from_snapshot(frames))
        self.assertLess(last, 6.0)

    def test_a_missing_player_is_a_gap(self):
        frames = [(time, [] if 4.0 < time < 4.2 else players) for time, players in self.frames]
        self.assertEqual(len(self.lives(self.from_snapshot(frames))), 2)

    def moved(self, distance):
        """Whoever stands on the spot is moved so far at once; before and after it runs."""
        def shift(times):
            return np.where((times > 4.5)[:, None], [[distance, 0.0, 0.0]], 0.0)
        frames = [(time, [(*players[0][:3], tuple(place), *players[0][4:])]) for (time, players), place
                  in zip(self.frames, self.path.places(self.times) + shift(self.times))]
        rows = self.path.play(clock(PLAY_STEPS, 0.0, 9.0))
        rows['x'] += shift(rows['time'].astype(float))[:, 0]
        return self.from_snapshot(frames), self.from_play(rows)

    def test_a_step_ends_a_life(self):
        for rows in self.moved(80.0):
            self.assertEqual(len(self.lives(rows)), 2)
            self.assertEqual(set(rows['episode']), {0, 1})
            self.assertLess(np.abs(rows['speed'] - 250.0).max(), 2.0)
        for rows in self.moved(30.0):
            self.assertEqual(len(self.lives(rows)), 1)

    def test_play_records_end_lives_as_the_server_did(self):
        times = clock(PLAY_STEPS, 0.0, 9.0)
        rows = self.path.play(times)
        rows['episode'][times > 4.5] = 1
        self.assertEqual(len(self.lives(self.from_play(rows))), 2)
        self.assertEqual(len(self.lives(self.from_play(rows[(times < 4.5) | (times > 4.65)]))), 2)

    def test_a_life_begins_when_the_player_goes(self):
        # Bots' records leave out how they wait for the round; so must this. Turning on the spot is no way.
        path = Way(lambda t: np.where(t > 5.0, 250.0, 0.0), constant(0.0), lambda t: 40.0 * t)
        (first, _), = self.lives(self.from_snapshot(path.frames(self.times)))
        self.assertGreater(first, 5.1)
        self.assertLess(first, 5.3)
        # Creeping is none either.
        path = Way(constant(5.0), constant(0.0), constant(0.0))
        self.assertEqual(len(self.from_snapshot(path.frames(self.times))), 0)

    def test_players_are_kept_apart(self):
        other = Way(constant(130.0), constant(200.0), constant(0.0))
        frames = [(time, players + more) for (time, players), (_, more)
                  in zip(self.frames, other.frames(self.times, entity=7, team=1))]
        rows = self.from_snapshot(frames)
        self.assertEqual(set(rows['entity']), {3, 7})
        for entity, speed in ((3, 250.0), (7, 130.0)):
            self.assertLess(np.abs(rows['speed'][rows['entity'] == entity] - speed).max(), 2.0)

    def test_only_players_of_a_team_count(self):
        for team in (0, 3):
            self.assertEqual(len(self.from_snapshot(self.path.frames(self.times, team=team))), 0)
        # Whoever changes teams begins anew.
        self.assertEqual(len(self.lives(self.from_snapshot(self.change(self.times > 4.5, team=1)))), 2)

    def test_too_short_a_life_has_no_rows(self):
        self.assertEqual(len(self.from_snapshot(self.frames[:3])), 0)
        self.assertEqual(len(self.from_snapshot([])), 0)
        self.assertEqual(len(self.from_play(self.path.play(np.array([1.0, 1.04, 1.08])))), 0)


class PlayAnglesTest(SpectatorTest):
    def yaw_errors(self, path, times):
        run = path.play(times)
        yaw = spectator.play_yaw(run)
        return (yaw - path.yaw_of(times) + 180.0) % 360.0 - 180.0

    def test_sides_back_and_standing(self):
        # Forward, to the right, back, to the left, then two seconds on the spot, each while the view turns.
        turn = lambda t: 60.0 * np.sin(1.1 * t) + 200.0
        side = lambda t: np.select([t < 2.0, t < 4.0, t < 6.0, t < 8.0], [0.0, -90.0, 180.0, 90.0], 0.0)
        path = Way(lambda t: np.where((t < 8.0) | (t > 10.0), 220.0, 0.0), lambda t: turn(t) + side(t), turn,
                     end=12.0)
        self.assertLess(np.abs(self.yaw_errors(path, clock(PLAY_STEPS, 0.5, 12.0))).max(), 1.0)

    def test_clock_errors_do_not_add_up(self):
        # A person's rates are by the client's clock and the times by the server's.
        path = Way(constant(220.0), constant(10.0), lambda t: 150.0 * t, end=60.0)
        times = clock(PLAY_STEPS, 0.5, 60.0)
        run = path.play(times)
        run['yawRate'] *= 1.004
        errors = (spectator.play_yaw(run) - path.yaw_of(times) + 180.0) % 360.0 - 180.0
        self.assertLess(np.abs(errors).max(), 1.0)

    def test_who_never_moves_keeps_his_turns(self):
        path = Way(constant(0.0), constant(0.0), lambda t: 30.0 * t)
        yaw = spectator.play_yaw(path.play(clock(PLAY_STEPS, 0.5, 9.0)))
        self.assertAlmostEqual(yaw[-1] - yaw[0], 30.0 * (clock(PLAY_STEPS, 0.5, 9.0)[-1] - 0.5), delta=0.1)


class FileTest(SpectatorTest):
    def setUp(self):
        super().setUp()
        self.path = Way(constant(250.0), constant(45.0), constant(45.0))
        self.frames = self.path.frames(clock(HLTV_STEPS, 0.0, 3.0))

    def test_map_names_are_lower_case(self):
        self.assertEqual(spectator.from_snapshot(self.write('a.bbsnap', snapshot_bytes(self.frames)))[0], 'de_test')

    def test_refuses_other_files_by_name(self):
        data = snapshot_bytes(self.frames)
        nan = [(1.0, [(3, 2, ALIVE, (float('nan'), 0.0, 0.0), 0.0, 0.0)])]
        for name, wrong, why in (('other', b'BBTRAIN\0' + data[8:], 'not a snapshot'),
                                 ('short', data[:50], 'not a snapshot'),
                                 ('version', snapshot_bytes(self.frames, version=3), 'version 3'),
                                 ('header', snapshot_bytes(self.frames, header_bytes=136), 'header bytes 136'),
                                 ('player', snapshot_bytes(self.frames, flags=0), 'spectator'),
                                 ('cut', data[:-1], 'cut off'), ('cut2', data + b'\0' * 40, 'cut off'),
                                 ('damaged', snapshot_bytes(nan), 'no numbers')):
            with self.assertRaisesRegex(ValueError, f'{name}.*{why}'):
                spectator.from_snapshot(self.write(f'{name}.bbsnap', wrong))

    def test_rows_go_through_the_detector(self):
        rows = self.from_snapshot(self.path.frames(clock(HLTV_STEPS, 0.0, 9.0)))
        for columns in spectator.GROUPS.values():
            cut = detect.windows(rows, columns)
            self.assertGreater(len(cut), 5)
            self.assertEqual(cut.shape[2], len(detect.mirror(columns)))
        # Never where, when or who.
        self.assertFalse({'time', 'entity', 'episode', 'x', 'y', 'z'} & set(spectator.GROUPS['everything']))

    def compare(self, slower=1.0, gaps=()):
        """The command's output for a player who runs about, whom HLTV shows so much slower and misses at the gaps."""
        rng = np.random.default_rng(1)
        knots = np.arange(0.0, 402.0, 0.4)
        speeds, headings = rng.choice([0.0, 120.0, 250.0], len(knots)), np.cumsum(rng.normal(0.0, 40.0, len(knots)))
        views = headings + rng.normal(0.0, 30.0, len(knots))
        played, watched = [Way(lambda t: share * np.interp(t, knots, speeds), lambda t: np.interp(t, knots, headings),
                               lambda t: np.interp(t, knots, views), end=400.0) for share in (1.0, slower)]
        frames = [frame for frame in watched.frames(clock(HLTV_STEPS, 1.0, 400.0))
                  if not any(gap < frame[0] < gap + 0.12 for gap in gaps)]
        play = self.write('a.bbplay', play_bytes(played.play(clock(PLAY_STEPS, 1.0, 400.0)), b'de_test'))
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors), mock.patch.object(detect, 'STEPS', 600):
            status = spectator.main([str(play), str(self.write('a.bbsnap', snapshot_bytes(frames)))])
        self.assertEqual((status, errors.getvalue()), (0, ''))
        self.assertNotIn('warning', output.getvalue())
        return output.getvalue()

    @staticmethod
    def score(text):
        return float(text.split('movement')[1].split()[0])

    def test_command_tells_the_sources_apart_only_when_they_differ(self):
        # With gaps, too, which only HLTV has: each moment must train or score for both sources alike.
        for gaps in ((), (90.0, 170.0, 290.0)):
            self.assertAlmostEqual(self.score(self.compare(gaps=gaps)), 0.5, delta=0.03)
            self.assertGreater(self.score(self.compare(0.9, gaps)), 0.6)

    def test_two_recordings_of_a_game_train_as_long_as_the_detector(self):
        # Fewer steps miss uneven timing.
        path = Way(constant(250.0), constant(45.0), constant(45.0), end=60.0)
        rows = self.from_play(path.play(clock(PLAY_STEPS, 0.5, 60.0)))
        with mock.patch.object(detect, 'fit_and_score', return_value=(np.zeros(1), np.ones(1))) as fit:
            spectator.told_apart(rows, rows)
        self.assertEqual([call.args[-1] for call in fit.call_args_list], [3000] * 3)

    def test_command_shows_which_way_the_rows_differ(self):
        def mean(text):
            return float(text.split("HLTV's rows less")[1].split('speed')[1].split()[0])
        self.assertAlmostEqual(mean(self.compare()), 0.0, delta=0.5)
        # Of a mean speed of about 120.
        self.assertAlmostEqual(mean(self.compare(0.9)), -12.0, delta=3.0)

    def test_matched_rows_share_their_episodes(self):
        first, second = [spectator.empty_rows(12) for _ in range(2)]
        for rows in (first, second):
            rows['entity'] = [1] * 8 + [2] * 4
            rows['time'] = np.concatenate([np.arange(8), np.arange(4)]) * ROW + 30.0
        first['episode'] = [0] * 3 + [1] * 5 + [2] * 4
        second['episode'] = [0] * 6 + [1] * 6
        # One row fewer in the second, and in another order.
        first, second = spectator.matched(first, np.delete(second, 10)[::-1])
        for name in ('entity', 'time', 'episode'):
            self.assertEqual(first[name].tolist(), second[name].tolist())
        self.assertEqual(first['entity'].tolist(), [1] * 8 + [2] * 3)
        self.assertEqual(first['episode'].tolist(), [0, 0, 0, 1, 1, 1, 2, 2, 3, 3, 4])

    def test_command_names_what_is_wrong(self):
        play = self.write('a.bbplay', play_bytes(self.path.play(clock(PLAY_STEPS, 0.0, 9.0)), b'de_other'))
        seen = self.write('a.bbsnap', snapshot_bytes(self.frames))
        same_map = self.write('b.bbplay', play_bytes(self.path.play(clock(PLAY_STEPS, 0.0, 9.0)), b'de_test'))
        no_rows = self.write('no_rows.bbplay', play_bytes(play_rows(0), b'de_test'))
        no_frames = self.write('no_frames.bbsnap', snapshot_bytes([]))
        for arguments, why in (([play, seen], 'de_other'), ([play, self.folder / 'missing.bbsnap'], 'missing.bbsnap'),
                               ([no_rows, seen], 'no_rows.bbplay'), ([same_map, no_frames], 'no_frames.bbsnap')):
            errors = io.StringIO()
            with redirect_stderr(errors):
                self.assertEqual(spectator.main([str(path) for path in arguments]), 1)
            self.assertIn(why, errors.getvalue())


def everything(entity, times):
    return np.ones(len(times), bool)


def crouched(times):
    """Whether the players of SharesTest crouch: 12 per cent of the time."""
    return times % 10.0 > 8.8


class SharesTest(SpectatorTest):
    """What the command makes of rows that one file lacks. Four players run about for two minutes."""

    PLAYERS = (3, 4, 5, 6)
    END = 120.0

    def way(self, entity):
        def speed(times):
            # Who stands while a recording begins, as after a bot's way to its place.
            return np.where((entity == 4) & (times > 35.0) & (times < 60.0), 0.0, 200.0)
        return Way(speed, lambda t: 40.0 * t + 90.0 * entity, lambda t: 40.0 * t, end=self.END)

    def run_command(self, in_play=everything, in_snapshot=everything, ends=None):
        """The status, output and errors for files that hold what the two say, given a slot and times.

        ends says when a slot is there for the last time.
        """
        rows, frames = [], []
        for entity in self.PLAYERS:
            way, end = self.way(entity), (ends or {}).get(entity, self.END)
            times = clock(PLAY_STEPS, 1.0, end)
            rows.append(way.play(times, entity, ducking=crouched)[in_play(entity, times)])
            times = clock(HLTV_STEPS, 1.0, end)
            frames += way.frames(times[in_snapshot(entity, times)], entity, ducking=crouched)
        play = self.write('a.bbplay', play_bytes(np.concatenate(rows), b'de_test'))
        seen = self.write('a.bbsnap', snapshot_bytes(sorted(frames, key=lambda frame: frame[0])))
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors), \
                mock.patch.object(spectator, 'told_apart', return_value={'movement': 0.5}):
            status = spectator.main([str(play), str(seen)])
        # Without the folder, which may hold any digits.
        return status, *(text.getvalue().replace(f'{self.folder}{os.sep}', '') for text in (output, errors))

    def assert_passes(self, minutes, **files):
        status, output, errors = self.run_command(**files)
        self.assertEqual((status, errors), (0, ''))
        self.assertIn(f'both files cover {minutes} minutes', output)
        return output

    def assert_both_ways_refused(self, holds, *parts):
        """Either file is refused for holding no more than holds says, and the message has these parts."""
        for lacking, lacks, whole in (('in_snapshot', 'a.bbsnap', 'a.bbplay'), ('in_play', 'a.bbplay', 'a.bbsnap')):
            with self.subTest(lacking):
                status, output, errors = self.run_command(**{lacking: holds})
                self.assertEqual(status, 1)
                self.assertNotIn('told apart', output)
                self.assertIn(f'{lacks} lacks rows of {whole}: it holds ', errors)
                self.assertNotIn(f'{whole} lacks', errors)
                for part in parts:
                    self.assertRegex(errors, part)

    def test_whole_files_pass_and_show_their_shares(self):
        output = self.assert_passes('2.0')
        for path, other in (('a.bbplay', 'a.bbsnap'), ('a.bbsnap', 'a.bbplay')):
            self.assertRegex(output, rf"{other} holds (99\.\d|100\.0)% of the \d+ rows of {path}, and of each player's "
                                     r'at least (99\.\d|100\.0)% \(slot [3-6], \d+ rows\)')

    def test_short_common_time_is_said(self):
        self.assertIn('warning: only 119 seconds in common', self.assert_passes('2.0'))
        late = self.assert_passes('1.3', in_snapshot=lambda entity, times: times > 40.0)
        self.assertRegex(late, 'warning: only (79|80) seconds in common')

    def test_missing_crouched_players_are_refused(self):
        self.assert_both_ways_refused(lambda entity, times: ~crouched(times), r'8\d\.\d% of all', r'8\d\.\d% of slot 3')

    def test_missing_player_is_refused(self):
        self.assert_both_ways_refused(lambda entity, times: np.full(len(times), entity != 5), r'7\d\.\d% of all',
                                      r' 0\.0% of slot 5\. 95% are needed')

    def test_one_player_with_too_few_rows_is_refused_alone(self):
        # 88 per cent of his make 97 of the file's.
        self.assert_both_ways_refused(lambda entity, times: (entity != 5) | ~crouched(times),
                                      r'it holds 8\d\.\d% of slot 5\. 95')

    def test_late_start_is_not_refused(self):
        # At 40 s slot 4 stands, so that HLTV has no rows of him for 20 s.
        for lacking in ('in_play', 'in_snapshot'):
            with self.subTest(lacking):
                self.assert_passes('1.3', **{lacking: lambda entity, times: times > 40.0})

    def test_early_end_is_not_refused(self):
        for lacking in ('in_play', 'in_snapshot'):
            with self.subTest(lacking):
                self.assert_passes('1.3', **{lacking: lambda entity, times: times < 80.0})

    def test_late_start_hides_no_missing_rows(self):
        self.assert_both_ways_refused(lambda entity, times: (times > 40.0) & ~crouched(times), r'8\d\.\d% of all')

    def test_player_with_few_rows(self):
        # Five seconds, about 90 rows: 0.5 s and the rows around it are a fifth of them, but few.
        ends = {6: 6.0}
        output = self.assert_passes('2.0', ends=ends, in_snapshot=lambda entity, times: (
            (entity != 6) | (times < 3.0) | (times > 3.5)))
        self.assertRegex(output, r'at least [78]\d\.\d% \(slot 6, \d\d rows\)')
        # Missing altogether he is refused, though he is 1 per cent of the file.
        status, _, errors = self.run_command(
            ends=ends, in_snapshot=lambda entity, times: np.full(len(times), entity != 6))
        self.assertEqual(status, 1)
        self.assertIn('it holds 0.0% of slot 6. ', errors)

    def test_many_players_with_few_rows_are_refused_together(self):
        rows = spectator.empty_rows(40 * 100)
        rows['entity'] = np.repeat(np.arange(40), 100)
        rows['time'] = np.tile(np.arange(100), 40) * ROW
        with redirect_stdout(io.StringIO()):
            for lost, wrong in ((4, None), (20, 'b lacks rows of a: it holds 80.0% of all')):
                held = rows[np.arange(len(rows)) % 100 >= lost]
                self.assertEqual(spectator.check_shares('a', rows, 'b', held), wrong)

    def test_standing_at_the_start_of_a_life_counts_from_when_either_knows(self):
        rows = spectator.empty_rows(100)
        rows['entity'], rows['time'] = 3, np.arange(100) * ROW + 5.0
        # Stands for 3 s and then goes 5 units a row: the fourth is his 16th unit.
        rows['speed'][60:] = 100.0
        begin, end = 5.0, 20.0
        for others, first in ((rows[63:], 63), (rows[80:], 63), (rows[20:], 20), (rows[:0], 63), (rows, 0)):
            kept = spectator.within(rows, others, begin, end)
            self.assertAlmostEqual(float(kept['time'][0]), float(rows['time'][first]), places=4)
            self.assertEqual(len(kept), 100 - first)
        # Another player's rows say nothing about him, and who never moves has none.
        another = rows.copy()
        another['entity'] = 4
        self.assertEqual(len(spectator.within(rows, another, begin, end)), 37)
        self.assertEqual(len(spectator.within(rows[:60], rows[:0], begin, end)), 0)


def crowd(players=6, lives=8, seconds=10.0, pause=2.0, seed=1, share=1.0):
    """Frames of players who run about for so many lives each, all dead between them; they go share of the way."""
    rng = np.random.default_rng(seed)
    end = lives * (seconds + pause)
    times = clock(HLTV_STEPS, 0.0, end)
    knots = np.arange(0.0, end + 2.0, 0.4)
    alive = times % (seconds + pause) < seconds
    together = [[] for _ in times]
    for entity in range(1, players + 1):
        speeds, headings = rng.choice([0.0, 120.0, 250.0], len(knots)), np.cumsum(rng.normal(0.0, 40.0, len(knots)))
        way = Way(lambda t: share * np.interp(t, knots, speeds), lambda t: np.interp(t, knots, headings),
                  lambda t: np.interp(t, knots, headings), end=end)
        for record, (_, own), living in zip(together, way.frames(times, entity=entity, team=1 + entity % 2), alive):
            record.append(own[0] if living else (own[0][0], own[0][1], 0, *own[0][3:]))
    return list(zip(times, together))


class ExcerptTest(SpectatorTest):
    """Six players with eight lives of about 9.5 s each: 7.6 minutes."""

    LIVES = 48

    def setUp(self):
        super().setUp()
        for name, value in (('LEAST_MINUTES', 5.0), ('MOST_MINUTES', 3.0)):
            patch = mock.patch.object(spectator, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.whole = self.write('whole.bbsnap', snapshot_bytes(crowd()))
        self.out = self.folder / 'out.bbsnap'

    def excerpt(self, path):
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors):
            status = spectator.main(['excerpt', str(path), str(self.out)])
        return status, output.getvalue(), errors.getvalue()

    @staticmethod
    def by_life(rows):
        columns = ['time', *spectator.GROUPS['everything']]
        return {(int(life['entity'][0]), float(life['time'][0])): life[columns].tolist() for life in detect.runs(rows)}

    def kept(self):
        self.assertEqual(self.excerpt(self.whole)[0], 0)
        map_name, rows = spectator.from_snapshot(self.out)
        self.assertEqual(map_name, 'de_test')
        return rows

    def test_keeps_whole_lives_as_they_were(self):
        whole, kept = self.by_life(spectator.from_snapshot(self.whole)[1]), self.by_life(self.kept())
        self.assertEqual(len(whole), self.LIVES)
        self.assertLess(len(kept), len(whole))
        for life, rows in kept.items():
            self.assertEqual(rows, whole[life])

    def test_keeps_lives_that_end_with_a_step(self):
        # In a new round at once: nobody is dead between the lives, and the next begins somewhere else.
        frames = [(time, [(entity, team, ALIVE, place + (time // 12.0) % 2.0 * 500.0, pitch, yaw)
                          for entity, team, _, place, pitch, yaw in players]) for time, players in crowd()]
        self.whole = self.write('steps.bbsnap', snapshot_bytes(frames))
        whole, kept = self.by_life(spectator.from_snapshot(self.whole)[1]), self.by_life(self.kept())
        self.assertGreater(len(kept), 10)
        for life, rows in kept.items():
            self.assertEqual(rows, whole[life])

    def test_who_comes_back_where_he_died_begins_anew(self):
        # He stands for 3 s of each life, which is no play yet, and then goes to and fro on the spot.
        frames = []
        for time, players in crowd(players=2, lives=30):
            since = max(time % 12.0 - 3.0, 0.0)
            frames.append((time, [(entity, team, state, (30.0 * np.sin(since), 100.0 * entity, 36.0), 0.0, 0.0)
                                  for entity, team, state, *_ in players]))
        self.whole = self.write('spot.bbsnap', snapshot_bytes(frames))
        whole, kept = self.by_life(spectator.from_snapshot(self.whole)[1]), self.by_life(self.kept())
        self.assertGreater(len(kept), 10)
        for life, rows in kept.items():
            self.assertEqual(rows, whole[life])

    def test_holds_no_more_than_it_may(self):
        minutes = len(self.kept()) * ROW / 60.0
        self.assertLessEqual(minutes, 3.0)
        # At most the life that did not fit is missing.
        self.assertGreater(minutes, 2.8)

    def test_spread_over_players_and_time(self):
        lives = list(self.by_life(self.kept()))
        counts = [sum(entity == player for entity, _ in lives) for player in range(1, 7)]
        self.assertLessEqual(max(counts) - min(counts), 1)
        self.assertGreater(min(counts), 0)
        begins = [time for _, time in lives]
        self.assertLess(min(begins), 24.0)
        self.assertGreater(max(begins), 72.0)

    def test_who_plays_more_gets_no_more(self):
        # Two players of six, who alone play the first half.
        frames = [(time, players[:2] if time < 48.0 else players) for time, players in crowd()]
        self.whole = self.write('few.bbsnap', snapshot_bytes(frames))
        with mock.patch.object(spectator, 'MOST_MINUTES', 2.0):
            lives = list(self.by_life(self.kept()))
        counts = [sum(entity == player for entity, _ in lives) for player in range(1, 7)]
        self.assertLessEqual(max(counts) - min(counts), 1)

    def test_repeats_exactly(self):
        self.kept()
        first = self.out.read_bytes()
        self.kept()
        self.assertEqual(self.out.read_bytes(), first)
        self.assertLess(len(first), 0.5 * self.whole.stat().st_size)

    def test_refuses_too_little_play_by_name(self):
        short = self.write('short.bbsnap', snapshot_bytes(crowd(lives=5)))
        status, _, errors = self.excerpt(short)
        self.assertEqual(status, 1)
        self.assertRegex(errors, r'short\.bbsnap: .*4\.\d minutes.* needs 5')
        self.assertFalse(self.out.exists())
        status, _, errors = self.excerpt(self.write('empty.bbsnap', snapshot_bytes([])))
        self.assertEqual(status, 1)
        self.assertIn('empty.bbsnap', errors)


class WatchedTest(SpectatorTest):
    """People that spectators saw, in a list and as the detector's people."""

    def setUp(self):
        super().setUp()
        (self.folder / 'watched').mkdir()
        self.list = self.folder / 'people.json'
        self.out = self.folder / 'people-watched.json'
        self.document = {'version': 1, 'digest': 'd' * 64, 'maps': {name: {kind: [
            {'sha1': f'{16 * index + number:040x}', 'bbplay': f'{kind}/{name}-{number}.bbplay', 'source': 'an event'}
            for number in range(2)] for index, kind in enumerate(('pro', 'public'), 1 + 2 * place)}
            for place, name in enumerate(('de_test', 'de_other'))}}
        self.write_list()

    def write_list(self):
        self.list.write_text(json.dumps(self.document))

    def add(self, number, map_name=b'DE_Test', **shape):
        name = f'{number:040x}'
        path = self.write(f'watched/{name}.bbsnap', snapshot_bytes(crowd(seed=number, **shape), map_name=map_name))
        with (self.folder / 'watched' / 'sources.tsv').open('a', encoding='utf-8') as sources:
            sources.write(f'{name}\trecording {number}\n')
        return path

    def make(self, out=None):
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors):
            status = spectator.main(['people', '--people', str(self.list), '--watched', str(self.folder / 'watched'),
                                     '--out', str(out or self.out)])
        return status, output.getvalue(), errors.getvalue()

    def test_adds_a_kind_and_keeps_the_others(self):
        for number, lives in ((201, 2), (202, 3), (203, 1)):
            self.add(number, lives=lives)
        before = self.list.read_bytes()
        status, text, errors = self.make()
        self.assertEqual((status, errors), (0, ''))
        self.assertIn('de_test: 3 ', text)
        self.assertEqual(self.list.read_bytes(), before)
        written = json.loads(self.out.read_text())
        self.assertRegex(written['digest'], '^[0-9a-f]{64}$')
        self.assertNotEqual(written.pop('digest'), self.document.pop('digest'))
        watched = written['maps']['de_test'].pop('watched')
        self.assertEqual(written, self.document)
        # Longest first, as the other kinds.
        self.assertEqual([entry['source'] for entry in watched], ['recording 202', 'recording 201', 'recording 203'])
        self.assertEqual(watched[0], {'sha1': f'{202:040x}', 'bbsnap': f'watched/{202:040x}.bbsnap',
                                      'source': 'recording 202'})
        people = detect.read_people(self.out)
        self.assertEqual(len(spectator.load_watched(people, 'de_test').files), 3)

    def test_a_list_elsewhere_names_the_same_files(self):
        self.add(201, lives=1)
        self.add(202, lives=1)
        elsewhere = self.folder / 'lists' / 'more.json'
        elsewhere.parent.mkdir()
        self.assertEqual(self.make(elsewhere)[0], 0)
        self.assertEqual(json.loads(elsewhere.read_text())['maps']['de_other']['pro'][0]['bbplay'],
                         '../pro/de_other-0.bbplay')
        self.assertEqual(self.make()[0], 0)
        first, second = [detect.read_people(path) for path in (self.out, elsewhere)]
        self.assertEqual([path.resolve() for path in first['maps']['de_test']['watched']],
                         [path.resolve() for path in second['maps']['de_test']['watched']])
        self.assertEqual(first['digest'], second['digest'])

    def test_digest_tells_lists_apart(self):
        paths = [self.add(number, lives=1) for number in (201, 202)]

        def digest():
            self.assertEqual(self.make()[0], 0)
            return json.loads(self.out.read_text())['digest']
        digests = [digest()]
        self.assertEqual(digest(), digests[0])
        data = bytearray(paths[0].read_bytes())
        data[-1] ^= 1
        paths[0].write_bytes(data)
        digests.append(digest())
        self.document['digest'] = 'e' * 64
        self.write_list()
        digests.append(digest())
        self.assertEqual(len(set(digests)), 3)

    def refused(self, why):
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertRegex(errors, why)
        self.assertFalse(self.out.exists())

    def test_refuses_what_makes_no_list(self):
        self.refused('sources.tsv')
        self.add(201, lives=1)
        self.refused('de_test: 1 recordings')
        self.add(202, lives=1)
        with mock.patch.object(spectator, 'MOST_MINUTES', 0.5):
            self.refused('excerpt')
        other = self.add(203, map_name=b'de_third', lives=1)
        self.add(204, map_name=b'de_third', lives=1)
        self.refused('de_third')
        other.write_bytes(b'')
        self.refused(other.name)

    def test_never_writes_over_the_given_list(self):
        self.add(201, lives=1)
        self.add(202, lives=1)
        before = self.list.read_bytes()
        given = [self.list, self.folder / 'watched' / '..' / 'people.json']
        link = self.folder / 'link.json'
        try:
            link.symlink_to(self.list)
            given.append(link)
        except OSError:
            pass    # Windows asks for a privilege
        for out in given:
            status, _, errors = self.make(out)
            self.assertEqual(status, 1)
            self.assertIn('is the given list', errors)
            self.assertEqual(self.list.read_bytes(), before)

    def test_refuses_a_recording_given_twice(self):
        self.add(201, lives=1)
        self.add(16, lives=1)
        self.refused('twice')

    def test_refuses_a_list_that_has_the_kind(self):
        self.add(201, lives=1)
        self.add(202, lives=1)
        self.document['maps']['de_other']['watched'] = []
        self.write_list()
        self.refused('has spectators')

    @staticmethod
    def seen(rng, **shape):
        """Rows as a spectator sees play, with its columns."""
        played = play(rng, **shape)
        rows = spectator.empty_rows(len(played))
        for name in spectator.COLUMNS:
            rows[name] = played[name]
        return rows

    def test_halves_by_file_with_files_alike(self):
        rng = np.random.default_rng(1)
        files = [self.seen(rng, lives=lives) for lives in (9, 2, 5, 3, 4)]
        for number, rows in enumerate(files):
            rows['velUp'] = number * 10000 + np.arange(len(rows))
        watched = spectator.Watched(files)
        column = spectator.GROUPS['movement'].index('velUp')
        for half, own in ((0, [0, 2, 4]), (1, [1, 3])):
            kind, = watched.windows(spectator.GROUPS['movement'], half)
            numbers = kind[:, 0, column]
            counts = np.unique(numbers // 10000, return_counts=True)
            self.assertEqual(counts[0].tolist(), own)
            # As many windows as the shortest file has: a run of 300 rows has 30.
            self.assertEqual(counts[1].tolist(), [30 * (4 if half == 0 else 2)] * len(own))
            self.assertEqual(len(np.unique(numbers)), len(numbers))
            # From all over the longer files.
            for number in own:
                last = numbers[numbers // 10000 == number].max() - number * 10000
                self.assertGreater(last, 0.8 * len(files[number]))

    def test_needs_a_recording_in_each_half(self):
        rng = np.random.default_rng(1)
        with self.assertRaisesRegex(ValueError, 'too few'):
            spectator.score_game(spectator.Watched([self.seen(rng)]), self.seen(rng), steps=1)
        # One without a window would leave none of the others.
        files = [self.seen(rng, length=length) for length in (300, 300, WINDOW - 1, 300)]
        with self.assertRaisesRegex(ValueError, 'too short'):
            spectator.score_game(spectator.Watched(files), self.seen(rng), steps=1)

    def test_scores_by_what_a_spectator_sees(self):
        rng = np.random.default_rng(1)
        watched = spectator.Watched([self.seen(rng, players=2) for _ in range(6)])
        alike, restless = [self.seen(rng, players=10, lives=30, turn=turn) for turn in (1.0, 2.0)]
        for score in spectator.score_game(watched, alike, steps=200).values():
            self.assertAlmostEqual(score, 0.5, delta=0.05)
        scores = spectator.score_game(watched, restless, steps=200)
        self.assertAlmostEqual(scores['movement'], 0.5, delta=0.05)
        self.assertGreater(scores['turning'], 0.9)

    def test_trains_for_fewer_steps_than_the_detector(self):
        # At the detector's own number the network knows a game's few lives by heart.
        rng = np.random.default_rng(1)
        watched = spectator.Watched([self.seen(rng) for _ in range(2)])
        with mock.patch.object(detect, 'fit_and_score', return_value=(np.zeros(1), np.ones(1))) as fit:
            spectator.score_game(watched, self.seen(rng))
            self.assertEqual([call.args[-1] for call in fit.call_args_list], [300] * 3)
            fit.reset_mock()
            spectator.score_game(watched, self.seen(rng), steps=7)
        self.assertEqual([call.args[-1] for call in fit.call_args_list], [7] * 3)
        self.assertEqual(detect.STEPS, 3000)

    def test_scores_play_records_against_recordings(self):
        for number in (201, 202, 203):
            self.add(number, lives=4, seconds=30.0)
        self.assertEqual(self.make()[0], 0)
        path = Way(lambda t: np.clip(400.0 * np.sin(1.3 * t), 0.0, 250.0), lambda t: 70.0 * np.sin(0.9 * t),
                   lambda t: 120.0 * np.sin(1.7 * t), end=60.0)
        game = self.write('game.bbplay', play_bytes(path.play(clock(PLAY_STEPS, 1.0, 60.0)), b'DE_Test'))
        elsewhere = self.write('elsewhere.bbplay', play_bytes(path.play(clock(PLAY_STEPS, 1.0, 60.0)), b'de_other'))
        lines, warnings = [], []
        with mock.patch.object(spectator, 'STEPS', 5):
            result = spectator.score_games(detect.read_people(self.out), [elsewhere, game], log=lines.append,
                                           warn=warnings.append)
            alone = spectator.score_game(spectator.load_watched(detect.read_people(self.out), 'de_test'),
                                         spectator.from_play(game)[1], seed=1)
        (scores,), (left,) = result['games'], result['left_out']
        self.assertEqual(scores, {'play': str(game), 'map': 'de_test', **alone})
        self.assertEqual(left['play'], str(elsewhere))
        self.assertIn('no spectators', left['why'])
        self.assertEqual((len(lines), len(warnings)), (1, 1))

    def test_refuses_a_recording_of_another_map(self):
        self.add(201, lives=1)
        path = self.add(202, lives=1)
        self.assertEqual(self.make()[0], 0)
        path.write_bytes(snapshot_bytes(crowd(lives=1), map_name=b'de_other'))
        with self.assertRaisesRegex(ValueError, f'{path.name}: recorded on de_other'):
            spectator.load_watched(detect.read_people(self.out), 'de_test')


if __name__ == '__main__':
    unittest.main()
