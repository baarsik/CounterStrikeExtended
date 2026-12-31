"""A whole made-up blind test, from recordings over pairs, clips and the page to the report, and its parts.

The recordings are made up as rows, so neither the reader nor the game is needed; what films is checked by dry runs."""
import collections
import json
import os
from pathlib import Path
import random
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))

try:
    import numpy as np

    from botbrain_blind import (analyze, check, film, measures, moments, pairing, pick, programs, record, rows,
                                settings)
except ModuleNotFoundError as missing:
    if missing.name != 'numpy':
        raise
    raise unittest.SkipTest('numpy is not installed')

from blind_fixture import answer, served, write_clips  # noqa: E402
from botbrain_blind import mp4  # noqa: E402

RATE = 10                   # updates a second of the made-up recordings
ROUNDS, ROUND_SECONDS, BREAK_SECONDS = 6, 76.0, 8.0
PLAYERS = 10
AK47, FIVE_MINUTES = 28, 300
RECORDINGS = 5
SEED = 3
SETTINGS = {
    'server': 'server', 'measures': ['view_twitch_bursts'],
    'sources': [{'name': 'oldbots', 'kind': 'bot'}, {'name': 'newbots', 'kind': 'bot'},
                {'name': 'people', 'kind': 'person', 'recordings': ['recordings']}],
    'games': {'count': RECORDINGS},
}


def recording(number, first_person):
    """Rows and marks of five against five who run to and fro. In every round some meet enemies and others nobody."""
    draw = np.random.default_rng(number)
    times = np.arange(0, ROUNDS * (ROUND_SECONDS + BREAK_SECONDS), 1 / RATE)
    made = np.zeros((len(times), PLAYERS), rows.ROW)
    made['server'] = made['demo'] = times[:, None]
    made['message'] = np.arange(len(times))[:, None]
    slots = np.arange(PLAYERS)
    made['entity'], made['person'], made['team'] = slots + 1, slots + first_person, slots % 2 + 1
    made['alive'], made['weapon'], made['hidden'], made['mate'] = 1, AK47, 999.0, 400.0
    # 200 units a second along a line of 1000 units, the view swaying about the way.
    way = (times[:, None] * 200 + draw.uniform(0, 2000, PLAYERS)) % 2000
    made['x'], made['y'] = np.where(way < 1000, way, 2000 - way), slots * 100
    made['yaw'] = 40 * np.sin(times[:, None] * draw.uniform(0.3, 1.0, PLAYERS))
    at = times % (ROUND_SECONDS + BREAK_SECONDS)
    in_round = (times // (ROUND_SECONDS + BREAK_SECONDS)).astype(int)
    fights = draw.random((ROUNDS, PLAYERS)) < 0.5
    seen = fights[in_round] & ((at > 8) & (at < ROUND_SECONDS - 5))[:, None]
    made['inView'] = made['reached'] = seen
    made['enemyYaw'][seen], made['enemyDistance'][seen] = 5.0, 600.0
    made['shots'] = seen & (np.arange(len(times)) % 40 == 0)[:, None]
    begins = np.arange(ROUNDS) * (ROUND_SECONDS + BREAK_SECONDS) + 1.0
    marks = np.zeros(2 * ROUNDS, rows.MARK)
    marks['server'] = marks['demo'] = np.sort(np.concatenate([begins, begins + ROUND_SECONDS - 1]))
    marks['kind'] = [rows.ROUND_TIME, rows.ROUND_END] * ROUNDS
    marks['value'] = [FIVE_MINUTES, 1] * ROUNDS
    return made.reshape(-1), marks


def demo(protocol=rows.PROTOCOL, world='de_dust2'):
    """The beginning of a recording as far as protocol_of() and map_of() read it."""
    head = b'HLDEMO\0\0'.ljust(rows.MAP_AT, b'\0') + world.encode()
    message = struct.pack('<Bi', rows.SVC_SERVERINFO, protocol) + bytes(rows.BEFORE_FOLDER - 5) + b'cstrike\0'
    return head.ljust(rows.DEMO_HEADER_BYTES + 9, b'\0') + message


def lay_out(root):
    """The folder of a test as it is after "record", with the recordings already read."""
    folder = settings.Folder(root)
    folder.root.mkdir(parents=True, exist_ok=True)
    folder.settings.write_text(json.dumps(SETTINGS))
    world = folder.root / 'server/cstrike/maps/de_dust2.bsp'
    world.parent.mkdir(parents=True)
    world.write_bytes(b'')
    people = folder.root / 'recordings'
    for place in (people, folder.games):
        place.mkdir(parents=True)
    (people / 'old.dem').write_bytes(demo(47))
    for source, name in enumerate(('oldbots', 'newbots', 'people')):
        for number in range(RECORDINGS):
            path = people / f'rec{number}.dem' if name == 'people' else folder.games / f'{name}-{number}.dem'
            path.write_bytes(demo())
            made = folder.rows / name / f'{path.stem}.rows'
            made.parent.mkdir(parents=True, exist_ok=True)
            # A bot's number comes back in other games, as its name does; a person is one in all recordings.
            rows.write(made, *recording(10 * source + number, 100 * number + 1 if name == 'people' else 1))
    mark_as_read(folder)
    return folder


def mark_as_read(folder):
    """Says of all rows that they are of the recordings where they lie now."""
    world = settings.stamp(folder.root / 'server/cstrike/maps/de_dust2.bsp')
    for made in folder.rows.glob('*/*.rows'):
        place = folder.root / 'recordings' if made.parent.name == 'people' else folder.games
        settings.write_json(made.with_suffix('.json'), [settings.stamp(place / f'{made.stem}.dem'), world])


class WholeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.ready = lay_out(Path(cls.temporary.name) / 'ready')
        cls.said = []
        pick.pick(cls.ready, settings.load(cls.ready), say=cls.said.append, seed=SEED)

    def copy(self):
        root = Path(self.temporary.name).resolve() / self.id().rsplit('.', 1)[-1]
        shutil.copytree(self.ready.root, root)
        folder = settings.Folder(root)
        mark_as_read(folder)
        return folder

    def pick(self, folder, **more):
        """Draws the pairs anew. Returns the key and what was said."""
        said = []
        pick.pick(folder, settings.load(folder), say=said.append, **more)
        return settings.read_json(folder.key), '\n'.join(said)

    def test_the_choice_hangs_on_the_seed_alone(self):
        folder = self.copy()
        first = settings.read_json(folder.key)
        again = self.pick(folder, seed=SEED)[0]
        for clip in again['clips'].values():
            clip['demo'] = clip['demo'].replace(str(folder.root), str(self.ready.root))
        self.assertEqual(again, first)

    def test_nobody_can_reckon_the_choice(self):
        """Each pick has a seed of its own, which only the key knows: neither the settings nor another test with the
        same ones tell which source is on which side, and no id comes twice."""
        folder = self.copy()
        keys = [self.pick(folder)[0] for _ in range(3)]
        for one, other in ((0, 1), (0, 2), (1, 2)):
            self.assertNotEqual(keys[one]['seed'], keys[other]['seed'])
            self.assertFalse(set(keys[one]['clips']) & set(keys[other]['clips']))
            self.assertNotEqual(*([pair['sources'] for pair in keys[at]['pairs']] for at in (one, other)))
        self.assertEqual(len(keys[2]['seed']), 2 * pick.SEED_BYTES)
        for path in (folder.pairs, folder.settings):
            self.assertNotIn(keys[2]['seed'], path.read_text())

    def test_filmed_clips_are_not_lost_or_taken_for_others(self):
        folder = self.copy()
        old = settings.read_json(folder.key)['clips']
        write_clips(folder, old)
        folder.logs.mkdir()
        for name in old:
            (folder.logs / f'{name}.log').write_text('F 0\n' * 1200 + 'END done\n')
        settings.write_json(folder.checks, {name: {'faults': []} for name in old})
        with self.assertRaisesRegex(settings.SettingsError, '60 clips are filmed'):
            self.pick(folder)
        self.assertEqual(set(settings.read_json(folder.key)['clips']), set(old))
        (folder.clips / 'mine.mp4').write_bytes(b'')
        new = self.pick(folder, again=True)[0]
        self.assertEqual(set(film.to_film(folder, new)), set(new['clips']))
        self.assertEqual([path.name for path in folder.clips.iterdir()], ['mine.mp4'])
        self.assertFalse(folder.checks.exists() or any(folder.logs.iterdir()))

    def test_recordings_that_cannot_be_used_are_left_out_and_counted(self):
        folder = self.copy()
        people = folder.root / 'recordings'
        (people / 'other.dem').write_bytes(demo(world='de_nuke'))
        (people / 'cut.dem').write_bytes(demo())
        (people / 'capitals.dem').write_bytes(demo(world='DE_Dust2'))

        def reader(command, **_):
            if Path(command[1]).stem == 'cut':
                return subprocess.CompletedProcess(command, 1, '', 'invalid demo directory entry count\n')
            # Updated twice as often as all others.
            players, marks = recording(77, 7001)
            players['server'] /= 2
            marks['server'] /= 2
            rows.write(command[2], players, marks)
            return subprocess.CompletedProcess(command, 0, '', '')

        with mock.patch.object(pick.programs, 'program', str), mock.patch.object(pick.subprocess, 'run', reader):
            key, said = self.pick(folder)
            self.assertIn('people: 3 of 9 recordings left out: 1 not of protocol 48, 1 not on this map, 1 unreadable',
                          said)
            self.assertIn('people: cut.dem cannot be read: invalid demo directory entry count', said)
            self.assertIn('people: time between updates 50 to 59 ms in 1, 100 to 109 ms in 5', said)
            self.assertIn('NOTE: 1 of 16 recordings', said)
            self.assertFalse({'other', 'cut', 'old'} & {Path(clip['demo']).stem for clip in key['clips'].values()})

            people_only = {**SETTINGS['sources'][2], 'update_ms': [95, 105]}
            folder.settings.write_text(json.dumps({**SETTINGS, 'sources': [*SETTINGS['sources'][:2], people_only]}))
            key, said = self.pick(folder)
            self.assertIn('4 of 9 recordings left out', said)
            self.assertNotIn('NOTE', said)
            self.assertNotIn('capitals', {Path(clip['demo']).stem for clip in key['clips'].values()})

            # A map that cannot be read is no fault of a recording.
            wrong = subprocess.CompletedProcess([], 1, '', 'map: no map\n')
            (people / 'cut.dem').write_bytes(demo() + b'x')
            with mock.patch.object(pick.subprocess, 'run', lambda *_, **__: wrong):
                with self.assertRaisesRegex(settings.SettingsError, 'map: no map'):
                    self.pick(folder)

    def test_other_recordings_under_the_same_name_are_read_anew(self):
        folder = self.copy()
        before = settings.read_json(folder.key)
        path = folder.root / 'recordings/rec0.dem'
        about = path.stat()
        path.write_bytes(demo() + b'another')
        os.utime(path, ns=(about.st_atime_ns, about.st_mtime_ns - 10 ** 12))
        read = []

        def reader(command, **_):
            read.append(Path(command[1]).name)
            rows.write(command[2], *recording(77, 7001))
            return subprocess.CompletedProcess(command, 0, '', '')

        with mock.patch.object(pick.programs, 'program', str), mock.patch.object(pick.subprocess, 'run', reader):
            self.pick(folder)
            self.pick(folder)
        self.assertEqual(read, ['rec0.dem'])
        self.assertTrue((rows.read(folder.rows / 'people/rec0.rows')[0]['person'] > 7000).all())

        # Pairs that were drawn from the recording that was there before are not filmed from the new one.
        for clip in before['clips'].values():
            clip['demo'] = clip['demo'].replace(str(self.ready.root), str(folder.root))
        settings.write_json(folder.key, before)
        with self.assertRaisesRegex(settings.SettingsError, '1 recordings were changed'):
            film.film(folder, dry=True)

    def test_filming_does_not_tell_which_clips_belong_together(self):
        folder = self.copy()
        key = settings.read_json(folder.key)
        order = list(film.to_film(folder, key).values())
        spare = [clip['spare'] for clip in order]
        self.assertEqual(spare, sorted(spare))
        shown = [clip for clip in order if not clip['spare']]
        demos = [clip['demo'] for at, clip in enumerate(shown) if at == 0 or shown[at - 1]['demo'] != clip['demo']]
        self.assertEqual(len(demos), len(set(demos)), 'each recording is opened once')
        self.assertNotEqual(demos, sorted(demos))
        failing, said = next(iter(film.to_film(folder, key))), []
        # A stand-in, as Windows has no fcntl.
        locks = mock.patch.dict(sys.modules, fcntl=mock.MagicMock())
        with tempfile.TemporaryDirectory() as out, locks, mock.patch.multiple(
                film, film_one=lambda client, name, clip, number: name != failing, say=said.append,
                own_pid=lambda: None), mock.patch.multiple(
                film.programs, program=str, CLIENT=Path(out), OUT=Path(out)), mock.patch.object(
                film.signal, 'signal'), mock.patch('builtins.print', said.append):
            self.assertFalse(film.film(folder))
        text = '\n'.join(said)
        self.assertEqual([name for name in key['clips'] if name in text], [failing])
        self.assertIn('59 of 60 filmed', text)

    def test_every_clip_is_checked_and_a_changed_one_again(self):
        """check() as a whole, with logs made from the rows and a stand-in for what looks at the pictures."""
        folder = self.copy()
        key = settings.read_json(folder.key)
        write_clips(folder, key['clips'])
        folder.logs.mkdir()
        pictures = {}
        for name, clip in key['clips'].items():
            own = rows.read(folder.sealed / clip['rows'])[0]
            own = own[own['entity'] == clip['slot']]
            at = clip['start'] + np.arange(1200) / 60
            columns = [np.interp(at, own['server'], own[one]) for one in ('x', 'y', 'z', 'pitch', 'yaw')]
            still = np.zeros(1200)
            frames = np.stack([np.arange(1200), at, *columns, still, still + check.STANDARD_VIEW], 1)
            near = own[(own['server'] > at[0] - 3) & (own['server'] < at[-1] + 3)]['server'].astype(float)
            (folder.logs / f'{name}.log').write_text(
                ''.join('F ' + ' '.join(f'{value:.6f}' for value in row) + '\n' for row in frames)
                + ''.join(f'S {value:.6f} {value:.6f}\n' for value in near) + 'END done\n')
            seen = np.full((1200, 7), 100.0)
            turn, side = check.turning(frames)
            # A little noise, so that no picture fits another clip as well as its own.
            seen[1:, 1] = np.nan_to_num(turn) + side + np.random.default_rng(int(name[:8], 16)).normal(0, 0.01, 1199)
            pictures[mp4.checksum(folder.clips / f'{name}.mp4')] = seen
        looked = []

        def look(path):
            looked.append(path.stem)
            return pictures[mp4.checksum(path)], ['frames', '1200', 'size', '1280x720', 'longest', '0.016667']

        with mock.patch.object(check, 'look', look):
            said = []
            check.check(folder, say=said.append)
            self.assertEqual(sorted(looked), sorted(key['clips']))
            controls = settings.read_json(folder.controls)
            self.assertEqual(set(controls), set(key['clips']))
            self.assertEqual({row['update_gap_ms'] for row in controls.values()}, {100.0})
            checks = settings.read_json(folder.checks)
            self.assertEqual({fault for row in checks.values() for fault in row['faults']}
                             - {'picture: does not turn as logged'}, set())
            self.assertEqual(len({path.stat().st_size for path in folder.clips.iterdir()}), 1)

            looked.clear()
            check.check(folder, say=said.append)
            self.assertEqual(looked, [])
            one, other = list(key['clips'])[:2]
            shutil.copyfile(folder.clips / f'{other}.mp4', folder.clips / f'{one}.mp4')
            check.check(folder, say=said.append)
            self.assertEqual(looked, [one])
            self.assertIn('picture: does not turn as logged', settings.read_json(folder.checks)[one]['faults'])

    def test_the_choice_is_even_and_holds_repeats(self):
        key = settings.read_json(self.ready.key)
        fresh = [pair for pair in key['pairs'] if pair['repeat_of'] is None]
        self.assertEqual((len(fresh), len(key['pairs'])), (24, 28))
        for block in (fresh[:8], fresh[8:16], fresh[16:], fresh):
            self.assertEqual(set(collections.Counter((pair['situation'], pair['team']) for pair in block).values()),
                             {len(block) // 4})
            met = collections.Counter(tuple(sorted(pair['sources'])) for pair in block)
            self.assertEqual(len(met), 3)
            self.assertLessEqual(max(met.values()) - min(met.values()), 1)
        self.assertTrue(any('1 of 6 recordings left out: 1 not of protocol 48' in line for line in self.said))

    def test_a_wrong_choice_is_noticed(self):
        def swap(key):
            key['pairs'][0]['a'], key['pairs'][0]['b'] = key['pairs'][0]['b'], key['pairs'][0]['a']

        def move(key):
            next(iter(key['clips'].values()))['start'] += 60.0

        def turn(key):
            clip = next(iter(key['clips'].values()))
            clip['situation'] = {'calm': 'fight', 'fight': 'calm'}[clip['situation']]

        def tell(key):
            shown['pairs'][3]['source'] = 'people'

        for wrong in (swap, move, turn, tell):
            with self.subTest(wrong.__name__):
                folder = settings.Folder(self.ready.root)
                key, shown = settings.read_json(folder.key), settings.read_json(folder.pairs)
                wrong(key)
                with tempfile.TemporaryDirectory() as other:
                    folder.key, folder.pairs = Path(other) / 'key.json', Path(other) / 'pairs.json'
                    settings.write_json(folder.key, key)
                    settings.write_json(folder.pairs, shown)
                    with self.assertRaises(AssertionError):
                        pick.confirm(folder)

    def test_a_choice_that_does_not_hold_is_not_taken(self):
        folder = self.copy()
        before = folder.key.read_bytes(), folder.pairs.read_bytes(), folder.measures.read_bytes()
        with mock.patch.object(pick, 'confirm', side_effect=AssertionError('clip 1: a leap')):
            with self.assertRaisesRegex(settings.SettingsError, 'a leap. Nothing was changed'):
                self.pick(folder)
        self.assertEqual((folder.key.read_bytes(), folder.pairs.read_bytes(), folder.measures.read_bytes()), before)
        self.assertFalse(list(folder.sealed.glob('draft*')))

    def test_every_moment_that_is_found_holds(self):
        """As on public servers: updates every 10 ms, the round's time sent again in its middle, and spawns."""
        players, marks = recording(5, 1)
        times = np.arange(0, float(players['server'].max()), 0.01)
        fine = np.zeros((len(times), PLAYERS), rows.ROW)
        coarse = players.reshape(-1, PLAYERS)
        near = np.minimum(np.searchsorted(coarse['server'][:, 0], times), len(coarse) - 1)
        fine[:] = coarse[near]
        fine['server'] = fine['demo'] = times[:, None]
        fine['message'] = np.arange(len(times))[:, None]
        fine['shots'] = 0
        # One comes to life in the middle of a round; another place, and dead until then.
        born = (times < 25)[:, None] & (np.arange(PLAYERS) == 4)
        fine['alive'][born] = 0
        fine['x'][born] = 5000
        again = np.zeros(2, rows.MARK)
        again['server'], again['kind'], again['value'] = (40.0, 40.1), rows.ROUND_TIME, FIVE_MINUTES - 39
        marks = np.sort(np.concatenate([marks, again]), order='server')
        fine = fine.reshape(-1)
        found, _ = moments.moments_of(0, fine, marks, 20.0)
        kinds = pairing.kinds_of(found, 20.0)
        self.assertGreater(((found['start'] < 40) & (found['start'] > 20)).sum(), 10)
        self.assertTrue(((found['entity'] == 5) & (found['start'] < 27)).any())

        def hold(true, what):
            self.assertTrue(true, what)

        for one, kind in zip(found[kinds >= 0], kinds[kinds >= 0]):
            pick.confirm_clip(fine, marks, 'x', {
                'start': float(one['start']), 'seconds': 20.0, 'slot': one['entity'], 'person': f'{one["person"]:08x}',
                'team': pairing.TEAM_NAMES[one['team']], 'situation': pairing.KINDS[kind]}, hold)
        # A round that ends, or another that begins, is noticed all the same.
        self.assertTrue(pick.same_round(marks, 30.0, 50.0))
        self.assertFalse(pick.same_round(marks, 70.0, 90.0))
        self.assertFalse(pick.same_round(marks[marks['kind'] == rows.ROUND_TIME], 70.0, 90.0))

    def test_from_pairs_to_the_report(self):
        folder = self.copy()
        key = settings.read_json(folder.key)
        secrets = {'oldbots', 'newbots', 'people', 'calm', 'fight', 'rec0'} | {pair['team'] for pair in key['pairs']}

        # Filming would begin with these; a clip with a whole log is not filmed again.
        self.assertEqual(set(film.to_film(folder, key)), set(key['clips']))
        write_clips(folder, key['clips'])
        done = next(iter(key['clips']))
        folder.logs.mkdir()
        (folder.logs / f'{done}.log').write_text('F 0\n' * 1200 + 'END done\n')
        self.assertEqual(set(film.to_film(folder, key)), set(key['clips']) - {done})

        # One clip has a fault: a spare pair of the same sources and situation takes the place of its pair.
        checks = {name: {'faults': []} for name in key['clips']}
        pair = next(pair for pair in key['pairs'] if any(other['repeat_of'] == pair['pair'] for other in key['pairs']))
        checks[pair['a']]['faults'] = ['pictures stand or are dark']
        settings.write_json(folder.checks, checks)
        said = []
        pick.replace(folder, said.append)
        new = settings.read_json(folder.key)
        now = new['pairs'][pair['pair'] - 1]
        self.assertFalse({now['a'], now['b']} & {pair['a'], pair['b']})
        self.assertEqual((now['sources'], now['situation']), (pair['sources'], pair['situation']))
        again = next(other for other in new['pairs'] if other['repeat_of'] == pair['pair'])
        self.assertEqual((again['a'], again['b']), (now['b'], now['a']))
        for line in said:
            self.assertFalse(secrets & set(line.replace(':', ' ').split()))
        mp4.make_equal(folder.clips / f'{name}.mp4' for name in new['clips'])

        # The page works without the sealed folder, and nothing that it says or that lies beside it tells a source.
        folder.sealed.rename(folder.root / 'away')
        shown = settings.read_json(folder.pairs)
        self.assertEqual(shown['stops'], [8, 18, 28])
        strength = {'oldbots': 0, 'newbots': 1, 'people': 2}
        with served(folder.root) as page:
            for number, pair in enumerate(shown['pairs'][:18], 1):
                sides = [strength[new['clips'][pair[side]]['source']] for side in 'ab']
                page.post(answer(pair, 'A2' if sides[0] > sides[1] else 'B2', note=f'note {number}'))
            told = b''.join(page.ask(path)[2] for path in ('/api/state', '/api/session'))
            sizes = {page.ask(f'/clip/{pair[side]}.mp4', 'HEAD')[1]['Content-Length'] for pair in shown['pairs']
                     for side in 'ab'}
        self.assertEqual(len(sizes), 1)
        for secret in secrets - {'T', 'CT'}:
            self.assertNotIn(secret.encode(), told)
            self.assertNotIn(secret, folder.pairs.read_text())
        self.assertEqual({path.stat().st_mtime for path in folder.clips.iterdir()}, {0.0})
        self.assertTrue(all(pick.CLIP_ID.fullmatch(path.stem) for path in folder.clips.iterdir()))
        (folder.root / 'away').rename(folder.sealed)

        # With answers nothing draws or replaces pairs any more.
        for change in (lambda: pick.pick(folder, settings.load(folder)), lambda: pick.replace(folder)):
            with self.assertRaisesRegex(settings.SettingsError, 'holds answers'):
                change()

        out = analyze.analyze(folder, folder.answers / 'first.jsonl', power=False, draws=200, turns=300)
        said = []
        analyze.tell(out, said.append)
        self.assertEqual((out['answers'], out['new_pairs'], out['unanswered'], out['balanced']), (18, 16, 10, True))
        self.assertGreater(out['liking']['sources']['people']['share'], 0.8)
        self.assertEqual(out['steadiness']['same'], 2)
        self.assertEqual(out['chosen'], ['view_twitch_bursts'])
        answered = {pair[side] for pair in shown['pairs'][:18] for side in 'ab'}
        text = '\n'.join(said) + json.dumps(out)
        for name, clip in new['clips'].items():
            self.assertNotIn(name, text)
            if name not in answered:
                self.assertNotIn(f'{clip["demo_start"]}', text)

    def test_games_are_planned_evenly_and_not_played_twice(self):
        folder = self.copy()
        made = settings.load(folder)
        recorder = record.Recorder(folder, made)
        self.assertEqual(collections.Counter(source.name for source, _ in recorder.games()),
                         {'oldbots': RECORDINGS, 'newbots': RECORDINGS})
        (folder.games / 'oldbots-0.json').write_text('{}')
        first, second = recorder.games()[:2]
        self.assertEqual((first[0].name, first[1], second[0].name, second[1]), ('newbots', 0, 'oldbots', 1))
        quotas = [[recorder.console_settings(source, number)['bot_quota'] for number in range(RECORDINGS)]
                  for source in made.sources[:2]]
        self.assertEqual(quotas[0], quotas[1])


PROXY = '''import pathlib, sys
name = sys.argv[sys.argv.index('+record') + 1]
port = sys.argv[sys.argv.index('+connect') + 1].rsplit(':', 1)[1]
for line in sys.stdin:
    if line == 'stoprecording\\n':
        pathlib.Path(f'cstrike/{name}-2612281200-de_dust2.dem').write_text(port)
    if line == 'quit\\n':
        break
'''


@unittest.skipUnless(sys.platform == 'darwin', 'games are recorded on macOS')
class RecorderTests(unittest.TestCase):
    """The recorder with stand-ins for the server and the proxy, and with short waits."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name).resolve()
        server = root / 'server'
        (server / 'cstrike').mkdir(parents=True)
        (root / 'proxy.py').write_text(PROXY)
        (root / 'world.bsp').write_bytes(b'')
        for name, program in (('hlds', Path(__file__).resolve().parent / 'fake_hlds.py'), ('hltv', root / 'proxy.py')):
            (server / name).write_text(f'#!/bin/sh\nexec "{sys.executable}" -B "{program}" "$@"\n')
            (server / name).chmod(0o755)
        for name in ('old.bbmodel', 'new.bbmodel'):
            (root / name).write_text(name)
        self.folder = settings.Folder(root / 'test')
        self.folder.root.mkdir()
        self.folder.settings.write_text(json.dumps({
            'server': '../server', 'bsp': '../world.bsp', 'games': {'count': 1, 'minutes': 1, 'spectator_view': False},
            'ports': {'games': [free_port(), free_port()], 'recorders': [free_port(), free_port()]},
            'sources': [{'name': name, 'kind': 'bot', 'policy': f'../{name}.bbmodel',
                         'settings': {'bot_brain_looks': looks}} for name, looks in (('old', '0'), ('new', '2'))]}))
        self.said = []
        for changed in (mock.patch.multiple(record, SETTLE_SECONDS=0, EXTRA_SECONDS=-59, COMMAND_SECONDS=0.1,
                                            in_the_way=lambda but=(): None),
                        mock.patch.object(record.measure, 'START_GAP_SECONDS', 0.1),
                        mock.patch.object(record.signal, 'signal'), mock.patch('builtins.print'),
                        mock.patch.dict('os.environ', FAKE_HLDS_SPEED='60')):
            changed.start()
            self.addCleanup(changed.stop)

    def test_games_are_recorded_and_kept(self):
        made = settings.load(self.folder)
        self.assertTrue(record.record(self.folder, made, 2, False))
        for name, looks in (('old', '0'), ('new', '2')):
            game = settings.read_json(self.folder.games / f'{name}-0.json')
            self.assertEqual((game['source'], game['settings']['bot_brain_looks']), (name, looks))
            for suffix in ('.dem', '.log', '.hltv.log', '.bbplay'):
                self.assertTrue((self.folder.games / f'{name}-0{suffix}').exists(), suffix)
            # Each plays with its own model, from its own copy of the server.
            self.assertEqual((self.folder.servers / name / 'cstrike/botbrain/policy.bbmodel').read_text(),
                             f'{name}.bbmodel')
        self.assertFalse(list(self.folder.games.glob('*.part')))
        self.assertFalse((self.folder.root.parent / 'server/cstrike/botbrain').exists())
        with mock.patch.object(record.Recorder, 'run') as run:
            self.assertTrue(record.record(self.folder, made, 2, False))
            run.assert_not_called()

    def test_another_model_is_not_mixed_with_games_played_before(self):
        self.assertTrue(record.record(self.folder, settings.load(self.folder), 2, False))
        policy = self.folder.root.parent / 'old.bbmodel'
        policy.write_text('newer')
        for dry in (True, False):
            with self.assertRaisesRegex(settings.SettingsError, 'old-0: played with other policy\n'):
                record.record(self.folder, settings.load(self.folder), 2, dry)
        for path in self.folder.games.glob('old-0.*'):
            path.unlink()
        self.assertTrue(record.record(self.folder, settings.load(self.folder), 2, False))
        self.assertEqual((self.folder.servers / 'old/cstrike/botbrain/policy.bbmodel').read_text(), 'newer')

        given = json.loads(self.folder.settings.read_text())
        given['sources'][1]['settings']['bot_difficulty'] = '1'
        given['games']['recorder_fps'] = 25
        self.folder.settings.write_text(json.dumps(given))
        with self.assertRaisesRegex(settings.SettingsError, 'new-0: played with other recorder_fps, bot_difficulty\n'):
            record.record(self.folder, settings.load(self.folder), 2, True)
        # A game that was put there by hand is taken as it is.
        for name in ('old', 'new'):
            (self.folder.games / f'{name}-0.json').write_text('{}')
        self.assertTrue(record.record(self.folder, settings.load(self.folder), 2, False))

    def test_other_files_of_the_server_are_not_mixed(self):
        """What bots go by beside the model, such as where they stop, how open a map is and its ways."""
        game = self.folder.root.parent / 'server/cstrike'
        for name in ('botbrain', 'maps'):
            (game / name).mkdir()
        files = [game / name for name in ('botbrain/stops.bbstops', 'maps/de_dust2.bbopen', 'maps/de_dust2.nav',
                                          'BotProfile.db')]
        for path in [*files, game / 'maps/de_train.nav']:
            path.write_text('first')
        self.assertTrue(record.record(self.folder, settings.load(self.folder), 2, False))
        made = settings.load(self.folder)
        for path in files:
            name = f'cstrike/{path.relative_to(game).as_posix()}'
            for change in (lambda: path.write_text('second'), path.unlink):
                change()
                with self.assertRaisesRegex(settings.SettingsError, f'old-0: played with other {name}\n'):
                    record.record(self.folder, made, 2, True)
            path.write_text('first')
        # Another map's files do not matter, and a file that was not there before does.
        (game / 'maps/de_train.nav').write_text('second')
        self.assertTrue(record.record(self.folder, made, 2, True))
        (game / 'maps/de_dust2.bbplaces').write_text('new')
        with self.assertRaisesRegex(settings.SettingsError, 'with other cstrike/maps/de_dust2.bbplaces\n'):
            record.record(self.folder, made, 2, True)
        # A copy made before is not taken either.
        for path in self.folder.games.glob('*-0.*'):
            path.unlink()
        self.assertTrue(record.record(self.folder, made, 2, False))
        self.assertTrue((self.folder.servers / 'old/cstrike/maps/de_dust2.bbplaces').is_file())

    def test_games_that_know_less_of_their_files_are_taken(self):
        """Those of before all files were noted: only what they tell of is compared."""
        made = settings.load(self.folder)
        self.assertTrue(record.record(self.folder, made, 2, False))
        for name in ('old', 'new'):
            path = self.folder.games / f'{name}-0.json'
            game = settings.read_json(path)
            game['recipe'] = {'spectator_view': False, 'policy': game['recipe']['policy'],
                              'hlds': game['recipe']['hlds'], 'cstrike/botbrain/coordinator.bbteam': None}
            settings.write_json(path, game)
        brain = self.folder.root.parent / 'server/cstrike/botbrain'
        brain.mkdir()
        (brain / 'stops.bbstops').write_text('new')
        self.assertTrue(record.record(self.folder, made, 2, True))
        (brain / 'coordinator.bbteam').write_text('new')
        with self.assertRaisesRegex(settings.SettingsError, 'with other cstrike/botbrain/coordinator.bbteam\n'):
            record.record(self.folder, made, 2, True)

    def test_all_that_is_missing_is_told_before_anything_plays(self):
        for name in ('old.bbmodel', 'new.bbmodel', 'world.bsp', 'server/hltv'):
            (self.folder.root.parent / name).unlink()
        said = []
        with mock.patch('builtins.print', said.append):
            self.assertFalse(record.record(self.folder, settings.load(self.folder), 2, True))
        with self.assertRaises(settings.SettingsError) as raised:
            record.record(self.folder, settings.load(self.folder), 2, False)
        for text in ('\n'.join(said), str(raised.exception)):
            for words in ('old.bbmodel is not there', 'new.bbmodel is not there', 'no map file', 'no hltv in'):
                self.assertIn(words, text)
        self.assertFalse(self.folder.servers.exists())

    def test_a_server_that_fails_is_given_up(self):
        with mock.patch.dict('os.environ', FAKE_HLDS_MODE='exit'), mock.patch.object(record, 'TRIES', 1):
            self.assertFalse(record.record(self.folder, settings.load(self.folder), 1, False))
        self.assertFalse(list(self.folder.games.glob('*.json')))


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as one:
        one.bind(('127.0.0.1', 0))
        return one.getsockname()[1]


def moving(view, place, shots=(), seconds=22):
    """Rows of one player 19 times a second as given by functions of time."""
    made = np.zeros(int(seconds * 19), rows.ROW)
    t = np.arange(len(made)) / 19.0
    made['server'], made['alive'], made['team'], made['weapon'], made['mate'] = t, 1, 1, AK47, 500
    made['yaw'], made['pitch'] = view(t)
    made['x'], made['y'] = place(t)
    for shot in shots:
        made['shots'][np.searchsorted(t, shot)] = 1
    return made


class MeasureTests(unittest.TestCase):
    @staticmethod
    def of(*made, **more):
        return measures.measure(moving(*made, **more), 1.0, 20.0)

    @staticmethod
    def flat(t):
        return 0 * t, 0 * t

    def test_somebody_who_stands(self):
        still = self.of(self.flat, self.flat)
        self.assertEqual((still['view_reversals'], still['standing_share'], still['shots']), (0, 100, 0))
        self.assertGreater(still['view_longest_rest'], 19)
        self.assertIsNone(still['view_unevenness'])
        self.assertIsNone(still['aim_off_firing'])

    def test_a_view_that_swings(self):
        # 20 degrees 3 times a second, running straight at 220 and looking along the way on average.
        shaking = self.of(lambda t: (10 * np.sin(2 * np.pi * 1.5 * t), 0 * t), lambda t: (220 * t, 0 * t))
        self.assertTrue(55 <= shaking['view_reversals'] <= 62)
        self.assertEqual((shaking['view_twitch_bursts'], shaking['backwards_share']), (1, 0))
        self.assertAlmostEqual(shaking['speed_mean'], 220, delta=1)
        self.assertLess(shaking['view_off_way'], 10)

    def test_a_view_that_turns_evenly(self):
        even = self.of(lambda t: (30 * t, 0 * t + 12), lambda t: (-200 * t, 0 * t), (5, 5.2, 5.4, 9))
        self.assertLess(even['view_unevenness'], 0.05)
        self.assertAlmostEqual(even['view_turn_speed'], 30, delta=0.5)
        self.assertEqual((even['view_reversals'], even['view_pitch_down_share']), (0, 100))
        self.assertEqual((even['shots'], even['bursts_fired'], even['shots_per_burst']), (4, 2, 2))

    def test_stops(self):
        def stop(seconds):
            end = 8 + seconds
            return lambda t: (np.where(t < 8, 230 * t, np.where(t < end, 1840, 1840 + 230 * (t - end))), 0 * t)

        long, short = (self.of(self.flat, stop(seconds)) for seconds in (1.5, 0.5))
        self.assertEqual((long['stops_from_run'], long['go_stop_go'], short['go_stop_go']), (1, 0, 1))
        back = self.of(lambda t: (0 * t + 180, 0 * t), lambda t: (150 * t, 0 * t))
        self.assertEqual(back['backwards_share'], 100)
        self.assertGreater(back['view_off_way'], 179)


class PlanTests(unittest.TestCase):
    def test_plans_are_even_for_any_seed(self):
        for count, plan in ((2, pairing.Plan(24, 8, 4, 8)), (3, pairing.Plan(24, 8, 4, 8)),
                            (3, pairing.Plan(16, 4, 3, 4)), (2, pairing.Plan(20, 8, 4, 8)),
                            (3, pairing.Plan(20, 8, 4, 8)), (4, pairing.Plan(24, 12, 3, 8))):
            for seed in range(2):
                with self.subTest(count=count, plan=plan, seed=seed):
                    draw = random.Random(seed)
                    places = pairing.make_plan(count, plan, draw)
                    self.assertTrue(pairing.even(places, count, plan))
                    shown = pairing.order_with_repeats(places, plan, draw)
                    self.assertEqual(len(shown), plan.stops()[-1])
                    # Every block is complete where it says so: its pairs have come, and no later ones.
                    for block, stop in enumerate(plan.stops(), 1):
                        fresh = {at for at, again in shown[:stop] if not again}
                        self.assertEqual(fresh, set(range(min(plan.block * block, plan.pairs))))

    def test_repeats_come_within_the_length_that_is_answered(self):
        self.assertEqual(pairing.Plan(24, 8, 4, 8).stops(), [8, 18, 28])
        self.assertEqual(pairing.Plan(24, 8, 0, 8).stops(), [8, 16, 24])
        self.assertEqual(pairing.Plan(20, 8, 4, 8).stops(), [8, 18, 24])
        self.assertEqual(pairing.Plan(8, 8, 0, 8).stops(), [8])

    def test_cheats_and_idle_people_are_left_out(self):
        fine = {'seconds': 200.0, 'idle': 0.1, 'follows': 0.0, 'followSeconds': 90.0, 'snaps': 0, 'firsts': 9,
                'shots': 50, 'off': 4.0, 'spin': 0.0, 'flip': 0.0}
        self.assertIsNone(pairing.verdict(fine))
        for change in ({'seconds': 20.0}, {'idle': 0.9}, {'follows': 0.1}, {'snaps': 3}, {'off': 0.5}, {'spin': 2.0},
                       {'flip': 2.0}):
            self.assertIsNotNone(pairing.verdict({**fine, **change}), change)


class CheckTests(unittest.TestCase):
    """The log of the client against the recording, for a player who runs and looks about."""

    def setUp(self):
        players, _ = recording(1, 1)
        self.players = players
        self.clip = {'slot': 3, 'person': f'{3:08x}', 'start': 20.0, 'seconds': 20}
        own = players[players['entity'] == 3]
        at = 20.0 + np.arange(1200) / 60
        columns = [np.interp(at, own['server'], own[name]) for name in ('x', 'y', 'z', 'pitch', 'yaw')]
        still = np.zeros(1200)
        self.frames = np.stack([np.arange(1200), at, *columns, still, still + check.STANDARD_VIEW], 1)
        self.samples = np.stack([own['server'], own['server']], 1).astype(float)

    def faults(self, **changes):
        return check.check_log({**self.clip, **changes}, self.frames, self.samples, self.players)[1]

    def test_a_true_log_passes(self):
        self.assertEqual(self.faults(), [])

    def test_wrong_logs_are_noticed(self):
        self.assertIn('time', self.faults(start=20.1))
        self.assertIn('another player fits better', self.faults(slot=5, person=f'{5:08x}'))
        self.assertIn('person or life', self.faults(person=f'{9:08x}'))
        self.assertEqual(self.faults(slot=30), ['the player is not in the recording'])
        self.frames[600:, 6] += 3.0
        self.assertIn('view or place off', self.faults())

    def test_pictures_of_another_clip_are_noticed(self):
        draw = np.random.default_rng(1)
        turns = [np.stack([draw.normal(0, 3, 600), np.zeros(600)]) for _ in range(3)]
        seen = [turn[0] + draw.normal(0, 0.5, 600) for turn in turns]
        good = check.picture_faults(dict(zip('abc', zip(turns, seen))))
        self.assertFalse(any(found['fault'] for found in good.values()))
        swapped = check.picture_faults(dict(zip('abc', zip(turns, [seen[1], seen[0], seen[2]]))))
        self.assertEqual([found['fault'] for found in swapped.values()], [True, True, False])


@unittest.skipIf(shutil.which('git') is None, 'git is not installed')
class SourceTests(unittest.TestCase):
    def test_the_parser_patch_fits_the_parser(self):
        with tempfile.TemporaryDirectory() as root:
            # Inside another repository git would leave out all files without a word.
            subprocess.run(['git', 'init', '-q', root], check=True)
            made = programs.copy_parser(Path(root) / 'build/reader')
            self.assertIn('eventNames', (made / 'message_parser.h').read_text())
            self.assertIn('PersonOf', (made / 'message_parser.cpp').read_text())

    @unittest.skipIf(sys.platform == 'win32', 'the client films on macOS, and a checkout may have other line ends here')
    def test_the_client_patch_fits_the_engine(self):
        changed = [line[len('--- a/'):] for line in programs.CLIENT_PATCH.read_text(encoding='utf-8').splitlines()
                   if line.startswith('--- a/')]
        self.assertIn('src/engine/host.cpp', changed)
        with tempfile.TemporaryDirectory() as root:
            for name in changed:
                (Path(root) / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(programs.ROOT / name, Path(root) / name)
            programs.apply_patch(programs.CLIENT_PATCH, Path(root))
            self.assertTrue((Path(root) / 'src/engine/film.cpp').is_file())

    def test_a_patch_that_does_not_fit_is_told(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(settings.SettingsError, 'does not fit'):
                programs.apply_patch(programs.PARSER_PATCH, Path(root))


if __name__ == '__main__':
    unittest.main()
