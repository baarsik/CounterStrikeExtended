"""Check what is learned of where enemies come into sight, on made-up maps and play."""
from contextlib import redirect_stderr, redirect_stdout
import gc
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as trainer  # noqa: E402

if trainer.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_hand as hands  # noqa: E402
import botbrain_intent as intent  # noqa: E402
import botbrain_sights as sights  # noqa: E402
from test_botbrain_angles import bsp_bytes  # noqa: E402
from test_botbrain_intent import AT_ONCE, GAP, NEVER, Fixed, alternating_view, look_outputs  # noqa: E402
from test_botbrain_intent import write_game, write_recording  # noqa: E402
from test_botbrain_train import training_bytes  # noqa: E402

np = trainer.np

# West of the wall of test_botbrain_angles.py, north of its south end, and a place that it hides from there.
ORIGIN = np.array([[-100.0, 60.0, 36.0]])
EYE = ORIGIN + (0.0, 0.0, sights.VIEW_HEIGHT)
HIDDEN = (300.0, 60.0, 53.0)
SOUTH = np.array([[0.0, -250.0, 0.0]])

# Where somebody stands in the recordings, south of the wall and west of it, and how far that wall reaches there in
# another version of the map.
STAND = (-200.0, -500.0, 36.0)
OTHER_END = -1000.0


def other_version():
    """The same map but for its wall, which goes on farther to the south."""
    return bsp_bytes(end=OTHER_END)


def put_on_map(path, bsp, name='room', stand=STAND):
    """Has the one in a recording stand somewhere on a map, with the walls around that its features then tell."""
    walls, frame = sights.angles.Sight(bsp, glass=True), sights.read_frame(bsp)
    samples = np.array(trainer.TrainingFile(path).samples)
    features = samples['features']
    features[:, sights.PLACE:sights.PLACE + 3] = (np.array(stand) - frame.middle) / frame.half
    yaw = np.degrees(np.arctan2(features[:, sights.SINE], features[:, sights.COSINE]).astype(np.float64))
    across = np.radians(yaw[:, None] + 360.0 / sights.RAY_COUNT * np.arange(sights.RAY_COUNT)).ravel()
    ways = np.stack([np.cos(across), np.sin(across), np.zeros(len(across))], axis=1)
    eyes = np.tile(np.array(stand) + (0.0, 0.0, sights.VIEW_HEIGHT), (len(ways), 1))
    near, far = np.zeros(len(ways)), np.full(len(ways), sights.RAY_UNITS)
    near[walls.clear(eyes, eyes + ways * sights.RAY_UNITS)] = sights.RAY_UNITS
    for _ in range(14):
        middle = (near + far) / 2.0
        clear = walls.clear(eyes, eyes + ways * middle[:, None])
        near, far = np.where(clear, middle, near), np.where(clear, far, middle)
    features[:, sights.EYE_RAYS:sights.EYE_RAYS + sights.RAY_COUNT] = near.reshape(len(yaw), -1) / sights.RAY_UNITS
    samples['features'] = features
    path.write_bytes(training_bytes(samples, map_name=name))


def ring_of(known, ring):
    return known.rings[0, ring * sights.RING:(ring + 1) * sights.RING]


class SightsTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        # Windows keeps files that are still mapped.
        self.addCleanup(gc.collect)
        self.directory = Path(directory.name)
        self.map = self.directory / 'yard.bsp'
        self.map.write_bytes(bsp_bytes())

    def known(self, point=HIDDEN, cells=((-2, 0, 0),), counts=None):
        counts = np.zeros((len(cells), sights.SOURCES, sights.BINS), np.uint8) if counts is None else counts
        points = np.array([[*point, 4.0]], np.float32)
        return sights.SightMap(7, [points, points[:0]], [np.array(cells, np.int32), np.zeros((0, 3), np.int32)],
                               [counts, counts[:0]])

    def test_a_step_that_opens_a_place_tells_of_it(self):
        seer = sights.Seer(self.known(), self.map)
        for velocity, ring in ((SOUTH, 3), (SOUTH * 2.0, 2), (SOUTH * 0.0, None), (-SOUTH, None)):
            known = seer.tell(0, ORIGIN, EYE, velocity)
            told = [index for index in range(2, 5) if ring_of(known, index)[-1] > 0.0]
            self.assertEqual(told, [] if ring is None else [ring], velocity)
        # In sight already, from where nothing hides it; the other team knows no place.
        there = np.array([[-100.0, -200.0, 36.0]])
        self.assertEqual(ring_of(seer.tell(0, there, there, SOUTH), 4)[-1], np.float32(0.5))
        self.assertEqual(seer.tell(1, there, there, SOUTH).rings.sum(), 0.0)

    def test_a_place_is_told_in_its_direction_and_at_its_height(self):
        there = np.array([[-100.0, -200.0, 36.0]])
        eye = there + (0.0, 0.0, sights.VIEW_HEIGHT)
        known = sights.Seer(self.known((300.0, 200.0, 153.0 + sights.BELOW_HEAD)), self.map).tell(0, there, eye, SOUTH)
        self.assertEqual(ring_of(known, 4)[:-1].argmax(), sights.bin_of(45.0))
        level = sights.pitch_at(known, np.array([45.0]))
        self.assertAlmostEqual(float(level[0]), -np.degrees(np.arctan2(100.0, 400.0 * np.sqrt(2.0))), places=3)
        self.assertTrue(np.isnan(sights.pitch_at(known, np.array([-90.0]))[0]))

    def test_no_eye_goes_through_a_wall(self):
        seer = sights.Seer(self.known(), self.map)
        east = np.array([[1000.0, 0.0, 0.0], [300.0, 0.0, 0.0], [10.0, 0.0, 0.0]])
        eyes = np.array([[-300.0, 60.0, 53.0]] * 3)
        np.testing.assert_allclose(seer.after(eyes, east, 0.5)[:, 0], [-50.0, -150.0, -300.0])

    def test_rings_turn_with_the_view(self):
        rings = np.zeros((2, sights.INPUTS), np.float32)
        rings[:, 40], rings[:, sights.BINS] = 1.0, 3.0
        turned = sights.turn_rings(rings, np.array([30.0, -47.5]))
        self.assertEqual(turned[0, :sights.RING].tolist(), np.eye(sights.RING)[34].tolist()[:-1] + [3.0])
        np.testing.assert_allclose(turned[1, 49:51], [0.5, 0.5])

    def test_directions_are_told_from_around_their_place(self):
        counts = np.zeros((1, 2, sights.BINS), np.uint8)
        counts[0, 0, 10], counts[0, 1, 20] = 100, 5
        cells = np.array([[-2, 0, 0]], np.int32)
        own, beside, far = (sights.tell_directions(cells, counts, np.array([[x, 60.0, 36.0]]))[0]
                            for x in (-100.0, 30.0, 300.0))
        people, bots = own[:sights.RING], own[sights.RING:]
        self.assertEqual((people[:-1].argmax(), bots[:-1].argmax()), (10, 20))
        self.assertGreater(people[10], bots[20])
        self.assertAlmostEqual(float(people[10]), np.sqrt(50.0 / 103.0 * 4.0), places=5)
        self.assertEqual(beside.sum(), 0.0)
        near = sights.tell_directions(cells, counts, np.array([[-50.0, 60.0, 36.0]]))[0]
        self.assertTrue(0.0 < near[10] < people[10])
        self.assertEqual(far.sum(), 0.0)

    def test_a_recording_is_not_told_of_its_own_sights(self):
        first = sights.FirstSights(np.zeros(2, int), np.array([[-100.0, 60.0, 36.0]] * 2), np.array([12.0, 52.0]),
                                   np.zeros(2, int), np.array([1, 2]))
        cells = np.array([[-2, 0, 0]], np.int32)
        counts = sights.count_directions(first, 0, cells)
        self.assertEqual([np.flatnonzero(counts[part, 0, 0]).tolist() for part in (0, 1, 2, sights.FOLDS)],
                         [[38, 46], [46], [38], [38, 46]])

    def test_points_are_places_where_somebody_stood(self):
        stood = np.array([[0.0, 0.0, 10.0], [40.0, 0.0, 10.0], [90.0, 0.0, 10.0], [900.0, 0.0, 10.0]])
        points = sights.choose_points(stood, np.array([0, 0, 0, 1]))
        # Of one person's game three enemies, of the bots' one, which counts as much as those together.
        np.testing.assert_allclose(points, [[40.0, 0.0, 10.0, 100.0], [900.0, 0.0, 10.0, 100.0]])
        self.assertEqual(len(sights.choose_points(stood, np.array([0, 0, 0, 1]), most=1)), 1)

    def test_features_tell_where_a_player_is(self):
        features = np.zeros((1, trainer.FEATURE_COUNT), np.float32)
        features[0, [0, 1, 5, 11]] = 0.4, 0.2, 1.0, 1.0
        features[0, 46], features[0, 47] = 1.0, 0.0
        features[0, 50:53] = 0.5, -0.25, 0.0
        frame = sights.read_frame(self.map)
        team, origins, eyes, velocities = sights.places(features, frame)
        self.assertEqual(team.tolist(), [1])
        np.testing.assert_allclose(origins, [[2048.0, -1024.0, 0.0]])
        np.testing.assert_allclose(eyes - origins, [[0.0, 0.0, 12.0]])
        np.testing.assert_allclose(velocities, [[-50.0, 100.0, 0.0]], atol=1e-4)

    def test_the_gradient_is_that_of_the_loss(self):
        rng = np.random.default_rng(1)
        logits, yaw = rng.standard_normal((3, sights.BINS)), np.array([-179.5, 0.0, 91.0])
        _, gradient = sights.bin_loss(logits, yaw)
        for row, output in ((0, 0), (0, 71), (1, 35), (2, 54), (2, 3)):
            step = np.zeros_like(logits)
            step[row, output] = 1e-5
            slope = (sights.bin_loss(logits + step, yaw)[0] - sights.bin_loss(logits - step, yaw)[0]) / 2e-5
            self.assertAlmostEqual(slope, gradient[row, output], places=5)

    def test_a_network_learns_to_go_by_a_ring(self):
        rng = np.random.default_rng(2)

        def pick(count):
            yaw = rng.uniform(-180.0, 180.0, count)
            inputs = rng.random((count, sights.BINS + 1), np.float32) * 0.1
            inputs[np.arange(count), sights.bin_of(yaw)] = 1.0
            return inputs, yaw

        network, standardize = sights.fit_watcher(pick, [sights.BINS], sights.WatchTraining((64,), 1500, 128), rng,
                                                  log=lambda text: None)
        inputs, yaw = pick(200)
        said = network.forward(standardize(inputs))[-1].argmax(axis=1)
        off = np.abs(sights.wrap((said + 0.5) * sights.BIN_DEGREES - 180.0 - yaw))
        self.assertGreater((off < 5.0).mean(), 0.9)
        self.assertEqual(standardize.scale[sights.BINS], 0.0)

    def intent(self, watch):
        rng = np.random.default_rng(8)

        def part(inputs, outputs):
            return (trainer.Network([inputs, 8, outputs], rng),
                    trainer.Standardizer(rng.standard_normal(inputs), rng.random(inputs)))

        law = intent.TurnLaw(np.zeros(3), np.linspace(-0.1, 0.1, intent.TURN_BINS - 1))
        models = [intent.LookModel(*part(intent.INPUTS, intent.OUTPUTS), law) for _ in range(2)]
        hand = hands.HandModel(part(hands.INPUTS, hands.BINS), part(hands.INPUTS + hands.BINS, hands.BINS))
        if watch:
            watch = intent.Watch(*part(intent.INPUTS + sights.INPUTS, sights.BINS), [self.known()],
                                 intent.SightUse(0.25, 1.5, 120.0, 2.0, 20.0, 12))
        return intent.Intent(*models, intent.Settings(), hand, watch or None)

    def test_a_file_keeps_its_sights(self):
        path = self.directory / 'looks.bbintent'
        written = self.intent(True)
        intent.write_intent(path, written)
        read = intent.read_intent(path)
        self.assertEqual(read.watch.use, written.watch.use)
        for before, after in zip(written.watch.maps[0][1:], read.watch.maps[0][1:]):
            for team, same in zip(before, after):
                np.testing.assert_array_equal(team, same)
        for weights, same in zip(written.watch.network.weights, read.watch.network.weights):
            np.testing.assert_array_equal(weights, same)
        data = path.read_bytes()
        self.assertEqual(struct.unpack_from('<I', data, 8), (4,))
        sightless = data[:8] + struct.pack('<I', 3) + data[12:]
        for damaged in (data[:-1], data[:-4], data[:-700], data + b'\0' * 4, sightless):
            path.write_bytes(damaged)
            with self.assertRaises(ValueError):
                intent.read_intent(path)
        # Without sights it is the file it was before there were any.
        intent.write_intent(path, written._replace(watch=None))
        self.assertEqual(struct.unpack_from('<I', path.read_bytes(), 8), (3,))
        with self.assertRaises(ValueError):
            intent.write_intent(path, written._replace(hand=None))
        with self.assertRaises(ValueError):
            intent.write_intent(path, written._replace(watch=written.watch._replace(maps=[])))

    def test_a_file_may_hold_sights_or_the_chance_of_an_enemy_or_both(self):
        path = self.directory / 'looks.bbintent'
        written = self.intent(True)
        cases = (written.watch, 0.0, 4), (written.watch, 0.25, 4), (None, 0.25, 4), (None, 0.0, 3)
        for watch, sure, version in cases:
            settings = written.settings._replace(sure=sure)
            intent.write_intent(path, written._replace(watch=watch, settings=settings))
            data, read = path.read_bytes(), intent.read_intent(path)
            self.assertEqual(struct.unpack_from('<I', data, 8), (version,))
            self.assertEqual(read.settings.sure, sure)
            self.assertEqual(read.watch and read.watch.use, watch and watch.use)
            np.testing.assert_array_equal(read.hand.parts[1][0].biases[-1], written.hand.parts[1][0].biases[-1])
            # Files of the two versions do not pass for each other.
            path.write_bytes(data[:8] + struct.pack('<I', 7 - version) + data[12:])
            with self.assertRaises(ValueError):
                intent.read_intent(path)
        handless = written._replace(watch=None, hand=None, settings=written.settings._replace(sure=0.25))
        with self.assertRaises(ValueError):
            intent.write_intent(path, handless)

    def test_sights_count_little_while_hardly_any_enemy_comes(self):
        write_recording(self.directory / 'still.bbtrain', np.zeros(200))
        tracks = intent.Tracks([trainer.TrainingFile(self.directory / 'still.bbtrain')], 1, np.random.default_rng(1))
        nothing = np.zeros((1, tracks.length, sights.BINS))
        tracks.sights = sights.Known(np.zeros((1, tracks.length, sights.INPUTS)), nothing, nothing)
        # An enemy is certain to come into sight 90 to 95 degrees to the left, if one does.
        certain = np.zeros(sights.BINS)
        certain[54] = 40.0
        watch = intent.Watch(Fixed(certain), lambda inputs: inputs, [], intent.SightUse(patience=0.0, reach=0.0))
        view = np.zeros(1), np.zeros(1)

        def left(log_rate, logit, tries):
            """How many looks are left within a decision, and how many of those go there."""
            looks = intent.Looks(tracks, Fixed(look_outputs(log_rate)), Fixed(look_outputs(logit)),
                                 intent.Settings(sure=0.1), 0.0, np.random.default_rng(1), watch)
            count = there = 0
            for _ in range(tries):
                looks.elapsed[:], looks.target[:], looks.past[:], looks.followed[:] = 9.0, 0.0, np.nan, -1
                looks.advance(0, tracks.features[:, 0], looks.rows(0, *view), *view)
                if looks.elapsed[0] < 1.0:
                    count += 1
                    there += 90.0 <= looks.target[0, 0] <= 95.0
            return count / tries, there / max(count, 1)

        # The chance that one comes: even, a tenth of what counts in full, and none.
        hardly = np.log(0.01 / 0.99)
        self.assertAlmostEqual(left(NEVER, 0.0, 800)[0], 1.0 - np.exp(-48.0 * GAP), delta=0.05)
        self.assertAlmostEqual(left(NEVER, hardly, 800)[0], 1.0 - np.exp(-4.8 * GAP), delta=0.05)
        self.assertEqual(left(NEVER, -30.0, 800)[0], 0.0)
        self.assertGreater(left(AT_ONCE, 0.0, 100)[1], 0.9)
        self.assertLess(left(AT_ONCE, -30.0, 200)[1], 0.1)

    def write_people(self, count, bsp, enemy=40.0, first=0, name='room'):
        """Recordings of people on a map, who each meet an enemy in this direction."""
        rng = np.random.default_rng(3)
        for index in range(first, first + count):
            yaw = alternating_view(rng, 8 + index)
            path = self.directory / f'{index}.bbtrain'
            write_recording(path, yaw, sight_from=len(yaw) - 3, enemy=enemy)
            put_on_map(path, bsp, name)

    def learn(self, output, *options):
        """What the tool says as it learns all recordings in the folder."""
        model = self.directory / 'looks.bbintent'
        intent.write_intent(model, self.intent(False))
        printed = io.StringIO()
        with redirect_stdout(printed):
            intent.main(['sights', '--model', str(model), '--output', str(output), '--maps', str(self.directory),
                         '--people', str(self.directory), '--bots', str(self.directory), '--steps', '20', *options])
        return printed.getvalue()

    def test_walls_tell_a_map_from_another_version_of_it(self):
        other = self.directory / 'other.bsp'
        other.write_bytes(other_version())
        for bsp, here, there in ((self.map, 1.0, 0.7), (other, 1.0, 0.7)):
            self.write_people(1, bsp)
            # A copy, as Windows writes no file anew that is still mapped.
            samples = np.array(trainer.TrainingFile(self.directory / '0.bbtrain').samples)
            for asked in (self.map, other):
                share = sights.walls_there(samples, sights.read_frame(asked), sights.angles.Sight(asked, glass=True))
                if asked == bsp:
                    self.assertEqual(share, here)
                else:
                    self.assertLess(share, there)

    def test_glass_stops_rays_but_not_views(self):
        self.map.write_bytes(bsp_bytes(brushes=(('func_wall', -100, -600, 0, 2),)))
        self.write_people(1, self.map)
        samples = trainer.TrainingFile(self.directory / '0.bbtrain').samples
        self.assertLess(samples['features'][:, sights.EYE_RAYS:sights.EYE_RAYS + sights.RAY_COUNT].min(), 0.2)
        frame = sights.read_frame(self.map)
        self.assertEqual(sights.walls_there(samples, frame, sights.angles.Sight(self.map, glass=True)), 1.0)
        self.assertLess(sights.walls_there(samples, frame, sights.angles.Sight(self.map)), sights.SAME_WALLS)
        _, why = intent.version_of((self.directory / '0.bbtrain', {'room': self.map}, None))
        self.assertIsNone(why)

    def test_only_recordings_of_the_given_version_are_learned_from(self):
        room, other = self.directory / 'room.bsp', self.directory / 'versions' / 'room.bsp'
        self.map.rename(room)
        other.parent.mkdir()
        other.write_bytes(other_version())
        # Two people and a game on the map given; on its other version, where enemies come from elsewhere, one person
        # and a game that nothing but the walls tells; one of whom a table knows better, one it knows to be right though
        # its walls are not, and one on a map that is not in the folder.
        self.write_people(2, room)
        write_game(self.directory / 's0-room-0.bbroll', self.directory / '0.bbtrain')
        self.write_people(1, other, enemy=-118.0, first=2)
        write_game(self.directory / 's1-room-0.bbroll', self.directory / '2.bbtrain')
        self.write_people(1, room, enemy=-118.0, first=3)
        self.write_people(1, other, first=4)
        self.write_people(1, room, enemy=-118.0, first=5, name='attic')
        right, wrong = (sights.angles.Sight(path).crc for path in (room, other))
        self.assertNotEqual(right, wrong)
        table = self.directory / 'split.tsv'
        table.write_text(f'sha1\tmap\tcrc\n3\troom\t{wrong:08x}\n4\troom\t{right:08x}\n')
        output = self.directory / 'sighted.bbintent'
        said = self.learn(output, '--checksums', str(table), '--least-sights', '1')
        self.assertIn('room: 4 of 7 recordings are of this version; left out: 1 of another checksum, 2 with walls '
                      'elsewhere', said)
        self.assertIn('1 recording left out on maps that are not in the folder', said)
        (known,) = intent.read_intent(output).watch.maps
        self.assertEqual(known.crc, right)
        self.assertEqual(known.counts[0].sum(axis=(0, 2)).tolist(), [3, 2])
        self.assertEqual(np.flatnonzero(known.counts[0].sum(axis=(0, 1))).tolist(), [sights.bin_of(40.0)])
        # Without the table the walls tell of those two as well, the other way round.
        said = self.learn(output, '--least-sights', '1')
        self.assertIn('room: 4 of 7 recordings are of this version; left out: 3 with walls elsewhere', said)
        (known,) = intent.read_intent(output).watch.maps
        self.assertEqual(np.flatnonzero(known.counts[0].sum(axis=(0, 1))).tolist(),
                         sorted([sights.bin_of(40.0), sights.bin_of(-118.0)]))
        # A replay goes by the sights of the version that a recording is of.
        replayed = io.StringIO()
        with redirect_stdout(replayed):
            intent.main(['replay', '--model', str(output), '--maps', str(self.directory), '--tracks', '4',
                         str(self.directory / '0.bbtrain'), str(self.directory / '2.bbtrain')])
        self.assertIn('1 recording left out', replayed.getvalue())
        self.assertIn('of 1 recordings', replayed.getvalue())

    def test_a_map_of_few_sights_is_left_out(self):
        self.map.rename(self.directory / 'room.bsp')
        self.write_people(3, self.directory / 'room.bsp')
        output = self.directory / 'sighted.bbintent'
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            self.learn(output, '--least-sights', '4')
        self.assertFalse(output.exists())
        self.assertIn('room: 3 first sights', self.learn(output, '--least-sights', '3'))

    def test_tables_of_checksums_are_checked(self):
        table = self.directory / 'split.tsv'
        table.write_text('sha1\tmap\tside\n0\troom\ttrain\n')
        with self.assertRaises(ValueError):
            sights.read_checksums([table])
        table.write_text('sha1\tmap\tcrc\n0\troom\t0000abcd\n1\troom\t\n')
        self.assertEqual(sights.read_checksums([table]), {'0': 0xabcd})

    def test_sights_are_learned_from_recordings_and_games(self):
        name = 'room'
        self.map.rename(self.directory / f'{name}.bsp')
        self.write_people(3, self.directory / f'{name}.bsp')
        write_game(self.directory / f's0-{name}-0.bbroll', self.directory / '0.bbtrain')
        model, output = self.directory / 'looks.bbintent', self.directory / 'sighted.bbintent'
        self.learn(output, '--recordings', '2', '--least-sights', '1', '--share', '0.75', '--patience', '2',
                   '--reach', '90', '--pull', '20')
        read = intent.read_intent(output)
        self.assertEqual(read.watch.use, (0.75, 2.0, 90.0, 5.0, 20.0, 64))
        (known,) = read.watch.maps
        self.assertEqual(known.crc, sights.angles.Sight(self.directory / f'{name}.bsp').crc)
        # Three people and two bots saw one enemy each, all in one direction from one cell.
        self.assertEqual([len(cells) for cells in known.cells], [1, 0])
        self.assertEqual(known.counts[0].sum(axis=(0, 2)).tolist(), [3, 2])
        self.assertEqual(np.flatnonzero(known.counts[0].sum(axis=(0, 1))).tolist(), [sights.bin_of(40.0)])
        replayed = io.StringIO()
        with redirect_stdout(replayed):
            intent.main(['replay', '--model', str(output), '--maps', str(self.directory), '--tracks', '4',
                         str(self.directory / '0.bbtrain')])
        self.assertIn('looks alone', replayed.getvalue())
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            intent.main(['replay', '--model', str(model), '--maps', str(self.directory), str(self.directory)])
        before = intent.read_intent(model)
        for weights, same in zip(before.looker.network.weights, read.looker.network.weights):
            np.testing.assert_array_equal(weights, same)
        # The chance of an enemy can be learned for a file with sights, which keeps them.
        calm = self.directory / 'calm.bbintent'
        with redirect_stdout(io.StringIO()):
            intent.main(['chance', '--model', str(output), '--output', str(calm), '--sure', '0.25', '--professionals',
                         str(self.directory)])
        after = intent.read_intent(calm)
        self.assertEqual((after.settings.sure, after.watch.use), (0.25, read.watch.use))
        np.testing.assert_array_equal(after.watch.network.weights[0], read.watch.network.weights[0])
        np.testing.assert_array_equal(after.watch.maps[0].counts[0], known.counts[0])


if __name__ == '__main__':
    unittest.main()
