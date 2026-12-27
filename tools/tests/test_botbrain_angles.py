import contextlib
import io
import json
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

try:
    import numpy as np

    import botbrain_angles as angles
    import botbrain_detect as detect
    import botbrain_tells as tells
except ModuleNotFoundError as missing:
    if missing.name != 'numpy':
        raise
    raise unittest.SkipTest('numpy is not installed')

START = detect.GAME_START_SECONDS
EMPTY, SOLID = -1, -2
# A map of one level. A wall 16 units thick stands at x = 0 from y = 0 on, and south of it is open. West of the wall is
# area 0, of the south end area 1. Terrorists in both first see enemies at one place east of the wall.
WALL = 16.0
PLACE = (300.0, 300.0, 53.0)
SPAWNS = {'info_player_deathmatch': (-300, 1500, 36), 'info_player_start': (400, 1500, 36)}
# The view from beyond the wall's south end to PLACE as it opens, after OPENS seconds.
OPENS, TOWARD_PLACE = 7.4, 47.0


def bsp_bytes(brushes=(), end=0):
    """A map whose world is that wall, from y = end on; brushes are entities with the wall's own model moved."""
    def leaf(contents):
        return struct.pack('<2i6h2H4B', contents, -1, *[0] * 6, 0, 0, 0, 0, 0, 0)

    def node(plane, front, back):
        return struct.pack('<i2h6h2H', plane, front, back, *[0] * 6, 0, 0)

    def model(head, low, high):
        return struct.pack('<9f4i3i', *low, *high, 0, 0, 0, head, 0, 0, 0, 0, 0, 0)

    entities = ''.join('{\n"classname" "%s"\n"origin" "%d %d %d"\n}\n' % (name, *origin)
                       for name, origin in SPAWNS.items())
    entities += ''.join('{\n"classname" "%s"\n"model" "*1"\n"origin" "%d %d %d"\n"rendermode" "%d"\n}\n' % brush
                        for brush in brushes)
    planes = b''.join(struct.pack('<4fi', *plane, 0) for plane in
                      ((0, 1, 0, end), (1, 0, 0, 0), (1, 0, 0, WALL), (0, 1, 0, 100)))
    # The world: north of its end, east of x = 0 and west of x = WALL is solid. Leaf 0 is solid, 1 empty, as in the
    # game.
    nodes = [node(0, 1, ~1), node(1, 2, ~1), node(2, ~1, ~0),
             # The pane: the same but only up to y = 100.
             node(0, 4, ~1), node(3, ~1, 5), node(1, 6, ~1), node(2, ~1, ~0)]
    lumps = [b''] * 15
    lumps[0] = entities.encode() + b'\0'
    lumps[1], lumps[5], lumps[10] = planes, b''.join(nodes), leaf(SOLID) + leaf(EMPTY)
    lumps[14] = model(0, (-4096,) * 3, (4096,) * 3) + model(3, (0, 0, -100), (WALL, 100, 200))
    head, body = b'', b''
    for lump in lumps:
        head += struct.pack('<2i', 4 + 15 * 8 + len(body), len(lump))
        body += lump
    return struct.pack('<i', 30) + head + body


def crc_of(bsp):
    """The checksum of a map as MapCrc in src/botbrain/map/bsp.cpp has it, bit by bit."""
    crc = 0xFFFFFFFF
    for lump in range(1, 15):
        offset, size = struct.unpack_from('<2i', bsp, 4 + 8 * lump)
        for byte in bsp[offset:offset + size]:
            crc ^= byte
            for _ in range(8):
                crc = crc >> 1 ^ (0xEDB88320 if crc & 1 else 0)
    return crc


# Brushes are entities, which do not count in it.
CRC = crc_of(bsp_bytes())


def nav_bytes(areas):
    """A navigation mesh of flat areas, (west, north, east, south, height), with a spot and a link to step over."""
    made = struct.pack('<3I', 0xFEEDFACE, 5, 0) + struct.pack('<H', 1) + struct.pack('<H', 5) + b'Yard\0'
    made += struct.pack('<I', len(areas))
    for number, (west, north, east, south, height) in enumerate(areas):
        made += struct.pack('<IB6f2f', number + 1, 0, west, north, height, east, south, height, height, height)
        made += struct.pack('<2I', 1, 1) + struct.pack('<3I', 0, 0, 0)
        made += struct.pack('<B', 1) + struct.pack('<I3fB', 1, 0, 0, 0, 0)
        made += struct.pack('<B', 0) + struct.pack('<I', 0) + struct.pack('<H', 0)
    return made


def play_bytes(name, rows):
    """A play record of a map, as src/botbrain/play_record.h has it."""
    return struct.pack('<8s3If64s', b'BBPLAY', 1, 128, len(rows.dtype), 0.043, name.encode()).ljust(
        128, b'\0') + rows.tobytes()


def panes(x, first, last, top=200):
    """Opaque panes 16 units thick from y = first on to last, 100 units each, up to a height."""
    return tuple(('func_wall', x, y, top - 200, 0) for y in range(first, last, 100))


def threat_bytes(cells, crc=CRC):
    """Cells are (rate, [(share, point), ...]), those of terrorists first."""
    made = struct.pack('<8s5I', b'BBTHREAT', 1, crc, len(cells) // 2, 3, 20).ljust(64, b'\0')
    for rate, places in cells:
        made += struct.pack('<f', rate)
        for share, point in list(places) + [(0.0, (0, 0, 0))] * (3 - len(places)):
            made += struct.pack('<4f', share, *point)
    return made


def presence_bytes(cells, crc=CRC):
    made = struct.pack('<8s5I', b'BBPRESEN', 1, crc, len(cells) // 2, 21, 20).ljust(64, b'\0')
    return made + b''.join(bytes(round(255 * share) for share in cell) for cell in cells)


AREAS = ((-1000, 0, 0, 2000, 0), (-1000, -1000, 1000, 0, 0), (0, 0, 1000, 2000, 0))
THREATS = [(4.0, [(0.5, PLACE)]), (4.0, [(0.5, PLACE)]), (0.0, [])] + [(0.0, [])] * 3


class YardTests(unittest.TestCase):
    """A folder with the map, and players on it."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.write()

    def write(self, brushes=(), threats=THREATS, crc=CRC):
        (self.folder / 'yard.bsp').write_bytes(bsp_bytes(brushes))
        (self.folder / 'yard.nav').write_bytes(nav_bytes(AREAS))
        (self.folder / 'yard.bbthreat').write_bytes(threat_bytes(threats, crc))

    def write_presence(self, cells, crc=CRC):
        cells = cells + [[1.0] * 21] * (6 - len(cells))
        (self.folder / 'yard.bbpresence').write_bytes(presence_bytes(cells, crc))

    def life(self, yaw, episode=0, seconds=12.0, speed=250.0, spawn='info_player_deathmatch', aside=0, pitch=0,
             **columns):
        """A player running south from his spawn, or from so far beside it, on into the open. A terrorist has the wall
        on his left, a counter-terrorist on his right. yaw and other columns are one value or one for each row."""
        count = round(seconds / detect.PLAY_SPACING)
        made = np.zeros(count, [(name, '<f4') for name in detect.PLAY_COLUMNS])
        since = np.arange(count) * detect.PLAY_SPACING
        made['time'] = START + 1 + 100 * episode + since
        made['entity'], made['episode'], made['onGround'] = 1, episode, 1
        made['x'], made['y'], made['z'] = SPAWNS[spawn]
        made['x'] += aside
        made['y'] -= speed * since
        made['speed'] = speed
        made['pitch'] = pitch
        way = np.radians(-90 - np.broadcast_to(yaw, count).astype(np.float64))
        made['velForward'], made['velLeft'] = speed * np.cos(way), speed * np.sin(way)
        made['yawRate'][:-1] = np.diff(np.broadcast_to(yaw, count)) / detect.PLAY_SPACING
        for name, value in columns.items():
            made[name] = value
        return made

    def rows(self, yaw, lives=30, **how):
        start = np.zeros(1, [(name, '<f4') for name in detect.PLAY_COLUMNS])
        start['episode'] = -1
        return np.concatenate([start] + [self.life(yaw, number, **how) for number in range(lives)])

    def count(self, yaw, lives=30, **how):
        return angles.read_map(self.folder, 'yard').count(self.rows(yaw, lives, **how))

    def checked(self, *arguments, **how):
        return self.count(*arguments, **how)['likely places checked']

    def backing(self, *arguments, **how):
        return self.count(*arguments, **how)['backing into unchecked places']

    @staticmethod
    def during(first, last, value, otherwise=0.0, seconds=12.0):
        """A column that has a value from first to last, in seconds."""
        made = np.full(round(seconds / detect.PLAY_SPACING), float(otherwise))
        made[round(first / detect.PLAY_SPACING):round(last / detect.PLAY_SPACING)] = value
        return made


class MapTests(YardTests):
    def test_sight_lines(self):
        self.write(brushes=(('func_wall', -500, 1000, 0, 0), ('func_wall', -500, 1500, 0, 2),
                            ('func_illusionary', -500, 1800, 0, 0), ('func_wall" "classname" "func_illusionary',
                                                                     -500, 1200, 0, 0)))
        sight = angles.read_map(self.folder, 'yard').sight
        ends = [((-100, 500, 50), (100, 500, 50)), ((-100, -10, 50), (100, -10, 50)),
                ((-100, 500, 50), (100, -800, 50)),
                ((-100, 500, 50), (-100, 100, 50)), ((8, 500, 50), (100, 500, 50)),
                # Through the opaque pane, past its end, through the glass one and through one that is no wall.
                ((-600, 1050, 50), (-400, 1050, 50)), ((-600, 1150, 50), (-400, 1150, 50)),
                ((-600, 1550, 50), (-400, 1550, 50)), ((-600, 1850, 50), (-400, 1850, 50)),
                # Through one named a wall and something else, which is what it is called first.
                ((-600, 1250, 50), (-400, 1250, 50))]
        clear = sight.clear(*np.array(ends, np.float64).transpose(1, 0, 2))
        self.assertEqual(clear.tolist(), [False, True, True, True, False, False, True, True, True, False])

    def test_areas(self):
        found = angles.read_map(self.folder, 'yard').mesh.areas([(-500, 500, 36), (500, -500, 36), (500, 1000, 36),
                                                                 (1100, 1000, 36), (-500, -1200, 36)])
        self.assertEqual(found.tolist(), [0, 1, 2, 2, 1])

    def test_an_area_far_below_is_not_stood_on(self):
        # Beside a roof 1000 units up: 119 units over the ground one stands on it, much higher the roof is nearer. Under
        # the roof one does not stand on it, and on it one does not stand on the ground.
        (self.folder / 'roof.nav').write_bytes(nav_bytes([(0, 0, 500, 500, 0), (500, 0, 900, 500, 1000),
                                                          (0, 0, 100, 100, 100)]))
        mesh = angles.Mesh(self.folder / 'roof.nav')
        points = [(400, 250, 112), (400, 250, 960), (600, 250, 1040), (600, 250, 40), (48, 48, 120), (48, 48, 80)]
        self.assertEqual(mesh.areas(points).tolist(), [0, 1, 1, 0, 2, 0])
        # Asked again, together with others, it says the same.
        self.assertEqual(mesh.areas(points[::-1] + [(800, 0, 1000)]).tolist(), [0, 2, 0, 1, 1, 0, 1])

    def test_a_place_the_view_goes_to_is_checked(self):
        # The place comes into sight round the wall's end, up and to the left of who runs south.
        found = self.count(-90.0)
        self.assertEqual(found['likely places checked'], 0)
        self.assertAlmostEqual(found['likely place, off as it opens'], 90 + TOWARD_PLACE, delta=2)
        # It opens after 7.4 s, 47 degrees to the left of east. The view goes there just
        # before or within a second, too late, leaves just before, or leaves too early.
        for first, last, share in ((7.0, 12, 100), (8.1, 12, 100), (9.0, 12, 0), (6.0, 7.2, 100), (6.0, 6.5, 0)):
            view = np.full(round(12 / detect.PLAY_SPACING), -90.0)
            view[round(first / detect.PLAY_SPACING):round(last / detect.PLAY_SPACING)] = 50.0
            self.assertEqual(self.count(view)['likely places checked'], share, (first, last))

    def test_backing_into_an_unchecked_place(self):
        # The place now lies south, where he goes, from the start in the open and unseen behind his back.
        place = (-300.0, -1800.0, 53.0)
        self.write(threats=[(4.0, [(0.5, place)])] * 2 + THREATS[2:])
        self.assertGreater(self.count(90.0)['backing into unchecked places'], 85)
        self.assertEqual(self.count(-90.0)['backing into unchecked places'], 0)
        # Standing with his back to it is no backing, nor is flying.
        self.assertIsNone(self.backing(90.0, speed=30.0))
        self.assertIsNone(self.backing(90.0, onGround=0))
        # Nor with an enemy known.
        self.assertIsNone(self.backing(90.0, enemyDistance=0.5))
        # Going sideways, with the place 110 or 120 degrees from the view, or 80.
        self.assertGreater(self.backing(20.0), 85)
        self.assertGreater(self.backing(150.0), 85)
        self.assertEqual(self.backing(-10.0), 0)
        # A look at it holds for 3 s: of 11 s moving, that is of the one before it, half a second of it and all after.
        self.assertAlmostEqual(self.backing(self.during(2.0, 2.5, -90.0, 90.0)), 100 * (1 + 6.5) / 11, delta=3)

    def test_a_place_to_the_side_of_the_way_is_not_gone_into(self):
        # Far west, 68 to 112 degrees off the way south, and behind who looks east.
        self.write(threats=[(4.0, [(0.5, (-4000.0, 0.0, 53.0))])] * 2 + THREATS[2:])
        self.assertEqual(self.backing(0.0), 0)

    def test_how_near_the_view_has_to_pass(self):
        # In the time that counts the place goes from 41 to 57 degrees left of east.
        self.assertEqual(self.checked(28.0), 100)
        self.assertEqual(self.checked(21.0), 0)

    def test_a_place_above_or_below_the_view(self):
        # 20 degrees up or down, at 850 units. A view down has a pitch over 0.
        for height, pitch in ((300, -20.0), (-300, 20.0)):
            self.write(threats=[(4.0, [(0.5, (300.0, 300.0, 53.0 + height))])] * 2 + THREATS[2:])
            self.assertEqual(self.checked(TOWARD_PLACE, pitch=pitch), 100)
            self.assertEqual(self.checked(TOWARD_PLACE), 0)
            self.assertEqual(self.checked(TOWARD_PLACE, pitch=-pitch), 0)
            self.assertAlmostEqual(self.count(TOWARD_PLACE)['likely place, off as it opens'], 20, delta=2)

    def test_a_counter_terrorist_has_his_own_places(self):
        # East of the wall with places west of it: one as his team knows it, one as the others do.
        his, theirs = (-400.0, 300.0, 53.0), (-400.0, -700.0, 53.0)
        ours = [(0.0, []), (4.0, [(0.5, his)]), (4.0, [(0.5, his)])]
        self.write(threats=[(4.0, [(0.5, theirs)])] * 3 + ours)
        how = {'spawn': 'info_player_start'}
        self.assertEqual(self.checked(180 - TOWARD_PLACE, **how), 100)
        self.assertEqual(self.checked(-135.0, **how), 0)
        # Both are his, and his enemies are four times as often near the one he looks at. Terrorists' are not.
        both = (4.0, [(0.5, his), (0.5, theirs)])
        self.write(threats=THREATS[:3] + [(0.0, []), both, both])
        self.assertEqual(self.checked(180 - TOWARD_PLACE, **how), 50)
        often, seldom = [0.8] * 21, [0.2] * 21
        self.write_presence([seldom, often, seldom, often, seldom, often])
        self.assertAlmostEqual(self.checked(180 - TOWARD_PLACE, **how), 80, delta=0.5)

    def test_an_enemy_known_near_the_time_it_opens(self):
        for first, last, counts in ((OPENS - 0.6, OPENS - 0.3, False), (OPENS - 2.4, OPENS - 1.6, True),
                                    (OPENS + 1.2, OPENS + 1.6, False), (OPENS + 2.6, OPENS + 3.0, True)):
            known = self.during(first, last, 0.5)
            self.assertEqual(self.checked(TOWARD_PLACE, enemyDistance=known), 100 if counts else None, (first, last))

    def test_a_place_seen_through_a_gap(self):
        # The line to the place goes along the wall's end at about 125 units a second. A gap of 40 shows it for a third
        # of a second, one of 100 for longer than half of one.
        for gap, counts in ((40, False), (100, True)):
            self.write(brushes=panes(0, -800 - gap, -gap))
            self.assertEqual(self.checked(TOWARD_PLACE), 100 if counts else None, gap)

    def test_a_place_hidden_for_a_moment_opens_once(self):
        # A pane beyond the wall's end hides it again for 0.8 s, two for 1.6 s. He looks only the first time.
        view = self.during(OPENS - 0.4, OPENS + 0.7, TOWARD_PLACE, -90.0, seconds=13.0)
        for last, share in ((-200, 100), (-300, 50)):
            self.write(brushes=panes(0, last, -100))
            self.assertEqual(self.checked(view, seconds=13.0), share, last)

    def test_a_place_that_an_area_names_while_in_sight_does_not_open(self):
        # He sees it from the start, but only the area he comes to names it.
        south = [(4.0, [(0.5, (-300.0, -1800.0, 53.0))])]
        self.write(threats=THREATS[2:3] + south + THREATS[2:])
        self.assertIsNone(self.checked(-90.0))
        # One that opens just after he left the area that names it does, as that holds for half a second.
        self.write(threats=[(4.0, [(0.5, (300.0, 47.0, 53.0))])] + THREATS[2:3] * 5)
        self.assertEqual(self.checked(9.0), 100)

    def test_lives_that_differ_in_one_recording(self):
        his = (4.0, [(0.5, (-400.0, 300.0, 53.0))])
        self.write(threats=THREATS[:3] + [(0.0, []), his, his])
        rows = np.concatenate([self.rows(TOWARD_PLACE, lives=20)] + [
            self.life(-90.0, number, spawn='info_player_start', seconds=13.0) for number in range(20, 40)])
        found = angles.read_map(self.folder, 'yard').count(rows)
        self.assertEqual(found['likely places checked'], 50)
        # Those who go so slowly that it never opens before them change nothing.
        rows = np.concatenate([self.rows(TOWARD_PLACE)] + [
            self.life(-90.0, number, speed=110.0) for number in range(30, 50)])
        found = angles.read_map(self.folder, 'yard').count(rows)
        self.assertEqual(found['likely places checked'], 100)

    def test_a_place_near_by_does_not_count(self):
        # Close to the wall it opens at 140 units, from farther away at 420.
        near = (50.0, -50.0, 53.0)
        self.write(threats=[(4.0, [(0.5, near)])] * 2 + THREATS[2:])
        self.assertIsNone(self.checked(-45.0, aside=250))
        self.assertIsNotNone(self.checked(-45.0, aside=0))

    def test_a_place_more_often_met_weighs_more(self):
        # One place west of the wall opens past two panes in area 0, where he looks at it, and PLACE in area 1.
        west, view = (-600.0, 700.0, 53.0), -127.0
        for rate, share, found in ((6.0, 0.5, 75), (2.0, 0.5, 50), (4.0, 1.0, 80), (0.8, 0.5, 0), (90.0, 0.05, 0)):
            self.write(brushes=panes(-450, 900, 1100), threats=[(rate, [(share, west)]), (2.0, [(0.5, PLACE)])]
                       + THREATS[2:])
            self.assertAlmostEqual(self.checked(view), found, delta=0.01, msg=(rate, share))

    def test_neighbouring_areas_name_one_place(self):
        # With 16 lives one opening each is too few to tell, two are not.
        for other, one in (((300.0, 400.0, 53.0), True), ((300.0, 500.0, 53.0), False), ((300.0, 300.0, 253.0), False)):
            self.write(threats=[(4.0, [(0.5, PLACE), (0.4, other)])] * 2 + THREATS[2:])
            self.assertEqual(self.checked(TOWARD_PLACE, lives=16) is None, one, other)

    def test_a_crouched_player_sees_from_lower(self):
        # Panes beside his way up to 50: eyes are at 53 standing and at 48 crouched.
        self.write(brushes=panes(-200, -1400, -100, top=50))
        self.assertEqual(self.checked(TOWARD_PLACE), 100)
        self.assertIsNone(self.checked(TOWARD_PLACE, ducking=1))

    def test_what_does_not_count(self):
        self.assertIsNone(self.count(-90.0, lives=angles.LEAST_PLACES - 1)['likely places checked'])
        rows = np.concatenate([self.life(-90.0, number) for number in range(31)])
        yard = angles.read_map(self.folder, 'yard')
        self.assertEqual(yard.count(rows)['likely places checked'], 0)
        # With an enemy known all along nothing does, nor in a life that begins at no spawn.
        known = rows.copy()
        known['enemyDistance'] = 0.5
        self.assertEqual(set(yard.count(known).values()), {None})
        astray = rows.copy()
        astray['x'] -= 700
        self.assertEqual(set(yard.count(astray).values()), {None})

    def test_a_place_where_nobody_is_yet_weighs_less(self):
        # Two places open: one north, where he looks, on area 2 as the first is, and one south-east on area 1, which the
        # wall's end hides until he is there. By the round's time an enemy is near the first four times as often.
        other = (300.0, -700.0, 53.0)
        self.write(threats=[(4.0, [(0.5, PLACE), (0.5, other)])] * 2 + THREATS[2:])
        without = self.count(50.0)['likely places checked']
        self.assertEqual(without, 50)
        late = [0.0] + [0.8] * 20
        self.write_presence([late, [0.2] * 21, late])
        self.assertTrue(angles.read_map(self.folder, 'yard').timed)
        self.assertAlmostEqual(self.count(50.0)['likely places checked'], 80, 0)
        # The clock is the round's: both open in its second five seconds, whatever the server's time.
        self.write_presence([[0.2] + [0.8] + [0.2] * 19, [0.2] * 21, [0.2] + [0.8] + [0.2] * 19])
        self.assertAlmostEqual(self.count(50.0)['likely places checked'], 80, 0)

    def refused(self, problem, name, data):
        """Writes a file in place of the sound one, which has to be refused, and named."""
        file = self.folder / name
        sound = file.read_bytes()
        file.write_bytes(data)
        with self.assertRaisesRegex(ValueError, f'{name}.*{problem}'):
            angles.read_map(self.folder, 'yard')
        file.write_bytes(sound)
        angles.read_map(self.folder, 'yard')

    def test_unsound_tables(self):
        self.write_presence([])
        for name, made in (('yard.bbthreat', threat_bytes(THREATS)),
                           ('yard.bbpresence', presence_bytes([[1.0] * 21] * 6))):
            for data in (b'', made[:40], b'X' + made[1:]):
                self.refused('not a', name, data)
            for data in (made[:-1], made[:-4], made + made[64:], made + b'\0', made[:64]):
                self.refused('size', name, data)
            self.refused('another version of the map', name, made[:12] + struct.pack('<I', CRC ^ 1) + made[16:])
            self.refused('areas', name, made[:16] + struct.pack('<I', 2) + made[20:])
            self.refused('unknown', name, made[:8] + struct.pack('<I', 2) + made[12:])
            self.refused('unknown', name, made[:20] + struct.pack('<I', 4) + made[24:])
        # The rate, a share and a coordinate of the first area.
        made = threat_bytes(THREATS)
        for offset, values in ((64, (math.nan, math.inf, -1.0)), (68, (math.nan, -0.1, 1.1)),
                               (72, (math.nan, math.inf))):
            for value in values:
                self.refused('damaged', 'yard.bbthreat', made[:offset] + struct.pack('<f', value) + made[offset + 4:])

    def test_unsound_meshes(self):
        made, name = nav_bytes(AREAS), 'yard.nav'
        for length in (0, 60, len(made) - 1):
            self.refused('navigation', name, made[:length])
        # The places are one of 5 letters after 14 bytes, then the number of areas and the first one's id and corners.
        places, areas = 14, 21
        self.refused('damaged', name, made[:places] + struct.pack('<H', 0) + made[areas:])
        self.refused('damaged', name, made[:places] + struct.pack('<H', 300) + bytes(300) + made[areas:])
        self.refused('damaged', name, made[:areas] + struct.pack('<I', 0))
        self.refused('damaged', name, made[:areas + 4] + struct.pack('<I', 2) + made[areas + 8:])
        self.refused('damaged', name, made[:areas + 9] + struct.pack('<f', math.nan) + made[areas + 13:])

    def test_unsound_maps(self):
        made, name = bsp_bytes(), 'yard.bsp'
        for data in (b'', made[:100], struct.pack('<i', 29) + made[4:]):
            self.refused('not a map', name, data)
        self.refused('truncated', name, made[:-1])

        def lump(index):
            return struct.unpack_from('<2i', made, 4 + 8 * index)

        def changed(index, offset, kind, value):
            at = lump(index)[0] + offset
            return made[:at] + struct.pack(kind, value) + made[at + struct.calcsize(kind):]

        for index in (1, 5, 10, 14):
            offset, size = lump(index)
            for wrong in (0, size - 1):
                at = 4 + 8 * index
                self.refused('wrong size', name, made[:at] + struct.pack('<2i', offset, wrong) + made[at + 8:])
        # A plane that is no number or not there, a node that is not, a leaf that is not or has no contents, a tree that
        # comes back to its root, and a world without one.
        for change in ((1, 0, '<f', math.nan), (1, 12, '<f', math.inf), (5, 0, '<i', 4), (5, 0, '<i', -1),
                       (5, 4, '<h', 7), (5, 4, '<h', -3), (10, 0, '<i', 0), (5, 24 + 4, '<h', 0), (14, 36, '<i', 7),
                       (14, 36, '<i', -1)):
            self.refused('tree', name, changed(*change))
        # A harmless change leaves a map, but not the one its threats were made for.
        with self.assertRaisesRegex(ValueError, 'yard.bbthreat.*another version'):
            (self.folder / name).write_bytes(changed(1, 12, '<f', 1.0))
            angles.read_map(self.folder, 'yard')
        self.write()
        for text in (b'{ "classname" "worldspawn"\0', b'"classname" "worldspawn"\0', b'{ "classname" }\0',
                     b'{ { } }\0'):
            offset, size = lump(0)
            self.refused('entities', name, made[:offset] + text.ljust(size, b'\0') + made[offset + size:])
        self.refused('spawn', name, made.replace(b'info_player_start', b'info_player_stark'))

    def test_files_that_do_not_fit(self):
        self.assertIsNone(angles.read_map(self.folder, 'elsewhere'))
        (self.folder / 'yard.bbthreat').write_bytes(threat_bytes(THREATS[:4]))
        with self.assertRaisesRegex(ValueError, 'areas'):
            angles.read_map(self.folder, 'yard')
        (self.folder / 'yard.bbthreat').write_bytes(b'BBTHREAT')
        with self.assertRaisesRegex(ValueError, 'threat'):
            angles.read_map(self.folder, 'yard')
        self.write()
        (self.folder / 'yard.nav').write_bytes(nav_bytes(AREAS)[:60])
        with self.assertRaisesRegex(ValueError, 'navigation'):
            angles.read_map(self.folder, 'yard')

    def test_the_scorecard_has_the_rows_only_with_the_map(self):
        rows = np.concatenate([self.life(-90.0, number) for number in range(31)])
        self.assertFalse(set(angles.TELLS) & set(tells.count(rows)))
        found = tells.count(rows, angles.read_map(self.folder, 'yard'))
        self.assertEqual(found['likely places checked'], 0)
        self.assertEqual(found['speed, no enemy'], 250)
        self.assertEqual(list(found), list(tells.TELLS) + list(angles.TELLS))


class OverMapsTests(unittest.TestCase):
    NAME = 'likely places checked'

    def column(self, **maps):
        return [(where, {self.NAME: value}) for where, values in maps.items() for value in values]

    def test_maps_count_the_same_and_only_those_of_all(self):
        columns = {'new': self.column(dust=[70, 72], nuke=[50, 54], train=[20, 20]),
                   'old': self.column(dust=[70] * 9 + [71], nuke=[52, 52]),
                   'people': self.column(dust=[80, 84], nuke=[70, 78, None], inferno=[1, 1]), 'nobody': []}
        found, common, lacking = tells.over_maps(columns, self.NAME)
        self.assertEqual(common, ['dust', 'nuke'])
        self.assertEqual(lacking, {'inferno': ['new', 'old'], 'train': ['old', 'people']})
        self.assertEqual({column: one and one['mean'] for column, one in found.items()},
                         {'new': 61.5, 'old': 61.05, 'people': 78, 'nobody': None})
        self.assertEqual([found[column]['recordings'] for column in ('new', 'old', 'people')], [4, 12, 4])
        # Twice the standard error of each map's mean, 2 and 4, make that of the mean of both. How maps differ is no
        # part of it.
        self.assertAlmostEqual(found['new']['error'], math.hypot(2, 4) / 2)
        self.assertEqual(found['new']['maps']['train']['mean'], 20)
        self.assertAlmostEqual(found['new']['low'], (70.2 + 50.4) / 2)
        self.assertAlmostEqual(found['new']['high'], (71.8 + 53.6) / 2)

    def test_no_map_in_common(self):
        columns = {'new': self.column(dust=[70]), 'old': self.column(nuke=[50])}
        found, common, lacking = tells.over_maps(columns, self.NAME)
        self.assertEqual((common, lacking), ([], {'dust': ['old'], 'nuke': ['new']}))
        self.assertNotIn('mean', found['new'])
        self.assertEqual(found['new']['maps']['dust']['mean'], 70)


class ScorecardTests(YardTests):
    def scorecard(self, *arguments):
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            tells.main(['--people', str(self.folder / 'people.json'), '--json', str(self.folder / 'out.json'),
                        *map(str, arguments)])
        return said.getvalue(), json.loads((self.folder / 'out.json').read_text())

    def test_the_command(self):
        # Two maps with the same files. The new bots look at the place on one and not on the other, where they played
        # more games, the old ones played only the first, and so did people.
        name = 'likely places checked'
        for ending in ('bsp', 'nav', 'bbthreat'):
            (self.folder / f'court.{ending}').write_bytes((self.folder / f'yard.{ending}').read_bytes())
        looks, away = self.rows(TOWARD_PLACE), self.rows(-90.0)
        records = {'new/0': ('yard', looks), 'new/1': ('yard', looks), 'old/0': ('yard', away),
                   'old/1': ('yard', looks), 'people/pro': ('yard', looks), 'people/public': ('yard', looks)}
        records |= {f'new/{number}': ('court', away) for number in range(2, 6)}
        for file, (where, rows) in records.items():
            (self.folder / file).parent.mkdir(exist_ok=True)
            (self.folder / f'{file}.bbplay').write_bytes(play_bytes(where, rows))
        (self.folder / 'people.json').write_text(json.dumps({'maps': {'yard': {
            kind: [{'bbplay': f'people/{kind}.bbplay'}] for kind in ('pro', 'public')}}}))
        folders = self.folder / 'new', self.folder / 'old'

        said, found = self.scorecard(*folders)
        self.assertEqual(list(found), list(tells.TELLS))
        self.assertNotIn('likely', said)

        said, found = self.scorecard('--maps', self.folder, *folders)
        self.assertEqual(found[name]['new']['mean'], 100)
        self.assertEqual(found[name]['old']['mean'], 50)
        self.assertEqual({where: one['mean'] for where, one in found[name]['new']['maps'].items()},
                         {'yard': 100, 'court': 0})
        self.assertIn('mean of yard, each map counting the same; left out: court (none in old, pro, public)', said)
        self.assertIn('No .bbpresence', said)
        self.assertNotIn('  court', said)
        # The other rows are over all recordings, as before.
        self.assertEqual(found['speed, no enemy']['new']['recordings'], 6)

        said, _ = self.scorecard('--maps', self.folder, '--by-map', *folders)
        table = [line.split() for line in said.splitlines()]
        row = next(number for number, line in enumerate(table) if line[:3] == name.split())
        self.assertEqual(table[row][3], '100.00')
        self.assertEqual(table[row + 1], ['court', '0.00', '+-', '0.00', '-', '-', '-'])
        self.assertEqual(table[row + 2][:7], ['yard', '100.00', '+-', '0.00', '50.00', '+-', '100.00'])

        # Another folder for the presence, and a file that is not sound.
        (self.folder / 'times').mkdir()
        for where in ('yard', 'court'):
            (self.folder / f'times/{where}.bbpresence').write_bytes(presence_bytes([[1.0] * 21] * 6))
        said, _ = self.scorecard('--maps', self.folder, '--presence', self.folder / 'times', *folders)
        self.assertNotIn('No .bbpresence', said)
        (self.folder / 'yard.bbthreat').write_bytes(b'')
        with self.assertRaisesRegex(SystemExit, 'error: .*yard.bbthreat'):
            self.scorecard('--maps', self.folder, *folders)

    def test_a_map_without_files_is_named(self):
        (self.folder / 'new').mkdir()
        (self.folder / 'new/0.bbplay').write_bytes(play_bytes('elsewhere', self.rows(-90.0, lives=3)))
        (self.folder / 'people.json').write_text(json.dumps({'maps': {}}))
        said, found = self.scorecard('--maps', self.folder, self.folder / 'new')
        self.assertIn('so no likely places: elsewhere', said)
        self.assertEqual(list(found), list(tells.TELLS))


if __name__ == '__main__':
    unittest.main()
