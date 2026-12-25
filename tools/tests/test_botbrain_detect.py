"""Check the detector that tells bots from people, on made-up play records."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import math
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_detect as detect

np = detect.np
# As play_record.h has it, not as the tool does.
COLUMNS = ('time entity episode x y z velForward velLeft velUp speed onGround ducking pitch yawRate pitchRate forward '
           'side walk buttons enemyVisible enemyInView enemyYaw enemyPitch enemyFineYaw enemyFinePitch enemyDistance '
           'wallNearest').split()
SPACING = 0.043
WINDOW = 64
STRIDE = 8
# Enough for the made-up differences.
STEPS = 200


def play_rows(count):
    return np.zeros(count, [(name, '<f4') for name in COLUMNS])


def play_bytes(rows, map_name=b'de_test', version=1, columns=len(COLUMNS)):
    """A .bbplay file as the library writes it."""
    header = bytearray(128)
    struct.pack_into('<8s3If', header, 0, b'BBPLAY\0\0', version, 128, columns, SPACING)
    header[24:24 + len(map_name)] = map_name
    return bytes(header) + rows.tobytes()


def wander(rng, runs, length, keep):
    """Random walks around 0 with a spread of 1, one a run, that forget 1 - keep at each row."""
    noise = rng.standard_normal((runs, length))
    values = np.empty((runs, length))
    values[:, 0] = noise[:, 0]
    for index in range(1, length):
        values[:, index] = keep * values[:, index - 1] + math.sqrt(1.0 - keep * keep) * noise[:, index]
    return values


def play(rng, players=1, lives=10, length=300, turn=1.0, first_time=100.0):
    """What so many players did in so many lives each, in the order a server writes it."""
    runs = players * lives
    rows = play_rows((runs, length))
    row_index = np.arange(length)
    life = np.tile(np.arange(lives), players)
    rows['entity'] = np.repeat(np.arange(1, players + 1), lives)[:, None]
    rows['episode'] = life[:, None]
    rows['time'] = first_time + life[:, None] * (length * SPACING + 5.0) + row_index * SPACING
    rows['velForward'] = 150.0 * wander(rng, runs, length, 0.8)
    rows['velLeft'] = 100.0 * wander(rng, runs, length, 0.8)
    rows['speed'] = np.hypot(rows['velForward'], rows['velLeft'])
    rows['forward'] = np.sign(np.round(rows['velForward'] / 150.0))
    rows['side'] = -np.sign(np.round(rows['velLeft'] / 100.0))
    rows['onGround'] = wander(rng, runs, length, 0.9) < 1.5
    rows['pitch'] = 10.0 * wander(rng, runs, length, 0.9)
    # As often to one side as to the other.
    for name, rate in (('yawRate', 60.0), ('pitchRate', 20.0)):
        side = np.sign(wander(rng, runs, length, 0.9))
        rows[name] = side * turn * rate * np.exp(0.5 * wander(rng, runs, length, 0.7))
    rows['buttons'] = wander(rng, runs, length, 0.7) > 1.5
    rows['wallNearest'] = np.abs(wander(rng, runs, length, 0.9))
    rows = rows.reshape(-1)
    return rows[np.argsort(rows['time'], kind='stable')]


def make_people(rng, files=6):
    return detect.People([play(rng) for _ in range(files)], [play(rng) for _ in range(files)])


@unittest.skipIf(np is None, 'numpy is not installed')
class PlayFileTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def write(self, name, data):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def test_reads_every_column(self):
        rows = play_rows(3)
        for index, name in enumerate(COLUMNS):
            rows[name] = index + np.arange(3) * 100.0
        map_name, read = detect.read_play(self.write('a.bbplay', play_bytes(rows)))
        self.assertEqual(map_name, 'de_test')
        self.assertEqual(len(read), 3)
        for name in COLUMNS:
            self.assertEqual(read[name].tolist(), rows[name].tolist())

    def test_map_names_are_lower_case(self):
        # Some servers spell them otherwise.
        map_name, _ = detect.read_play(self.write('a.bbplay', play_bytes(play_rows(1), b'DE_Test')))
        self.assertEqual(map_name, 'de_test')

    def test_truncated_file_gives_whole_rows(self):
        rows = play(np.random.default_rng(1), lives=1, length=5)
        data = play_bytes(rows)
        for spare in (1, 4, 107):
            _, read = detect.read_play(self.write('cut.bbplay', data[:-108 + spare]))
            self.assertEqual(read.tobytes(), rows[:4].tobytes())
        _, read = detect.read_play(self.write('empty.bbplay', data[:128]))
        self.assertEqual(len(read), 0)

    def test_refuses_other_files_by_name(self):
        rows = play_rows(2)
        damaged = play_rows(2)
        damaged['yawRate'][1] = np.nan
        wrong = {
            'version.bbplay': play_bytes(rows, version=2),
            'columns.bbplay': play_bytes(rows, columns=28),
            'other.bbplay': b'BBTRAIN\0' + play_bytes(rows)[8:],
            'short.bbplay': play_bytes(rows)[:100],
            'damaged.bbplay': play_bytes(damaged),
        }
        for name, data in wrong.items():
            with self.assertRaisesRegex(ValueError, name.replace('.', r'\.')):
                detect.read_play(self.write(name, data))


@unittest.skipIf(np is None, 'numpy is not installed')
class WindowTest(unittest.TestCase):
    def test_windows_span_no_break(self):
        # Two players whose rows alternate, a second life, and a gap in one.
        rows = play(np.random.default_rng(1), players=2, lives=2, length=200)
        late = (rows['entity'] == 2) & (rows['episode'] == 1)
        rows['time'][late & (np.cumsum(late) > 100)] += 0.07
        rows['velUp'] = np.arange(len(rows))
        cut = detect.windows(rows, ['entity', 'episode', 'time', 'velUp'])
        whole = (200 - WINDOW) // STRIDE + 1
        half = (100 - WINDOW) // STRIDE + 1
        self.assertEqual(cut.shape, (3 * whole + 2 * half, WINDOW, 4))
        self.assertTrue((cut[:, :, 0] == cut[:, :1, 0]).all())
        self.assertTrue((cut[:, :, 1] == cut[:, :1, 1]).all())
        gaps = np.diff(cut[:, :, 2], axis=1)
        self.assertTrue((gaps > 0.0).all() and (gaps < 0.1).all())
        # Of one run the windows begin eight rows apart.
        first = rows['velUp'][(rows['entity'] == 1) & (rows['episode'] == 0)]
        starts = [window[0, 3] for window in cut if window[0, 0] == 1 and window[0, 1] == 0]
        self.assertEqual(starts, first[:200 - WINDOW + 1:STRIDE].tolist())

    def test_who_and_which_life_break_too(self):
        # One stretch of time: a player's life, its next one, and another player's life of the same number.
        rows = play(np.random.default_rng(1), lives=1, length=300)
        rows['entity'] = np.repeat([1, 1, 2], 100)
        rows['episode'] = np.repeat([0, 1, 1], 100)
        cut = detect.windows(rows, ['entity', 'episode'])
        self.assertEqual(len(cut), 3 * ((100 - WINDOW) // STRIDE + 1))
        self.assertTrue((cut == cut[:, :1]).all())

    def test_short_lives_give_none(self):
        rows = play(np.random.default_rng(1), lives=3, length=WINDOW - 1)
        self.assertEqual(detect.windows(rows, ['speed']).shape, (0, WINDOW, 1))

    def test_rates_are_compared_in_the_policy_bins(self):
        rows = play(np.random.default_rng(1), lives=1, length=WINDOW)
        rows['yawRate'] = 0.0
        rows['yawRate'][:8] = [1.9, -1.9, 11.0, 19.0, 21.0, -11.0, 2500.0, 9000.0]
        rates = detect.windows(rows, ['yawRate'])[0, :8, 0]
        self.assertEqual(rates[0], 0.0)
        self.assertEqual(rates[1], 0.0)
        self.assertEqual(rates[2], rates[3])
        self.assertLess(rates[3], rates[4])
        self.assertEqual(rates[5], -rates[2])
        self.assertEqual(rates[6], rates[7])

    def test_rates_come_with_their_size(self):
        rows = play(np.random.default_rng(1), lives=1, length=WINDOW)
        for name in ('yawRate', 'pitchRate'):
            signed, size = detect.windows(rows, [name])[0].T
            self.assertTrue((signed < 0.0).any() and (signed > 0.0).any())
            self.assertEqual(size.tolist(), np.abs(signed).tolist())
        self.assertEqual(detect.windows(rows, detect.GROUPS['turning']).shape[2], 5)

    def test_mirror_swaps_left_and_right(self):
        rng = np.random.default_rng(1)
        rows = play(rng, lives=1, length=WINDOW)
        for name in COLUMNS[6:]:
            if name != 'buttons':
                rows[name] = 1.0 + rng.random(WINDOW)
        rows['yawRate'] *= 100.0
        mirrored = rows.copy()
        for name in ('velLeft', 'yawRate', 'side', 'enemyYaw', 'enemyFineYaw'):
            mirrored[name] *= -1.0
        for columns in detect.GROUPS.values():
            sides = detect.mirror(columns)
            window = detect.windows(rows, columns)
            self.assertEqual((window * sides).tolist(), detect.windows(mirrored, columns).tolist())
            self.assertEqual((window * sides * sides).tolist(), window.tolist())
        # The rates' sizes are no sides.
        self.assertEqual(detect.mirror(['yawRate', 'pitchRate', 'buttons']).tolist(), [-1, 1, 1, 1] + [1] * 6)

    def test_buttons_are_told_apart(self):
        rows = play(np.random.default_rng(1), lives=1, length=WINDOW)
        rows['buttons'] = 0b100101
        self.assertEqual(detect.windows(rows, ['buttons'])[0, 0].tolist(), [1, 0, 1, 0, 0, 1])

    def test_groups(self):
        movement = {'velForward', 'velLeft', 'velUp', 'speed', 'onGround', 'ducking', 'forward', 'side', 'walk'}
        turning = {'yawRate', 'pitchRate', 'pitch'}
        self.assertEqual(set(detect.GROUPS['movement']), movement)
        self.assertEqual(set(detect.GROUPS['turning']), turning)
        # Never where or when.
        self.assertEqual(set(detect.GROUPS['everything']), set(COLUMNS[6:]))


@unittest.skipIf(np is None, 'numpy is not installed')
class ScoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        rng = np.random.default_rng(5)
        cls.people = make_people(rng)
        cls.alike = play(rng, players=10, lives=30)
        cls.restless = play(rng, players=10, lives=30, turn=2.0)

    def test_area_under_the_curve(self):
        self.assertEqual(detect.area(np.array([0.0, 1.0]), np.array([2.0, 3.0])), 1.0)
        self.assertEqual(detect.area(np.array([2.0, 3.0]), np.array([0.0, 1.0])), 0.0)
        self.assertEqual(detect.area(np.array([1.0, 3.0]), np.array([2.0])), 0.5)
        # Standing players all look the same: that tells nothing.
        self.assertEqual(detect.area(np.zeros(7), np.zeros(3)), 0.5)

    def test_same_source_scores_half(self):
        scores = detect.score_game(self.people, self.alike, steps=STEPS)
        self.assertEqual(set(scores), {'movement', 'turning', 'everything'})
        for score in scores.values():
            self.assertAlmostEqual(score, 0.5, delta=0.05)

    def test_doubled_turns_show_in_turning_only(self):
        scores = detect.score_game(self.people, self.restless, steps=STEPS)
        self.assertGreater(scores['turning'], 0.9)
        self.assertAlmostEqual(scores['movement'], 0.5, delta=0.05)
        self.assertGreater(scores['everything'], 0.6)

    def test_trains_on_mirror_images_too(self):
        # People who only turn right and bots who only turn left are each other's mirror images.
        rng = np.random.default_rng(6)

        def turning(side, **shape):
            rows = play(rng, **shape)
            rows['yawRate'] = side * np.abs(rows['yawRate'])
            return rows

        people = detect.People(*[[turning(-1.0) for _ in range(6)] for _ in detect.KINDS])
        scores = detect.score_game(people, turning(1.0, players=10, lives=30), steps=STEPS)
        self.assertAlmostEqual(scores['turning'], 0.5, delta=0.1)

    def test_repeats_exactly(self):
        first = detect.score_game(self.people, self.restless, seed=3, steps=20)
        self.assertEqual(detect.score_game(self.people, self.restless, seed=3, steps=20), first)
        self.assertNotEqual(detect.score_game(self.people, self.restless, seed=4, steps=20), first)

    def test_draws_as_many_of_each_kind(self):
        kinds = [np.zeros((1000, 2)), np.ones((10, 2))]
        drawn = detect.draw(np.random.default_rng(1), kinds, 256)
        self.assertEqual(drawn.shape, (256, 2))
        self.assertEqual(drawn[:, 0].sum(), 128)

    def split_of(self, people, rows):
        """The row numbers, kept in velUp, that train and score each side."""
        with mock.patch.object(detect, 'fit_and_score', return_value=(np.zeros(1), np.ones(1))) as fit:
            detect.score_game(people, rows)
        people_train, game_train, people_score, game_score = fit.call_args_list[0].args[:4]
        column = detect.GROUPS['movement'].index('velUp')
        numbers = lambda part: part.reshape(len(part), WINDOW, -1)[:, :, column]
        return ([numbers(part) for part in people_train], numbers(game_train),
                [numbers(part) for part in people_score], numbers(game_score))

    def test_no_row_trains_and_scores(self):
        rng = np.random.default_rng(2)
        # Kinds of different sizes; every row has a number of its own.
        files = [[play(rng, lives=lives) for _ in range(count)] for lives, count in ((6, 5), (2, 4))]
        game = play(rng, players=3, lives=3)
        numbered = 0
        owners = []
        for kind in files:
            for rows in kind:
                rows['velUp'] = numbered + np.arange(len(rows))
                numbered += len(rows)
                owners.append(numbered)
        game['velUp'] = np.arange(len(game))
        people_train, game_train, people_score, game_score = self.split_of(detect.People(*files), game)

        self.assertFalse(set(game_train.reshape(-1)) & set(game_score.reshape(-1)))
        # Each life is cut at 70 per cent of its rows.
        order = np.argsort(game, order=('entity', 'episode', 'time'), kind='stable')
        rank = np.empty(len(game), int)
        rank[order] = np.tile(np.arange(300), 9)
        kept = game['time'] >= game['time'].min() + 10.0
        whole_lives = game['episode'] > 0
        self.assertLess(rank[game_train.astype(int)][whole_lives[game_train.astype(int)]].max(), 210)
        self.assertGreaterEqual(rank[game_score.astype(int)][whole_lives[game_score.astype(int)]].min(), 210)
        self.assertTrue(kept[game_train.astype(int)].all() and kept[game_score.astype(int)].all())

        # Files alternate between the halves, within each kind.
        used = []
        for part in people_train + people_score:
            used.append(sorted(set(np.searchsorted(owners, part.reshape(-1), side='right').tolist())))
        self.assertEqual(used, [[0, 2, 4], [5, 7], [1, 3], [6, 8]])
        # As many scored windows of one kind as of the other, no window twice.
        self.assertEqual(len(people_score[0]), len(people_score[1]))
        for part in people_score:
            self.assertEqual(len(np.unique(part[:, 0])), len(part))

    def test_game_start_is_left_out(self):
        rng = np.random.default_rng(3)
        game = play(rng, players=1, lives=1, length=600, first_time=50.0)
        game['velUp'] = game['time']
        _, train, _, _ = self.split_of(self.people, game)
        self.assertGreaterEqual(train.min(), 60.0)
        self.assertLess(train.min(), 60.1)
        # A person's recording is used from its start.
        people = detect.People([game, game], [game, game])
        train, _, _, _ = self.split_of(people, play(rng, lives=3))
        self.assertEqual(train[0].min(), np.float32(50.0))

    def test_refuses_what_it_cannot_compare(self):
        rng = np.random.default_rng(3)
        short = play(rng, lives=3, length=50)
        with self.assertRaisesRegex(ValueError, 'public'):
            detect.score_game(detect.People([play(rng), play(rng)], []), self.alike, steps=1)
        with self.assertRaisesRegex(ValueError, 'pro'):
            detect.score_game(detect.People([play(rng), short], [play(rng), play(rng)]), self.alike, steps=1)
        with self.assertRaisesRegex(ValueError, 'game'):
            detect.score_game(self.people, short, steps=1)


@unittest.skipIf(np is None, 'numpy is not installed')
class ScoreGamesTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        rng = np.random.default_rng(1)
        self.document = {'version': 1, 'digest': '0' * 64, 'maps': {}}
        for map_name in ('de_test', 'de_other'):
            entries = self.document['maps'][map_name] = {'pro': [], 'public': []}
            for kind, index in (('pro', 0), ('pro', 1), ('public', 0), ('public', 1)):
                name = f'{map_name}-{kind}{index}.bbplay'
                (self.folder / name).write_bytes(play_bytes(play(rng), map_name.encode()))
                entries[kind].append({'sha1': f'{index}' * 40, 'bbplay': name, 'source': 'made up'})
        self.people = self.folder / 'people.json'
        self.people.write_text(json.dumps(self.document))
        self.games = []
        for name, map_name in (('a', b'de_test'), ('b', b'de_other'), ('c', b'DE_TEST'), ('d', b'de_other')):
            path = self.folder / f'{name}.bbplay'
            path.write_bytes(play_bytes(play(rng), map_name))
            self.games.append(path)

    def run_tool(self, *arguments):
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors):
            status = detect.main([str(argument) for argument in arguments])
        return status, output.getvalue(), errors.getvalue()

    def test_mean_and_error_per_map_and_overall(self):
        values = iter([0.6, 0.8, 0.7, 0.9])

        def score(people, rows, seed=0):
            value = next(values)
            return {'movement': value, 'turning': 0.5, 'everything': value}

        with mock.patch.object(detect, 'score_game', side_effect=score):
            result = detect.score_games(detect.read_people(self.people), self.games)
        self.assertEqual([game['map'] for game in result['games']], ['de_test', 'de_other', 'de_test', 'de_other'])
        self.assertEqual([game['movement'] for game in result['games']], [0.6, 0.8, 0.7, 0.9])
        # Two games 0.1 apart: a deviation of 0.0707, so an error of 0.05.
        self.assertAlmostEqual(result['maps']['de_test']['movement']['mean'], 0.65)
        self.assertAlmostEqual(result['maps']['de_test']['movement']['error'], 0.1)
        self.assertAlmostEqual(result['maps']['de_other']['movement']['mean'], 0.85)
        self.assertEqual(result['maps']['de_test']['turning'], {'mean': 0.5, 'error': 0.0})
        # Every map counts alike, and how maps differ is no error.
        self.assertAlmostEqual(result['overall']['movement']['mean'], 0.75)
        self.assertAlmostEqual(result['overall']['movement']['error'], 0.1 / math.sqrt(2.0))

    def test_one_game_has_no_error(self):
        scores = {'movement': 0.6, 'turning': 0.5, 'everything': 0.7}
        with mock.patch.object(detect, 'score_game', return_value=scores):
            result = detect.score_games(detect.read_people(self.people), self.games[:1])
        self.assertEqual(result['maps']['de_test']['movement'], {'mean': 0.6, 'error': None})
        self.assertEqual(result['overall']['movement'], {'mean': 0.6, 'error': None})

    def test_command(self):
        output = self.folder / 'out.json'
        with mock.patch.object(detect, 'STEPS', 5):
            status, text, errors = self.run_tool('--people', self.people, '--json', output, *self.games[:2])
        self.assertEqual((status, errors), (0, ''))
        written = json.loads(output.read_text())
        self.assertEqual(written['people'], self.document['digest'])
        self.assertEqual(set(written['maps']), {'de_test', 'de_other'})
        self.assertEqual([game['play'] for game in written['games']], [str(path) for path in self.games[:2]])
        for name in ('movement', 'turning', 'everything', 'de_test', 'de_other'):
            self.assertIn(name, text)
        self.assertIn(f'{written["overall"]["movement"]["mean"]:.3f}', text)

    def test_command_names_what_is_wrong(self):
        status, _, errors = self.run_tool('--people', self.people, self.folder / 'missing.bbplay')
        self.assertEqual(status, 1)
        self.assertIn('missing.bbplay', errors)

        elsewhere = self.folder / 'e.bbplay'
        elsewhere.write_bytes(play_bytes(play_rows(1), b'de_elsewhere'))
        status, _, errors = self.run_tool('--people', self.people, elsewhere)
        self.assertEqual(status, 1)
        self.assertIn('de_elsewhere', errors)

        # A recording of another map must not stand in for this one's people.
        (self.folder / 'de_test-pro1.bbplay').write_bytes(play_bytes(play(np.random.default_rng(1)), b'de_elsewhere'))
        status, _, errors = self.run_tool('--people', self.people, self.games[0])
        self.assertEqual(status, 1)
        self.assertIn('de_test-pro1.bbplay', errors)

        self.document['version'] = 2
        self.people.write_text(json.dumps(self.document))
        status, _, errors = self.run_tool('--people', self.people, self.games[0])
        self.assertEqual(status, 1)
        self.assertIn('people.json', errors)


if __name__ == '__main__':
    unittest.main()
