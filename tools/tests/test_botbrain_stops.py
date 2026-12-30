"""Check where people stop: what is read of recordings, how openness is found, and the files bots go by."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/tests')]
import botbrain_detect as detect  # noqa: E402

if detect.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_angles as angles  # noqa: E402
import botbrain_places as places  # noqa: E402
import botbrain_spectator as spectator  # noqa: E402
import botbrain_stops as stops  # noqa: E402
import test_botbrain_angles as maps  # noqa: E402

np = detect.np
# The map of test_botbrain_angles is open but for a wall at x = 0 from y = 0 on, to the north.
WEST, EAST = -300.0, 300.0
T, CT = 1, 2
MAP = 'yard'


def path_of(*legs, step=0.05):
    """Places every step seconds, from (seconds, x, y) of the end of each leg; the first tells where it begins."""
    ends = np.cumsum([leg[0] for leg in legs])
    times = np.arange(0.0, ends[-1], step)
    return np.stack([np.interp(times, ends, [leg[axis] for leg in legs]) for axis in (1, 2)]
                    + [np.full(len(times), 36.0)], 1)


def recording(players, freeze=0.0, step=0.05, flags=1, timer=None, name=MAP):
    """A .bbsnap file of (entity, team, places); the freeze time takes its first seconds."""
    header = bytearray(spectator.SNAPSHOT_HEADER_BYTES)
    header[:8] = spectator.SNAPSHOT_MAGIC
    struct.pack_into('<2I', header, 8, spectator.SNAPSHOT_VERSION, len(header))
    header[16:16 + len(name)] = name.encode()
    struct.pack_into('<I', header, spectator.SNAPSHOT_FLAGS_OFFSET, flags)
    data = [bytes(header)]
    for index in range(max(len(places) for _, _, places in players)):
        there = [(entity, team, places[index]) for entity, team, places in players if index < len(places)]
        time = 100.0 + index * step
        left = 0.0 if timer is None else timer(index * step)
        data.append(struct.pack('<f4If', time, 0, len(there), 0, int(index * step < freeze), left).ljust(
            spectator.FRAME_BYTES, b'\0'))
        rows = np.zeros(len(there), np.dtype(spectator.PLAYER_FIELDS))
        for row, (entity, team, place) in zip(rows, there):
            row['entity'], row['team'], row['flags'], row['origin'] = entity, team, spectator.ALIVE, place
        data.append(rows.tobytes())
    return b''.join(data)


def play(players, step=0.05):
    """A .bbplay file of (entity, begin, places)."""
    rows = []
    for entity, begin, where in players:
        part = np.zeros(len(where), [(name, '<f4') for name in detect.PLAY_COLUMNS])
        part['entity'], part['time'] = entity, begin + step * np.arange(len(where))
        for axis, values in zip('xyz', where.T):
            part[axis] = values
        rows.append(part)
    rows = np.concatenate(rows)
    return maps.play_bytes(MAP, rows[np.argsort(rows['time'], kind='stable')])


class StopsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.bsp = self.write(f'{MAP}.bsp', maps.bsp_bytes())
        self.sight = angles.Sight(self.bsp)

    def write(self, name, data):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def run_tool(self, *arguments):
        out, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(errors):
            code = stops.main([str(each) for each in arguments])
        return code, out.getvalue(), errors.getvalue()

    def table(self, classes, low=(-10, -10, 0), size=(20, 40, 1)):
        """Every place of this class for each team."""
        seen = np.empty((2, *size[::-1]), np.uint8)
        for team, kind in enumerate(classes):
            seen[team] = {-1: 255, 0: 5, 1: 15, 2: 25}[kind]
        return stops.OpenTable(np.array(low), np.array(size), (10, 20), 30, seen)

    def test_the_library_reads_the_same_layout(self):
        source = (ROOT / 'src/botbrain/stops.h').read_text(encoding='utf-8')
        for name, value in (('OpenFileVersion', stops.OPEN_VERSION), ('OpenHeaderBytes', stops.OPEN_HEADER_BYTES),
                            ('OpenTeams', stops.TEAMS), ('OpenCellUnits', stops.CELL),
                            ('OpenCellHeight', stops.TALL), ('OpenEnemyPlaces', stops.ENEMY_PLACES),
                            ('OpenMaxGrid', stops.MAX_GRID), ('StopFileVersion', stops.STOPS_VERSION),
                            ('StopHeaderBytes', stops.STOPS_HEADER_BYTES), ('StopClasses', stops.CLASSES),
                            ('StopAges', stops.AGES)):
            self.assertEqual(int(re.search(rf'\b{name} = (\d+);', source)[1]), value, name)
        starts = re.search(r'StopAgeStarts = \{ ([\d.]+)f, ([\d.]+)f \}', source)
        self.assertEqual(tuple(map(float, starts.groups())), stops.AGE_STARTS[1:])
        limits = [float(re.search(rf'{name} = ([\d.]+)f;', source)[1])
                  for name in ('StopLeastFactor', 'StopMostFactor')]
        self.assertEqual(limits, [stops.LEAST_FACTOR, stops.MOST_FACTOR])
        self.assertEqual(stops.MAX_CELLS, 1 << int(re.search(r'OpenMaxCells = std::size_t \{ 1 \} << (\d+)',
                                                             source)[1]))

    def test_what_the_files_hold(self):
        table = self.table((0, 2))
        table.seen[0, 0, 3, 7] = 200
        data = stops.serialize_open(table, 0x1234)
        self.assertEqual(struct.unpack_from('<8s5I3i6I', data),
                         (b'BBOPENPL', 1, 0x1234, 300, 100, 90, -10, -10, 0, 20, 40, 1, 10, 20, 30))
        self.assertEqual(data[64 + 3 * 20 + 7], 200)
        path = self.write('a.bbopen', data)
        found = stops.read_open(path, 0x1234)
        np.testing.assert_array_equal(found.seen, table.seen)
        for broken, crc, why in ((data, 1, 'another version'), (data[:-1], 0x1234, 'size'),
                                 (data[:10], 0x1234, 'not a'),
                                 (data[:52] + struct.pack('<I', 20) + data[56:], 0x1234, 'damaged'),
                                 (data[:8] + struct.pack('<I', 2) + data[12:], 0x1234, 'does not read')):
            path.write_bytes(broken)
            with self.assertRaisesRegex(ValueError, why):
                stops.read_open(path, crc)
        factors = np.arange(1, 13).reshape(2, 2, 3) / 4
        data = stops.serialize_stops(factors)
        self.assertEqual(struct.unpack_from('<8s3I', data), (b'BBSTOPS\0', 1, 2, 3))
        path.write_bytes(data)
        np.testing.assert_array_equal(stops.read_stops(path), factors)
        self.assertEqual(struct.unpack_from('<12f', data, 32), tuple(factors.reshape(-1)))
        for broken in (data[:-1], data[:-4] + struct.pack('<f', 5.0), b'BBSTOPS1' + data[8:]):
            path.write_bytes(broken)
            with self.assertRaises(ValueError):
                stops.read_stops(path)
        for wrong in (0.2, 4.1, np.nan):
            with self.assertRaises(ValueError):
                stops.serialize_stops(np.where(factors == 1, wrong, factors))

    def test_the_rounds_of_a_recording(self):
        walk = path_of((0.0, WEST, 0.0), (60.0, WEST, 1000.0))
        game = stops.snapshot_game(self.write('one.bbsnap', recording([(3, T, walk), (7, CT, walk)], freeze=5.0)))
        self.assertEqual((game.map, game.place.shape[1]), (MAP, 2))
        np.testing.assert_array_equal(game.team[100], [0, 1])
        self.assertTrue(np.isnan(game.age[:49]).all())
        self.assertAlmostEqual(game.age[300], 25.0, delta=0.15)
        # Without a freeze time the round begins when its timer is set back.
        timer = recording([(3, T, walk), (7, CT, walk)], timer=lambda time: 20.0 - time if time < 20 else 140.0 - time)
        game = stops.snapshot_game(self.write('two.bbsnap', timer))
        self.assertTrue(np.isnan(game.age[:199]).all())
        self.assertAlmostEqual(game.age[300], 10.0, delta=0.15)
        for data, why in ((recording([(3, T, walk)], flags=0), 'by a player'), (timer[:-8], 'cut off'),
                          (timer[:200], 'no play'), (b'BBSNAP', 'not a')):
            with self.assertRaisesRegex(ValueError, why):
                stops.snapshot_game(self.write('three.bbsnap', data))

    def test_the_rounds_and_teams_of_a_play_record(self):
        # Two of each team, twice; the second time one begins elsewhere, as after it was put there.
        spawn_t, spawn_ct = (-300.0, 1500.0), (400.0, 1500.0)
        players = []
        for begin in (10.0, 60.0):
            for entity, (x, y) in ((1, spawn_t), (2, spawn_t), (6, spawn_ct), (7, spawn_ct)):
                x = -2000.0 if begin == 60.0 and entity == 2 else x
                players.append((entity, begin + entity / 10, path_of((0.0, x, y), (30.0, x, y + 1000.0))))
        game = stops.play_game(self.write('one.bbplay', play(players)), stops.sight_in(str(self.folder)))
        self.assertEqual([set(column[column >= 0].tolist()) for column in game.team.T], [{0}, {0}, {1}, {1}])
        self.assertAlmostEqual(game.age[150], 15.0, delta=0.15)
        self.assertAlmostEqual(game.age[600], 10.0, delta=0.15)
        # Between the rounds and where nobody lives there is nothing to count.
        self.assertTrue(np.isnan(game.age[475]) and np.isnan(game.place[400]).all())

    def game_of(self, *players, seconds):
        """A round of (team, places every 0.1 s)."""
        place = np.stack([where for _, where in players], 1).astype(np.float32)
        team = np.tile([team - 1 for team, _ in players], (len(place), 1)).astype(np.int8)
        return stops.Game(MAP, place, np.zeros(place.shape[:2], bool), team, np.arange(seconds * 10) * 0.1)

    def test_stands_are_counted_by_age_and_class(self):
        # He walks for 20 s, stands for 5, walks for 15, stops for half a second only, walks on and stands to the end.
        walk = path_of((0.0, WEST, 100.0), (20.0, WEST, 2100.0), (5.0, WEST, 2100.0), (15.0, WEST, 3600.0),
                       (0.5, WEST, 3600.0), (9.5, WEST, 2650.0), (10.0, WEST, 2650.0), step=0.1)
        game = self.game_of((T, walk), seconds=60)
        table = self.table((0, 2), size=(20, 60, 1))
        found = {name: np.array(values) for name, values in stops.count_game(game, self.sight, table).items()}
        np.testing.assert_array_equal(found['begins'], [[0, 0, 0], [1, 0, 0], [1, 0, 0]])
        # The one under way at the end is not over.
        np.testing.assert_array_equal(found['leaves'], [[0, 0, 0], [1, 0, 0], [0, 0, 0]])
        self.assertAlmostEqual(found['standing'][1, 0], 50, delta=2)
        self.assertAlmostEqual(found['standing'][2, 0], 100, delta=2)
        self.assertEqual(found['moving'].sum() + found['standing'].sum(), 590)
        self.assertEqual(found['moving'][0, 0], 90)
        open_to_him = stops.count_game(game, self.sight, self.table((2, 0), size=(20, 60, 1)))
        self.assertEqual(np.array(open_to_him['begins']).tolist(), [[0, 0, 0], [0, 0, 1], [0, 0, 1]])
        nobody = stops.count_game(game, self.sight, self.table((-1, 0), size=(20, 60, 1)))
        self.assertEqual(sum(np.sum(values) for values in nobody.values()), 0)

    def test_nothing_counts_with_an_enemy_about(self):
        # The enemy comes round the south end of the wall after 30 s, and goes back after 5.
        still = np.tile((WEST, 500.0, 36.0), (600, 1))
        hidden, seen = np.array((EAST, 500.0, 36.0)), np.array((WEST, -500.0, 36.0))
        enemy = np.tile(hidden, (600, 1))
        enemy[300:350] = seen
        live = np.ones((600, 2), bool)
        about = stops.in_sight(self.sight, self.game_of((T, still), (CT, enemy), seconds=60), live)
        # From a second before to three after, by the lines every 0.3 s.
        for player in range(2):
            moments = np.flatnonzero(about[:, player])
            self.assertLessEqual(abs(moments[0] - 291), 3)
            self.assertLessEqual(abs(moments[-1] - 379), 3)
            self.assertEqual(len(moments), moments[-1] - moments[0] + 1)

    def test_how_open_a_place_is(self):
        # Terrorists were west of the wall and counter-terrorists east of it, but for a tenth south of its end.
        rng = np.random.default_rng(1)

        def eyes(x, count):
            made = np.column_stack([rng.uniform(x - 200, x + 200, count), rng.uniform(400, 1400, count),
                                    np.full(count, 53.0)])
            made[:count // 10, 1] = -300.0
            return made

        drawn = []
        for _ in range(20):
            under_way = [(at, at - (0, 0, 53.0)) for at in (eyes(WEST, 100), eyes(EAST, 100))]
            drawn.append((under_way, np.concatenate([feet for _, feet in under_way])))
        table, shares = stops.make_table(self.sight, drawn)
        self.assertAlmostEqual(shares.sum(), 1.0)
        south = stops.looked_up(table, np.array([[WEST, -300.0, 0.0]]), np.array([0]))[0]
        north = stops.looked_up(table, np.array([[WEST, 1200.0, 0.0]]), np.array([0]))[0]
        # South of the end everybody there sees him, and north of it only a few of those.
        self.assertGreater(south, 20)
        self.assertLess(north, south)
        self.assertEqual(stops.looked_up(table, np.array([[5000.0, 0.0, 0.0]]), np.array([0]))[0], stops.UNKNOWN)
        low, high = table.cuts
        kinds = stops.classes_of(table, np.array([stops.UNKNOWN, low, low + 1, high, high + 1]))
        self.assertEqual(kinds.tolist(), [-1, 0, 1, 1, 2])
        again, _ = stops.make_table(self.sight, drawn)
        np.testing.assert_array_equal(again.seen, table.seen)
        with self.assertRaisesRegex(ValueError, 'too few'):
            stops.make_table(self.sight, drawn[:2])

    def test_a_target_keeps_how_often_he_stops(self):
        def game(begins, moving, leaves, standing):
            rows = [[1] * 3] + [list(each) for each in (begins, begins)]
            return {'begins': rows, 'moving': [[10] * 3, moving, moving], 'leaves': [[1] * 3, leaves, leaves],
                    'standing': [[10] * 3, standing, standing]}

        # People begin 4, 2 and 1 stands where he begins as many everywhere, and he is as often at each place.
        people = [game((400, 200, 100), [1000] * 3, (100, 200, 400), [1000] * 3)]
        bots = [game([70] * 3, [1000] * 3, [35] * 3, [500] * 3)]
        wanted = stops.targets(people, bots)
        np.testing.assert_allclose(wanted[0] * 0.1, [[0.12, 0.06, 0.03]] * 2)
        np.testing.assert_allclose(wanted[1] * 0.1, [[0.03, 0.06, 0.12]] * 2)
        first = stops.corrected(np.ones((2, 2, 3)), wanted, stops.rates(bots))
        np.testing.assert_allclose(first[0], [[12 / 7, 6 / 7, 3 / 7]] * 2)
        # Twice as far off at the next look, a factor is moved on from where it was, but never past its limits.
        nearer = stops.corrected(first, wanted, stops.rates(bots))
        np.testing.assert_allclose(nearer[0], [[(12 / 7) ** 2, (6 / 7) ** 2, 0.25]] * 2)
        names = {'people': people, 'bots': bots}
        for name, games in names.items():
            self.write(f'{name}.json', json.dumps(games).encode())
        made = self.folder / 'first.bbstops'
        code, out, _ = self.run_tool('factors', self.folder / 'people.json', self.folder / 'bots.json', made)
        self.assertEqual(code, 0)
        self.assertIn('wanted, a second', out)
        np.testing.assert_allclose(stops.read_stops(made), first, rtol=1e-6)
        code, _, _ = self.run_tool('factors', self.folder / 'people.json', self.folder / 'bots.json',
                                   self.folder / 'next.bbstops', '--played', self.folder / 'bots.json', '--from', made)
        self.assertEqual(code, 0)
        np.testing.assert_allclose(stops.read_stops(self.folder / 'next.bbstops'), nearer, rtol=1e-6)
        code, _, errors = self.run_tool('factors', self.folder / 'people.json', self.folder / 'bots.json', made,
                                        '--from', made)
        self.assertEqual(code, 1)
        self.assertIn('go together', errors)

    def test_from_recordings_to_counts(self):
        for number in range(3):
            shift = 100.0 * number
            west = path_of((0.0, WEST - shift, 100.0), (20.0, WEST, 2500.0), (5.0, WEST, 2500.0), (30.0, WEST, -900.0))
            east = path_of((0.0, EAST + shift, 100.0), (30.0, EAST, 3700.0), (25.0, EAST, -400.0))
            self.write(f'{number}.bbsnap', recording([(3, T, west), (7, CT, east)], freeze=1.0))
        files = sorted(self.folder.glob('*.bbsnap'))
        common = '--maps', self.folder, '--output'
        code, _, errors = self.run_tool('open', *files, *common, self.folder)
        self.assertEqual(code, 1)
        self.assertIn('needs at least 20', errors)
        code, out, errors = self.run_tool('open', *files, *common, self.folder, '--least', 3)
        self.assertEqual((code, errors), (0, ''))
        self.assertIn(f'{MAP} {self.sight.crc:08x}: 3 recordings', out)
        table = stops.read_open(self.folder / f'{MAP}.bbopen', self.sight.crc)
        self.assertEqual(table.recordings, 3)
        # Too few games for a rate at every place, which is said, after the counts were written.
        code, _, errors = self.run_tool('count', *files, *common, self.folder / 'people.json')
        counted = json.loads((self.folder / 'people.json').read_text(encoding='utf-8'))
        self.assertEqual([game['map'] for game in counted], [MAP] * 3)
        self.assertGreaterEqual(stops.added(counted)['begins'].sum(), 3)
        self.assertEqual(code, 1)
        self.assertIn('no time to count', errors)


if __name__ == '__main__':
    unittest.main()
