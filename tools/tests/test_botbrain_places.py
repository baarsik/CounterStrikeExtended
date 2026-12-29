"""Check the tables of a map's places: what is read of the trainers' file, what is written and what bots make of it."""
from contextlib import redirect_stderr, redirect_stdout
import io
import math
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/tests')]
import botbrain_train as trainer  # noqa: E402

if trainer.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_places as places  # noqa: E402
import test_botbrain_angles as maps  # noqa: E402

np = trainer.np
# The box of the map that test_botbrain_angles makes.
CENTER, HALF = np.zeros(3), np.full(3, 4096.0)
LOW, SIZE, CELLS = (-4, -3, 0), (9, 7, 3), 6
AHEAD, SIGHTS_AHEAD, LEVEL = 27, 28, 29


def trainers_file(name='yard', center=CENTER, half=HALF, cells=CELLS, grid=None, shares=None):
    """The file as the trainers write it: every third cell of the grid is used, the last one first."""
    if grid is None:
        grid = np.full(int(np.prod(SIZE)), -1, '<i4')
        grid[3 * np.arange(cells)] = np.arange(cells)[::-1]
    if shares is None:
        shares = np.random.default_rng(1).uniform(0.1, 1, (cells, 2, 10, 36))
        shares /= shares.sum(-1, keepdims=True)
    data = struct.pack('<32s6f7i', name.encode(), *center, *half, *LOW, *SIZE, cells) + grid.astype('<i4').tobytes()
    return data + shares[:, :, :9].astype('<f4').tobytes() + shares[:, :, 9].astype('<f4').tobytes(), shares


def whole_file(*parts):
    return b'BBPLACES' + struct.pack('<2i', 1, len(parts)) + b''.join(parts)


def row(x=0.0, y=0.0, yaw=0.0, speed=0.0, terrorist=True):
    """The features of a player that stands on the ground and runs, if it does, to the north."""
    features = np.zeros(434, np.float32)
    way = math.radians(90 - yaw)
    features[[places.FORWARD, places.LEFT]] = speed / 250 * math.cos(way), speed / 250 * math.sin(way)
    features[places.SPEED], features[places.TERRORIST] = speed / 250, terrorist
    features[[places.YAW_SINE, places.YAW_COSINE]] = math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    features[places.MAP_PLACE:places.MAP_PLACE + 3] = np.array((x, y, 36.0)) / 4096
    return features


class PlacesTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.tables = self.folder / 'places.bin'

    def read(self, data):
        self.tables.write_bytes(data)
        return places.read_tables(self.tables)

    def test_the_library_reads_the_same_layout(self):
        source = (ROOT / 'src/botbrain/places.h').read_text(encoding='utf-8')
        for name, value in (('PlaceFileVersion', places.FILE_VERSION), ('PlaceHeaderBytes', places.HEADER_BYTES),
                            ('PlaceCellUnits', places.CELL), ('PlaceCellHeight', places.TALL),
                            ('PlaceBins', places.BINS), ('PlaceTeams', places.TEAMS), ('PlaceGaits', places.GAITS),
                            ('PlaceSectors', places.SECTORS), ('MaxPlaceGrid', places.MAX_GRID)):
            self.assertEqual(int(re.search(rf'\b{name} = (\d+);', source)[1]), value, name)
        self.assertEqual(places.PLACE_INPUTS, 30)

    def test_what_the_file_holds(self):
        data, shares = trainers_file()
        table = self.read(whole_file(data))['yard']
        np.testing.assert_array_equal(table.cells, 3 * np.arange(CELLS))
        np.testing.assert_allclose(table.shares, shares[::-1], atol=1e-6)
        written = places.serialize(table, 0x1234)
        self.assertEqual(written[:8], b'BBPLACES')
        self.assertEqual(struct.unpack_from('<7I3i3I', written, 8),
                         (2, 0x1234, CELLS, 20, 36, 100, 90, *LOW, *SIZE))
        self.assertEqual(written[60:64], bytes(4))
        self.assertEqual(struct.unpack_from(f'<{CELLS}I', written, 64), tuple(range(0, 3 * CELLS, 3)))
        self.assertEqual(len(written), 64 + CELLS * (4 + 720))
        values = np.frombuffer(written, np.uint8, -1, 64 + 4 * CELLS).reshape(CELLS, 2, 10, 36)
        self.assertTrue((values.max(-1) == 255).all())
        path = self.folder / 'yard.bbplaces'
        path.write_bytes(written)
        found = places.read_places(path, 0x1234, (table.center, table.half))
        # A share is off by a half step of its root at most, and by a little more as its row adds up to 1 again.
        self.assertLess(np.abs(found.shares - table.shares).max(), table.shares.max() / 200)

    def test_files_that_are_refused(self):
        whole = whole_file(trainers_file()[0])
        grid = np.full(int(np.prod(SIZE)), -1, '<i4')
        grid[:CELLS] = 0
        shares = np.ones((CELLS, 2, 10, 36))
        shares[2, 1, 9] = 0
        wrong = np.ones((CELLS, 2, 10, 36))
        wrong[0, 0, 0, 0] = np.nan
        for data, why in ((whole[:-4], 'truncated'), (whole + bytes(4), 'size'), (whole[:60], 'truncated'),
                          (b'', 'not a'),
                          (b'BBPLACES' + struct.pack('<2i', 3, 1) + whole[16:], 'version'),
                          (whole_file(trainers_file('../yard')[0]), 'name'),
                          (whole_file(trainers_file()[0], trainers_file()[0]), 'twice'),
                          (whole_file(trainers_file(grid=grid)[0]), 'once'),
                          (whole_file(trainers_file(shares=shares)[0]), 'shares'),
                          (whole_file(trainers_file(shares=wrong)[0]), 'shares')):
            with self.assertRaisesRegex(ValueError, why):
                self.read(data)
        table, path = self.read(whole)['yard'], self.folder / 'yard.bbplaces'
        written, box = places.serialize(table, 1), (table.center, table.half)
        for data, crc, why in ((written, 2, 'another version'), (written[:-1], 1, 'size'), (written + b'\0', 1, 'size'),
                               (written[:12], 1, 'not a'), (written[:64] + written[68:72] + written[68:], 1, 'order'),
                               (written[:-36] + bytes(36), 1, 'empty')):
            path.write_bytes(data)
            with self.assertRaisesRegex(ValueError, why):
                places.read_places(path, crc, box)

    def test_a_grid_far_outside_the_map_is_refused(self):
        # The grid goes from -400, -300 and 0 to 500, 400 and 270. It may pass the box by two cells, and by a
        # player's head in height.
        low, high = np.array([-400.0, -300, 0]), np.array([500.0, 400, 270])
        room = np.array([200, 200, 180])
        head = np.array([0, 0, 36])
        most = low + room - head, high - room - head
        for axis in range(3):
            for end, sign in ((0, 1), (1, -1)):
                for beyond in (0, 1):
                    box = [np.array(each, np.float32) for each in ((-4096,) * 3, (4096,) * 3)]
                    box[end][axis] = most[end][axis] + sign * beyond
                    center, half = (box[0] + box[1]) / 2, (box[1] - box[0]) / 2
                    whole = whole_file(trainers_file(center=center, half=half)[0])
                    path = self.folder / 'yard.bbplaces'
                    path.write_bytes(places.serialize(self.read(whole_file(trainers_file()[0]))['yard'], 1))
                    with self.subTest(axis=axis, end=end, beyond=beyond):
                        if beyond:
                            for read in (lambda: self.read(whole), lambda: places.read_places(path, 1, (center, half))):
                                with self.assertRaisesRegex(ValueError, 'outside'):
                                    read()
                        else:
                            self.read(whole)
                            places.read_places(path, 1, (center, half))

    def test_the_box_counts_as_its_middle_and_half_size_have_it(self):
        # As in turn_network_tests.cpp: by those this box begins a little past -1000.
        low, high = np.float32([-1000, -500, -500]), np.float32([3991.929931640625, 500, 500])
        center, half = (low + high) * np.float32(0.5), (high - low) * np.float32(0.5)
        for first, outside in ((-12, True), (-11, False)):
            with self.subTest(first=first):
                grid = np.array([first, 0, 0]), np.array([1, 1, 1])
                self.assertEqual(places.reaches_outside(center, half, *grid), outside)

    def test_what_a_table_tells(self):
        # Those that stand look east, those that run north look north, and enemies come from the west.
        shares = np.zeros((1, 2, 10, 36))
        shares[:, :, :, [0, 35]] = 0.5
        shares[:, :, 3], shares[:, :, 9] = np.roll(shares[:, :, 0], 9, -1), np.roll(shares[:, :, 0], 18, -1)
        table = places.Table(CENTER, HALF, np.zeros(3), np.array(SIZE), np.array([0]), shares)
        rows = [row(50, 50), row(50, 50, 180), row(50, 50, 90), row(50, 50, 90, 250), row(50, 50, 90, 70),
                row(120, 50), row(148, 50), row(-500, 50)]
        found = places.by_table(table, np.array(rows))
        np.testing.assert_allclose(found[:, 0], [1, 1, 1, 1, 1, 1, 0, 0])
        np.testing.assert_allclose(found[:, AHEAD], [2, 0, 0, 2, 1, 2, 0, 0], atol=1e-3)
        np.testing.assert_allclose(found[:, SIGHTS_AHEAD], [0, 2, 0, 0, 0, 0, 0, 0], atol=1e-3)
        np.testing.assert_allclose(found[[0, 1], LEVEL], [1, 0], atol=1e-3)
        np.testing.assert_allclose(found[0, 1 + 6], math.log(0.5 * 36 + 0.1) / 2, atol=1e-3)
        np.testing.assert_allclose(found[5], found[0], atol=1e-4)
        self.assertFalse(found[6:].any())

    def test_what_a_shape_tells(self):
        # A network that looks where the eye sees farthest, and one that does not care.
        first = np.zeros((1, 20))
        first[0, 2] = 10
        far = [(first, np.zeros(1)), (np.eye(1), np.zeros(1)), (np.eye(1), np.zeros(1))]
        even = [(np.zeros((1, 20)), np.zeros(1)), *far[1:]]
        features = row()
        features[places.EYE_RAYS + 4] = 1
        found = places.by_shape([far, even], features[None])[0]
        self.assertEqual(found[0], 0.5)
        self.assertLess(found[AHEAD], 0.01)
        self.assertAlmostEqual(found[SIGHTS_AHEAD], 2 * 60 / 360, places=5)
        # It is 90 degrees to the left, between 80 and 120, and nearly all of it.
        self.assertAlmostEqual(found[1 + 11], math.log(9 + 0.1) / 2, delta=0.1)
        np.testing.assert_allclose(found[1 + 13:1 + 26], math.log(1.1) / 2, atol=1e-5)

    def test_command(self):
        bsp = maps.bsp_bytes()
        (self.folder / 'yard.bsp').write_bytes(bsp)
        data = whole_file(trainers_file()[0])
        self.tables.write_bytes(data)
        command = [str(self.tables), '--maps', str(self.folder), '--output', str(self.folder)]
        with redirect_stdout(io.StringIO()) as said:
            self.assertEqual(places.main(command), 0)
        self.assertIn(f'yard {maps.CRC:08x}: {CELLS} cells', said.getvalue())
        output = self.folder / 'yard.bbplaces'
        self.assertEqual(output.read_bytes(), places.serialize(self.read(data)['yard'], maps.CRC))
        center, half = places.map_box(self.folder / 'yard.bsp')
        self.assertEqual((*center, *half), (*CENTER, *HALF))
        output.unlink()
        # A table of another version of the map, whose world is another size, is not made into a file.
        self.tables.write_bytes(whole_file(trainers_file(half=HALF + 1)[0]))
        with redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(places.main(command), 1)
        self.assertIn('not the version', errors.getvalue())
        self.assertFalse(output.exists())


if __name__ == '__main__':
    unittest.main()
