import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

try:
    import numpy as np

    import botbrain_detect as detect
    import botbrain_doors as doors
    from test_botbrain_spectator import ALIVE, FRAME, NOBODY, PLAYER
except ModuleNotFoundError as missing:
    if missing.name != 'numpy':
        raise
    raise unittest.SkipTest('numpy is not installed')

HULLS = {1: 36.0, 3: 18.0}
EMPTY, SOLID = -1, -2
T_SPAWN, CT_SPAWN = (-900.0, 0.0, 37.0), (900.0, 0.0, 37.0)
FEET = 36.0


class MapFile:
    """A made-up .bsp of solid boxes, each (x0, y0, z0, x1, y1, z1), in the world and in brush entities."""

    def __init__(self, boxes):
        self.planes, self.nodes, self.models = [], [], []
        self.entities = [{'classname': 'worldspawn'}]
        for name, place in (('info_player_deathmatch', T_SPAWN), ('info_player_start', CT_SPAWN)):
            self.entities.append({'classname': name, 'origin': ' '.join(map(str, place))})
        self.add(boxes)

    def add(self, boxes, **entity):
        heads = [0, 0, 0, 0]
        for hull, half_height in HULLS.items():
            grown = [np.array(box) + [-16, -16, -half_height, 16, 16, half_height] for box in boxes]
            heads[hull] = len(self.nodes)
            for index, box in enumerate(grown):
                following = heads[hull] + 6 * (index + 1) if index + 1 < len(grown) else EMPTY
                for side in range(6):
                    # Out of the box on this side leads to the next box, in it to the next side.
                    normal = np.zeros(3)
                    normal[side % 3] = 1.0 if side >= 3 else -1.0
                    self.planes.append((*normal, box[side] * normal[side % 3], 0))
                    self.nodes.append((len(self.planes) - 1, following, len(self.nodes) + 1 if side < 5 else SOLID))
        corners = np.array(boxes)
        self.models.append(struct.pack('<9f7i', *corners[:, :3].min(0), *corners[:, 3:].max(0), 0, 0, 0, *heads, 0,
                                       0, 0))
        if entity:
            self.entities.append({'model': f'*{len(self.models) - 1}', **entity})

    def bytes(self, version=30):
        lumps = [b''] * 15
        lumps[0] = ''.join('{\n' + ''.join(f'"{key}" "{value}"\n' for key, value in entity.items()) + '}\n'
                           for entity in self.entities).encode() + b'\0'
        lumps[1] = b''.join(struct.pack('<4fi', *plane) for plane in self.planes)
        lumps[9] = b''.join(struct.pack('<i2h', *node) for node in self.nodes)
        lumps[14] = b''.join(self.models)
        header, position = [struct.pack('<i', version)], 4 + 15 * 8
        for lump in lumps:
            header.append(struct.pack('<2i', position, len(lump)))
            position += len(lump)
        return b''.join(header + lumps)


def walls(gap, top=256.0):
    """A room 2048 units long with a wall across its middle, 16 thick, and a door of this width and height in it."""
    return [(-1100, -600, -64, 1100, 600, 0), (-1100, -600, 256, 1100, 600, 300),
            (-1100, -600, 0, -1024, 600, 256), (1024, -600, 0, 1100, 600, 256),
            (-1100, -600, 0, 1100, -512, 256), (-1100, 512, 0, 1100, 600, 256),
            (-8, -600, 0, 8, -gap / 2, 256), (-8, gap / 2, 0, 8, 600, 256), (-8, -600, top, 8, 600, 256)]


# The ground on both sides of the wall, and in the door.
AREAS = [(-300.0, -200.0, -25.0, 200.0), (25.0, -200.0, 300.0, 200.0), (-25.0, -25.0, 25.0, 25.0)]


def nav_bytes(areas=AREAS, version=5, heights=(0.0, 0.0, 0.0, 0.0)):
    data = [struct.pack('<3IH', 0xFEEDFACE, version, 1, 2), struct.pack('<H', 5) + b'Door\0',
            struct.pack('<H', 3) + b'T1\0', struct.pack('<I', len(areas))]
    z00, z10, z01, z11 = heights
    for index, (x0, y0, x1, y1) in enumerate(areas):
        data.append(struct.pack('<IB8f', index + 1, 0, x0, y0, z00, x1, y1, z11, z10, z01))
        # As many connections, spots, approaches and encounters as differ from area to area.
        data += [struct.pack('<I', index) + bytes(4 * index)] + [struct.pack('<I', 0)] * 3
        data += [struct.pack('<B', index + 1) + bytes(17 * (index + 1)), struct.pack('<B', index) + bytes(14 * index)]
        data += [struct.pack('<I', 1), bytes(10), struct.pack('<B', index + 2) + bytes(5 * (index + 2))]
        data.append(struct.pack('<H', 1))
    return b''.join(data)


def openings(gap=64.0, top=256.0, areas=AREAS, **entity):
    made = MapFile(walls(gap, top))
    if entity:
        made.add([(-8, -gap / 2, 0, 8, gap / 2, 256)], **entity)
    return doors.Openings(doors.Bsp(made.bytes()), doors.read_nav(nav_bytes(areas)))


def at(found, *place):
    return bool(found.at(np.array([place], np.float64))[0])


class MapTests(unittest.TestCase):
    def test_a_door_is_an_opening_and_the_room_is_not(self):
        found = openings()
        self.assertTrue(at(found, 0, 0, 0))
        # Up to 64 units before it and behind it too.
        self.assertTrue(at(found, 60, 0, 0))
        self.assertTrue(at(found, -60, 0, 0))
        for place in ((150, 0, 0), (-150, 0, 0), (30, 150, 0), (250, 100, 0), (0, 0, 200)):
            self.assertFalse(at(found, *place), place)

    def test_a_way_is_narrow_below_100_units(self):
        self.assertTrue(len(openings(92.0).narrow))
        self.assertFalse(len(openings(108.0).narrow))

    def test_what_closes_a_door(self):
        self.assertFalse(len(openings(classname='func_wall').narrow))
        self.assertTrue(len(openings(classname='func_door').narrow))
        # Half a wall stands where its origin says, and leaves 30 units, less than a body.
        wide = MapFile(walls(200.0))
        wide.add([(-8, 0, 0, 8, 130, 256)], classname='func_wall', origin='0 -30 0')
        found = doors.Openings(doors.Bsp(wide.bytes()), doors.read_nav(nav_bytes([(-60.0, -100.0, 60.0, 100.0)])))
        self.assertTrue(at(found, 0, -65, 0))
        self.assertFalse(at(found, 0, 100, 0))

    def test_a_way_to_crouch_through(self):
        self.assertTrue(len(openings(top=60.0).narrow))
        self.assertFalse(len(openings(top=30.0).narrow))

    def test_a_niche_is_no_way(self):
        closed = walls(64.0) + [(8, -600, 0, 30, 600, 256)]
        found = doors.Openings(doors.Bsp(MapFile(closed).bytes()), doors.read_nav(nav_bytes()))
        self.assertFalse(len(found.narrow))

    def test_the_ground_between_an_areas_corners(self):
        areas = doors.read_nav(nav_bytes([(0.0, 0.0, 64.0, 32.0)], heights=(0.0, 64.0, 32.0, 96.0)))
        ground = {(x, y): z for x, y, z in doors.ground(areas)}
        self.assertEqual(sorted(ground), [(x, y) for x in (8.0, 24.0, 40.0, 56.0) for y in (8.0, 24.0)])
        self.assertAlmostEqual(ground[(8.0, 8.0)], 16.0)
        self.assertAlmostEqual(ground[(56.0, 24.0)], 80.0)

    def test_files_that_are_not_these(self):
        with self.assertRaisesRegex(ValueError, 'version 30'):
            doors.Bsp(MapFile(walls(64.0)).bytes(version=29))
        with self.assertRaisesRegex(ValueError, 'damaged'):
            doors.Bsp(MapFile(walls(64.0)).bytes()[:-200])
        with self.assertRaisesRegex(ValueError, 'version 5'):
            doors.read_nav(nav_bytes(version=4))
        with self.assertRaisesRegex(ValueError, 'cut off'):
            doors.read_nav(nav_bytes()[:-3])


def walk(*legs, start=T_SPAWN, begin=100.0, spacing=0.043):
    """Times and places of somebody who goes through legs of (seconds, x, y): where he is after so long."""
    knots, places = [begin], [start[:2]]
    for seconds, x, y in legs:
        knots.append(knots[-1] + seconds)
        places.append((x, y))
    times = np.arange(begin, knots[-1], spacing)
    x, y = (np.interp(times, knots, axis) for axis in np.array(places).T)
    return times, np.stack([x, y, np.full(len(times), FEET)], 1)


# To a place 200 units before the door in 3 s, which is fast.
COME = (3.0, -200.0, 0.0)


class CountTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.openings = openings()

    def count(self, *walks, teams=None):
        lives = [doors.Life(entity, 1 if teams is None else teams[entity], *way) for entity, way in enumerate(walks)]
        return doors.count(lives, self.openings)

    def test_two_that_wait_in_a_door(self):
        # The second stands 100 units behind the first, whom the door has; then 40, which is nearer.
        for behind, band, others in ((100.0, 'together 60', ('together 0', 'together 130')),
                                     (40.0, 'together 0', ('together 60', 'together 130')),
                                     (180.0, 'together 130', ('together 0', 'together 60'))):
            first = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
            second = walk(COME, (1.0, -behind, 0.0), (10.0, -behind, 0.0))
            totals = self.count(first, second)
            # Both count where both are at the door, which takes in 64 units around it.
            self.assertAlmostEqual(totals[band], 20.0 if behind == 40.0 else 10.0, delta=0.6)
            for other in others:
                self.assertLess(totals[other], 0.5)
            self.assertEqual(totals['hold-ups'], {100.0: 1, 40.0: 2, 180.0: 0}[behind])

    def test_who_does_not_hold_up_anybody(self):
        waits = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
        near = walk(COME, (1.0, -50.0, 0.0), (10.0, -50.0, 0.0))
        self.assertGreater(self.count(waits, near)['together 0'], 15.0)
        self.assertEqual(self.count(waits, near, teams=(1, 2))['together 0'], 0.0)
        # Teams that nobody knows are no team.
        self.assertEqual(self.count(waits, near, teams=(0, 0))['together 0'], 0.0)
        away = walk(COME, (1.0, -300.0, 100.0), (10.0, -300.0, 100.0))
        beside = walk(COME, (1.0, -300.0, 60.0), (10.0, -300.0, 60.0))
        self.assertEqual(self.count(away, beside)['together 0'], 0.0)
        # Two who run through together.
        runs = walk(COME, (1.6, 200.0, 0.0), (1.0, 400.0, 0.0))
        after = walk(COME, (0.2, -200.0, 0.0), (1.6, 200.0, 0.0), (1.0, 400.0, 0.0))
        self.assertEqual(self.count(runs, after)['together 0'], 0.0)
        # One of them runs, over and over: the other is alone with it.
        self.assertGreater(self.count(waits, near)['company'], 15.0)

    def test_the_line_between_slow_and_fast(self):
        waits = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
        for speed, slow in ((90.0, True), (110.0, False)):
            # Back and forth in the door, turning at once.
            legs = [(40.0 / speed, x, 0.0) for _ in range(10) for x in (20.0, -20.0)]
            paces = walk(COME, (1.0, -20.0, 0.0), *legs)
            together = self.count(waits, paces)['together 0']
            self.assertEqual(together > 10.0, slow, (speed, together))

    def test_a_spawn_does_not_count(self):
        # A door 200 units from where the round begins, and a life that never goes farther.
        waits = walk((1.0, 0.0, 0.0), (10.0, 0.0, 0.0), start=(-200.0, 0.0))
        near = walk((1.0, -40.0, 0.0), (10.0, -40.0, 0.0), start=(-200.0, 0.0))
        self.assertEqual(self.count(waits, near)['seconds'], 0.0)

    def test_running_through_loses_nothing(self):
        totals = self.count(walk(COME, (1.6, 200.0, 0.0), (1.0, 400.0, 0.0)))
        self.assertEqual((totals['passes'], totals['alone'], totals['near']), (1, 1, 0))
        self.assertAlmostEqual(totals['alone lost'], 0.0, delta=0.1)
        self.assertEqual(totals['long'], 0)

    def test_waiting_in_the_door_is_lost(self):
        way = COME, (0.8, 0.0, 0.0), (3.0, 0.0, 0.0), (0.8, 200.0, 0.0), (1.0, 400.0, 0.0)
        mate = walk(COME, (0.5, -100.0, 0.0), (20.0, -100.0, 0.0))
        totals = self.count(walk(*way), mate)
        self.assertEqual((totals['passes'], totals['near'], totals['long']), (1, 1, 1))
        self.assertAlmostEqual(totals['near lost'], 3.0, delta=0.1)
        # The same with an enemy there is nobody's company.
        self.assertEqual(self.count(walk(*way), mate, teams=(1, 2))['near'], 0)
        # Who holds the door for a minute counts as ten seconds.
        way = COME, (0.8, 0.0, 0.0), (60.0, 0.0, 0.0), (0.8, 200.0, 0.0), (1.0, 400.0, 0.0)
        self.assertEqual(self.count(walk(*way))['alone lost'], doors.MOST_LOST)

    def test_who_turns_back_or_dies_has_not_passed(self):
        self.assertEqual(self.count(walk(COME, (0.8, 0.0, 0.0), (0.8, -200.0, 0.0), (1.0, -400.0, 0.0)))['passes'], 0)
        self.assertEqual(self.count(walk(COME, (0.8, 0.0, 0.0)))['passes'], 0)

    def test_gaps_and_jumps_end_a_life(self):
        times, places = walk(COME, (1.0, 0.0, 0.0))
        self.assertEqual(len(doors.split_lives(times, places)), 1)
        late = times + np.where(np.arange(len(times)) >= 50, 1.1, 0.0)
        self.assertEqual([len(life) for life in doors.split_lives(late, places)], [50, len(times) - 50])
        moved = places + np.where(np.arange(len(times)) >= 50, 300.0, 0.0)[:, None]
        self.assertEqual(len(doors.split_lives(times, moved)), 2)


def play_bytes(walks, map_name=b'de_Test'):
    """A .bbplay file of (entity, times, places), as the server writes it: by time."""
    rows = np.zeros(sum(len(times) for _, times, _ in walks), [(name, '<f4') for name in detect.PLAY_COLUMNS])
    rows['entity'] = np.concatenate([np.full(len(times), entity) for entity, times, _ in walks])
    rows['time'] = np.concatenate([times for _, times, _ in walks])
    for axis, values in zip('xyz', np.concatenate([places for _, _, places in walks]).T):
        rows[axis] = values
    header = struct.pack('<8s3If64s', b'BBPLAY\0\0', 1, 128, len(detect.PLAY_COLUMNS), detect.PLAY_SPACING, map_name)
    return header.ljust(128, b'\0') + rows[np.argsort(rows['time'], kind='stable')].tobytes()


def snapshot_bytes(walks, flags, owner=0, map_name=b'de_test'):
    """A .bbsnap file of (entity, team, times, places) at one clock; the player at index owner recorded it."""
    data = [struct.pack('<8sII64s32siiIII', b'BBSNAP\0\0', 4, 132, map_name, b'cstrike', 48, 0, 32, flags, 0)]
    for index, time in enumerate(walks[0][2]):
        data.append(FRAME.pack(time, 0, len(walks), NOBODY if flags else owner, 0, 0.0, 0, 0, 0, 0.0, 0.0, b'', b''))
        for entity, team, _, places in walks:
            data.append(PLAYER.pack(entity, team, ALIVE, *places[index], 9e3, 9e3, 9e3, *([0.0] * 6), -1.0, -1.0, 28,
                                    -1))
    return b''.join(data)


class FileTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.maps, self.games = self.folder / 'maps', self.folder / 'games'
        self.maps.mkdir()
        self.games.mkdir()
        (self.maps / 'de_test.bsp').write_bytes(MapFile(walls(64.0)).bytes())
        (self.maps / 'de_test.nav').write_bytes(nav_bytes())
        self.said = []

    def run_tool(self, *arguments):
        return doors.main([str(self.games), '--maps', str(self.maps), *arguments], log=self.said.append)

    def test_a_play_record_tells_teams_by_their_spawns(self):
        first = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
        second = walk(COME, (1.0, -40.0, 0.0), (10.0, -40.0, 0.0))
        enemy = walk((3.0, 200.0, 0.0), (1.0, 40.0, 0.0), (10.0, 40.0, 0.0), start=CT_SPAWN)
        again = walk((1.0, 20.0, 300.0), (1.0, 40.0, 300.0), start=(20.0, 280.0), begin=200.0)
        _, rows = detect.read_play(self.write('one.bbplay', play_bytes([(3, *first), (4, *second), (5, *enemy),
                                                                        (5, *again)])))
        found = doors.read_openings(self.maps, 'de_test')
        lives = list(doors.play_lives(rows, found))
        # A life that begins elsewhere is of the team the player had.
        self.assertEqual([(int(life.entity), life.team) for life in lives], [(3, 1), (4, 1), (5, 2), (5, 2)])
        totals = doors.count(lives, found)
        self.assertAlmostEqual(totals['together 0'], 20.0, delta=0.6)

    def write(self, name, data):
        path = self.games / name
        path.write_bytes(data)
        return path

    def test_whose_life_counts_in_a_snapshot(self):
        first = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
        second = walk(COME, (1.0, -40.0, 0.0), (10.0, -40.0, 0.0))
        players = [(3, 1, *first), (4, 1, *second)]
        found = doors.read_openings(self.maps, 'de_test')
        for flags, expected in ((1, 20.0), (0, 10.0)):
            name, lives = doors.snapshot_lives(self.write('one.bbsnap', snapshot_bytes(players, flags)))
            self.assertEqual(name, 'de_test')
            self.assertAlmostEqual(doors.count(lives, found)['together 0'], expected, delta=0.6)

    def test_a_recording_without_teammates_is_left_out(self):
        # Such a file knows no hold-ups, which is no sign that there were none.
        first = walk(COME, (1.0, 0.0, 0.0), (10.0, 0.0, 0.0))
        second = walk(COME, (1.0, -40.0, 0.0), (10.0, -40.0, 0.0))
        self.write('alone.bbsnap', snapshot_bytes([(3, 1, *first)], 0))
        self.write('both.bbsnap', snapshot_bytes([(3, 1, *first), (4, 1, *second)], 0))
        self.assertEqual(self.run_tool('--json', str(self.folder / 'out.json')), 0)
        self.assertRegex(self.said[0], '1 of its files are left out')
        self.assertRegex(self.said[1], r'games, minutes of life +1, 0')

    def test_table_and_numbers(self):
        for number, seconds in enumerate((10.0, 20.0)):
            stand = [walk(COME, (1.0, x, 0.0), (seconds, x, 0.0)) for x in (0.0, -40.0)]
            self.write(f'de_test-{number}.bbplay', play_bytes([(3, *stand[0]), (4, *stand[1])]))
        out = self.folder / 'out.json'
        self.assertEqual(self.run_tool('--json', str(out)), 0)
        self.assertIn('slow together, under 60, % of life', self.said[0])
        rows = json.loads(out.read_text())[str(self.games)]
        value, error = rows['slow together, under 60']['de_test']
        self.assertGreater(value, 80.0)
        self.assertGreater(error, 0.0)
        self.assertIsNone(rows['lost in a pass, alone']['de_test'])

    def test_a_map_without_its_files_is_named(self):
        (self.maps / 'de_test.nav').unlink()
        self.write('de_test-0.bbplay', play_bytes([(3, *walk(COME))]))
        self.assertEqual(self.run_tool(), 1)
        self.assertRegex(self.said[0], 'has no de_test.nav')

    def test_the_error_leaves_out_one_game_at_a_time(self):
        games = [{'above': above, 'below': 10.0} for above in (1.0, 2.0, 3.0)]
        value, error = doors.ratio(games, ('above',), 'below', 100.0)
        self.assertAlmostEqual(value, 20.0)
        # Of equal games it is the standard error of their mean.
        self.assertAlmostEqual(error, 10.0 / 3 ** 0.5)
        self.assertEqual(doors.ratio(games[:1], ('above',), 'below', 1.0), (0.1, None))
        self.assertIsNone(doors.ratio([{'above': 0.0, 'below': 0.0}], ('above',), 'below', 1.0))


if __name__ == '__main__':
    unittest.main()
