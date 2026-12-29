"""Check the detector that tells bots from people, on made-up play records."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
import math
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_detect as detect

np = detect.np
PLAY_RECORD_HEADER = Path(__file__).resolve().parents[2] / 'src' / 'botbrain' / 'play_record.h'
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


def with_weapons(rows, weapons):
    """The rows with the column that the library writes since version 2."""
    named = np.zeros(len(rows), rows.dtype.descr + [('weapon', '<f4')])
    for name in rows.dtype.names:
        named[name] = rows[name]
    named['weapon'] = weapons
    return named


def play_bytes(rows, map_name=b'de_test', version=None, header_bytes=128, columns=None, spacing=SPACING):
    """A .bbplay file as the library writes it, or with rows that name no weapon as it did in version 1."""
    header = bytearray(128)
    columns = len(rows.dtype) if columns is None else columns
    version = {len(COLUMNS): 1, len(COLUMNS) + 1: 2}.get(len(rows.dtype)) if version is None else version
    struct.pack_into('<8s3If', header, 0, b'BBPLAY\0\0', version, header_bytes, columns, spacing)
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


def run_tool(*arguments):
    output, errors = io.StringIO(), io.StringIO()
    with redirect_stdout(output), redirect_stderr(errors):
        status = detect.main([str(argument) for argument in arguments])
    return status, output.getvalue(), errors.getvalue()


class PlayColumnsTest(unittest.TestCase):
    def test_columns_are_the_fields_of_the_header(self):
        """In their order: a file names no columns, so two that change places would be read as each other."""
        header = PLAY_RECORD_HEADER.read_text(encoding='utf-8')
        body = re.search(r'^struct PlayRow \{\n(.*?)^\};', header, re.M | re.S)[1]
        declarations = [each.strip() for each in re.sub('//.*', '', body).split(';')]
        self.assertEqual(declarations.pop(), '')
        fields = []
        for declaration in declarations:
            self.assertRegex(declaration, r'^float \w+ = 0\.0f$')
            fields.append(declaration.split()[1])
        self.assertEqual(fields, detect.PLAY_COLUMNS + [detect.WEAPON_COLUMN])
        version = re.search(r'PlayFileVersion = (\d+);', header)[1]
        self.assertEqual(int(version), detect.PLAY_VERSION)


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

    def test_names_the_weapon_only_when_asked(self):
        """A file of version 2 reads like one of version 1, so that what is counted from both is alike."""
        rows = play(np.random.default_rng(2), lives=1, length=6)
        held = [28.0, 28.0, 29.0, 25.0, 0.0, 6.0]
        old, new = self.write('old.bbplay', play_bytes(rows)), self.write('new.bbplay',
                                                                          play_bytes(with_weapons(rows, held)))
        for path in (old, new):
            _, read = detect.read_play(path)
            self.assertEqual(read.dtype.names, tuple(detect.PLAY_COLUMNS))
            self.assertEqual(read.tobytes(), rows.tobytes())
        for path, weapons in ((old, [detect.UNKNOWN_WEAPON] * 6), (new, held)):
            _, read = detect.read_play(path, weapons=True)
            self.assertEqual(read['weapon'].tolist(), weapons)
            self.assertEqual(read[detect.PLAY_COLUMNS].tolist(), rows.tolist())

    def test_no_score_is_told_the_weapon(self):
        for columns in detect.GROUPS.values():
            self.assertNotIn(detect.WEAPON_COLUMN, columns)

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
        data = play_bytes(with_weapons(rows, 28.0))
        for spare in (1, 4, 111):
            _, read = detect.read_play(self.write('cut.bbplay', data[:-112 + spare]))
            self.assertEqual(read.tobytes(), rows[:4].tobytes())
        _, read = detect.read_play(self.write('empty.bbplay', data[:128]))
        self.assertEqual(len(read), 0)

    def test_refuses_other_files_by_name(self):
        rows = play_rows(2)
        damaged = play_rows(2)
        damaged['yawRate'][1] = np.nan
        wrong = {
            'other.bbplay': b'BBTRAIN\0' + play_bytes(rows)[8:],
            'short.bbplay': play_bytes(rows)[:100],
            'damaged.bbplay': play_bytes(damaged),
        }
        for name, data in wrong.items():
            with self.assertRaisesRegex(ValueError, name.replace('.', r'\.')):
                detect.read_play(self.write(name, data))

    def test_names_what_differs_from_this_version(self):
        rows = play_rows(2)
        for field, differs in {'version 3': {'version': 3}, 'header bytes 256': {'header_bytes': 256},
                               'columns 26': {'columns': 26}, 'spacing 0.05': {'spacing': 0.05}}.items():
            with self.assertRaisesRegex(ValueError, r'a\.bbplay: .*' + field.replace('.', r'\.')) as caught:
                detect.read_play(self.write('a.bbplay', play_bytes(rows, **differs)))
            for other in ('version', 'header bytes', 'columns', 'spacing'):
                self.assertEqual(other in str(caught.exception), field.startswith(other))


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
            for index, kind in enumerate(('pro', 'pro', 'public', 'public')):
                name = f'{map_name}-{kind}{index}.bbplay'
                (self.folder / name).write_bytes(play_bytes(play(rng), map_name.encode()))
                sha1 = hashlib.sha1(name.encode()).hexdigest()
                entries[kind].append({'sha1': sha1, 'bbplay': name, 'source': 'made up'})
        self.people = self.folder / 'people.json'
        self.people.write_text(json.dumps(self.document))
        self.games = []
        for name, map_name in (('a', b'de_test'), ('b', b'de_other'), ('c', b'DE_TEST'), ('d', b'de_other')):
            path = self.folder / f'{name}.bbplay'
            path.write_bytes(play_bytes(play(rng), map_name))
            self.games.append(path)

    def test_mean_and_error_per_map_and_overall(self):
        values = [0.6, 0.8, 0.7, 0.9]

        def score(people, rows, seed):
            # Every game has a seed of its own, by its place in the list.
            value = values[seed]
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

    def add_watched(self):
        entries = [{'sha1': f'{number:040x}', 'bbsnap': f'watched/{number}.bbsnap', 'source': 'made up'}
                   for number in range(3)]
        self.document['maps']['de_test']['watched'] = entries
        self.people.write_text(json.dumps(self.document))
        return entries

    def test_a_map_may_have_spectators_recordings(self):
        before = detect.read_people(self.people)
        self.assertEqual([set(kinds) for kinds in before['maps'].values()], [{'pro', 'public'}] * 2)
        self.add_watched()
        people = detect.read_people(self.people)
        self.assertEqual(people['maps']['de_test'].pop('watched'),
                         [self.folder / 'watched' / f'{number}.bbsnap' for number in range(3)])
        self.assertEqual(people, before)

    def test_spectators_recordings_change_no_score(self):
        with mock.patch.object(detect, 'STEPS', 5):
            before = detect.score_games(detect.read_people(self.people), self.games[:1])
            self.add_watched()
            self.assertEqual(detect.score_games(detect.read_people(self.people), self.games[:1]), before)

    def test_refuses_a_spectators_recording_given_twice(self):
        first = self.document['maps']['de_test']['pro'][0]
        for repeat in ({'sha1': first['sha1']}, {'sha1': f'{1:040x}'}, {'bbsnap': 'watched/1.bbsnap'}):
            self.add_watched()[0].update(repeat)
            self.people.write_text(json.dumps(self.document))
            with self.assertRaisesRegex(ValueError, 'twice'):
                detect.read_people(self.people)

    def test_one_game_has_no_error(self):
        scores = {'movement': 0.6, 'turning': 0.5, 'everything': 0.7}
        with mock.patch.object(detect, 'score_game', return_value=scores):
            result = detect.score_games(detect.read_people(self.people), self.games[:1])
        self.assertEqual(result['maps']['de_test']['movement'], {'mean': 0.6, 'error': None})
        self.assertEqual(result['overall']['movement'], {'mean': 0.6, 'error': None})

    def test_a_bad_game_or_map_costs_no_other_score(self):
        short, elsewhere = self.folder / 'short.bbplay', self.folder / 'elsewhere.bbplay'
        short.write_bytes(play_bytes(play(np.random.default_rng(2), lives=3, length=50), b'de_test'))
        elsewhere.write_bytes(play_bytes(play(np.random.default_rng(2)), b'de_elsewhere'))
        cut = self.folder / 'cut.bbplay'
        cut.write_bytes(b'BBPLAY')
        output = self.folder / 'out.json'
        with mock.patch.object(detect, 'STEPS', 5):
            status, text, errors = run_tool('--people', self.people, '--json', output, short, self.games[0], elsewhere,
                                            cut, self.folder / 'missing.bbplay', self.games[1])
        self.assertEqual(status, 0)
        written = json.loads(output.read_text())
        self.assertEqual([game['play'] for game in written['games']], [str(self.games[0]), str(self.games[1])])
        self.assertEqual([left['play'] for left in written['left_out']],
                         [str(short), str(elsewhere), str(cut), str(self.folder / 'missing.bbplay')])
        for name, why in (('short', 'too short'), ('elsewhere', 'no people'), ('cut', 'not a play record'),
                          ('missing', 'No such file')):
            self.assertRegex(errors, f'{name}.bbplay.*left out.*{why}')
            self.assertNotIn(f'{name}.bbplay', text)

    def test_checks_every_game_before_scoring_one(self):
        lines = []
        short = self.folder / 'short.bbplay'
        short.write_bytes(play_bytes(play(np.random.default_rng(2), lives=3, length=50), b'de_test'))
        with mock.patch.object(detect, 'score_game', side_effect=lambda *_, **__: lines.append('scored') or
                               {'movement': 0.5, 'turning': 0.5, 'everything': 0.5}):
            detect.score_games(detect.read_people(self.people), [self.games[0], short],
                               log=lines.append, warn=lines.append)
        self.assertIn('left out', lines[0])
        self.assertEqual(lines[1], 'scored')

    def test_command(self):
        output = self.folder / 'out.json'
        with mock.patch.object(detect, 'STEPS', 5):
            status, text, errors = run_tool('--people', self.people, '--json', output, *self.games[:2])
        self.assertEqual((status, errors), (0, ''))
        written = json.loads(output.read_text())
        self.assertEqual(written['people'], self.document['digest'])
        self.assertEqual(written['left_out'], [])
        self.assertEqual(set(written['maps']), {'de_test', 'de_other'})
        self.assertEqual([game['play'] for game in written['games']], [str(path) for path in self.games[:2]])
        for name in ('movement', 'turning', 'everything', 'de_test', 'de_other'):
            self.assertIn(name, text)
        self.assertIn(f'{written["overall"]["movement"]["mean"]:.3f}', text)

    def test_command_names_what_is_wrong(self):
        status, _, errors = run_tool('--people', self.people, self.folder / 'missing.bbplay')
        self.assertEqual(status, 1)
        self.assertIn('missing.bbplay', errors)

        elsewhere = self.folder / 'e.bbplay'
        elsewhere.write_bytes(play_bytes(play_rows(1), b'de_elsewhere'))
        status, _, errors = run_tool('--people', self.people, elsewhere)
        self.assertEqual(status, 1)
        self.assertIn('de_elsewhere', errors)

        # A recording of another map must not stand in for this one's people.
        (self.folder / 'de_test-pro1.bbplay').write_bytes(play_bytes(play(np.random.default_rng(1)), b'de_elsewhere'))
        status, _, errors = run_tool('--people', self.people, self.games[0])
        self.assertEqual(status, 1)
        self.assertIn('de_test-pro1.bbplay', errors)

        # The same recording twice, by its SHA-1 and by its file.
        test, other = self.document['maps']['de_test'], self.document['maps']['de_other']
        first = test['pro'][0]
        for entries, repeat in ((test['pro'], dict(first, bbplay='copy.bbplay')),
                                (test['public'], dict(first, bbplay='copy.bbplay', sha1=first['sha1'].upper())),
                                (test['public'], dict(first, bbplay='./' + first['bbplay'], sha1='f' * 40)),
                                (other['public'], dict(first, bbplay='copy.bbplay'))):
            entries.append(repeat)
            self.people.write_text(json.dumps(self.document))
            status, _, errors = run_tool('--people', self.people, self.games[0])
            self.assertEqual(status, 1)
            self.assertIn('twice', errors)
            entries.pop()

        self.document['version'] = 2
        self.people.write_text(json.dumps(self.document))
        status, _, errors = run_tool('--people', self.people, self.games[0])
        self.assertEqual(status, 1)
        self.assertIn('people.json', errors)


@unittest.skipIf(np is None, 'numpy is not installed')
class PeopleTest(unittest.TestCase):
    """The list of people, made from folders of play records named by the recordings' SHA-1."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.list = self.folder / 'lists' / 'people.json'
        for name in ('pro', 'public', 'used', 'lists'):
            (self.folder / name).mkdir()
        (self.folder / 'used' / (self.sha1(99) + '.bbtrain')).touch()
        for number in range(3):
            self.add('pro', number, 100 * (number + 1))
            self.add('public', 10 + number, 100 * (number + 1))

    @staticmethod
    def sha1(number):
        return f'{number:040x}'

    def path(self, kind, number):
        return self.folder / kind / f'{self.sha1(number)}.bbplay'

    def add(self, kind, number, rows, map_name=b'de_test'):
        self.path(kind, number).write_bytes(play_bytes(play_rows(rows), map_name))
        with (self.folder / kind / 'sources.tsv').open('a', encoding='utf-8') as sources:
            sources.write(f'{self.sha1(number)}\tevent {number}\n')

    def remove(self, kind, number):
        self.path(kind, number).unlink()
        sources = self.folder / kind / 'sources.tsv'
        lines = sources.read_text(encoding='utf-8').splitlines(keepends=True)
        sources.write_text(''.join(line for line in lines if not line.startswith(self.sha1(number))), encoding='utf-8')

    def make(self, *used):
        return run_tool('people', '--pro', self.folder / 'pro', '--public', self.folder / 'public',
                        '--used', self.folder / 'used', *used, '--out', self.list)

    def numbers(self, kind, map_name='de_test'):
        return [int(entry['sha1'], 16) for entry in json.loads(self.list.read_text())['maps'][map_name][kind]]

    def test_lists_every_recording(self):
        self.add('pro', 3, 50, b'DE_Other')
        self.add('pro', 4, 60, b'de_other')
        self.add('public', 13, 50, b'de_other')
        self.add('public', 14, 60, b'de_other')
        status, text, errors = self.make()
        self.assertEqual((status, errors), (0, ''))
        self.assertIn('de_other', text)
        document = json.loads(self.list.read_text())
        self.assertEqual(document['version'], 1)
        self.assertRegex(document['digest'], '^[0-9a-f]{64}$')
        self.assertEqual(set(document['maps']), {'de_test', 'de_other'})
        self.assertEqual(document['maps']['de_test']['pro'][0],
                         {'sha1': self.sha1(2), 'bbplay': f'../pro/{self.sha1(2)}.bbplay', 'source': 'event 2'})
        # The detector reads what the command wrote.
        people = detect.load_people(detect.read_people(self.list), 'de_test')
        self.assertEqual([len(rows) for rows in people.kinds['public']], [300, 200, 100])

    def test_longest_first(self):
        # So that the halves, every other recording, hold about as much.
        self.add('pro', 5, 250)
        self.assertEqual(self.make()[0], 0)
        self.assertEqual(self.numbers('pro'), [2, 5, 1, 0])

    def test_refuses_what_a_policy_was_trained_on(self):
        more = self.folder / 'more'
        more.mkdir()
        (self.folder / 'used' / (self.sha1(1) + '.bbtrain')).touch()
        (more / (self.sha1(12) + '.bbtrain')).touch()
        status, text, _ = self.make(more)
        self.assertEqual(status, 0)
        self.assertEqual(self.numbers('pro'), [2, 0])
        self.assertEqual(self.numbers('public'), [11, 10])
        self.assertIn(self.sha1(1), text)
        self.assertIn(self.sha1(12), text)

    def test_a_folder_that_names_no_recording_is_a_mistake(self):
        empty = self.folder / 'empty'
        empty.mkdir()
        (empty / 'index.tsv').touch()
        for wrong in (empty, self.folder / 'missing'):
            status, _, errors = self.make(wrong)
            self.assertEqual(status, 1)
            self.assertIn(wrong.name, errors)
            self.assertFalse(self.list.exists())

    def test_fails_without_both_kinds(self):
        self.add('pro', 3, 50, b'de_other')
        self.add('pro', 4, 60, b'de_other')
        self.add('public', 13, 50, b'de_third')
        self.add('public', 14, 60, b'de_third')
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('de_other: 0 recordings of public players', errors)
        self.assertIn('de_third: 0 recordings of pro players', errors)
        self.assertNotIn('de_test', errors)
        self.assertFalse(self.list.exists())

    def test_fails_without_one_for_each_half(self):
        for number in (11, 12):
            (self.folder / 'used' / (self.sha1(number) + '.bbtrain')).touch()
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('de_test: 1 recordings of public players', errors)
        self.assertFalse(self.list.exists())

    def digest(self):
        self.assertEqual(self.make()[0], 0)
        return json.loads(self.list.read_text())['digest']

    def test_digest_tells_sets_apart(self):
        first = self.digest()
        self.assertEqual(self.digest(), first)
        data = bytearray(self.path('public', 11).read_bytes())
        data[128] ^= 1
        self.path('public', 11).write_bytes(data)
        changed = self.digest()
        self.assertNotEqual(changed, first)
        self.remove('public', 11)
        self.assertNotIn(self.digest(), (first, changed))

    def test_digest_tells_kinds_apart(self):
        # The same files in the same order, but one of them is now a professional's.
        for kind, number, rows in (('pro', 3, 90), ('pro', 4, 80), ('public', 13, 70), ('public', 14, 60),
                                   ('public', 15, 50)):
            self.add(kind, number, rows, b'de_other')
        first = self.digest()
        self.remove('public', 13)
        self.add('pro', 13, 70, b'de_other')
        self.assertNotEqual(self.digest(), first)

    def test_fails_when_every_recording_of_a_map_was_trained_on(self):
        for kind, first in (('pro', 3), ('public', 13)):
            for number in (first, first + 1):
                self.add(kind, number, 50, b'de_other')
                (self.folder / 'used' / (self.sha1(number) + '.bbtrain')).touch()
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('de_other: 0 recordings of pro players', errors)
        self.assertIn('de_other: 0 recordings of public players', errors)
        self.assertFalse(self.list.exists())

    def test_a_source_without_its_play_record_is_a_mistake(self):
        self.path('public', 11).unlink()
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn(f'sources.tsv:2: no {self.sha1(11)}.bbplay', errors)
        self.assertFalse(self.list.exists())

    def test_a_source_line_without_a_tab_is_a_mistake(self):
        with (self.folder / 'pro' / 'sources.tsv').open('a', encoding='utf-8') as sources:
            sources.write(f'{self.sha1(4)} event 4\n')
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('sources.tsv:4: ', errors)
        self.assertIn('tab', errors)
        self.assertFalse(self.list.exists())

    def test_refuses_a_recording_given_twice(self):
        self.add('public', 2, 300)
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn(self.sha1(2), errors)
        self.assertIn('twice', errors)
        self.assertFalse(self.list.exists())

    def test_refuses_a_file_given_twice(self):
        self.add('public', 20, 300)
        self.path('public', 20).unlink()
        try:
            self.path('public', 20).symlink_to(self.path('pro', 2))
        except OSError:
            self.skipTest('no right to make symbolic links')
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('twice', errors)
        self.assertFalse(self.list.exists())

    def test_needs_a_name_and_a_source(self):
        unnamed = self.folder / 'pro' / 'someone.bbplay'
        unnamed.write_bytes(play_bytes(play_rows(100)))
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn('someone.bbplay: not named by', errors)
        unnamed.rename(self.path('pro', 7))
        status, _, errors = self.make()
        self.assertEqual(status, 1)
        self.assertIn(self.sha1(7), errors)
        self.assertIn('sources.tsv', errors)
        self.assertFalse(self.list.exists())


if __name__ == '__main__':
    unittest.main()
