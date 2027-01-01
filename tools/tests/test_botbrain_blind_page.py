"""The page server of the blind test, with made-up files: what it serves, what it never tells, and how it saves."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from blind_fixture import movie, served, write_clips  # noqa: E402
from botbrain_blind import mp4, server  # noqa: E402
from botbrain_blind.settings import Folder, SettingsError  # noqa: E402

MOVIE = bytes(range(256)) * 5000
SECRET = b'SECRET-SOURCE'
FIRST = {'pair': 1, 'a': 'one', 'b': 'two'}
SECOND = {'pair': 2, 'a': 'three', 'b': 'four'}


class PageTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name in ('clips', 'sealed'):
            (self.root / name).mkdir()
        for name in ('one', 'two', 'three', 'stray'):
            (self.root / f'clips/{name}.mp4').write_bytes(MOVIE)
        for name in ('key.json', 'test.json', 'sealed/key.json', 'sealed/measures.json', 'clips/key.json'):
            (self.root / name).write_bytes(SECRET)
        (self.root / 'pairs.json').write_text(json.dumps(
            {'pairs': [{**FIRST, 'source': SECRET.decode()}, SECOND], 'stops': [1, 2, 9], 'note': SECRET.decode()}))
        self.answers = self.root / 'answers/first.jsonl'

    def lines(self):
        return [json.loads(line) for line in self.answers.read_text().splitlines()]

    def test_the_state_holds_numbers_ids_and_stops(self):
        with served(self.root) as page:
            for path in ('/', '/app.js', '/style.css'):
                status, headers, data = page.ask(path)
                self.assertEqual((status, int(headers['Content-Length'])), (200, len(data)))
            data = page.ask('/api/state')[2]
            state = json.loads(data)
        self.assertEqual([sorted(row) for row in state['pairs']], [['a', 'b', 'first', 'pair']] * 2)
        self.assertEqual((sorted(state), state['stops']), (['pairs', 'saved', 'stops'], [1, 2]))
        self.assertNotIn(SECRET, data)
        self.assertFalse(self.answers.parent.exists(), 'looking at the page writes nothing')

    def test_nothing_else_is_served(self):
        try:
            (self.root / 'clips/four.mp4').symlink_to(self.root / 'key.json')
        except OSError:
            pass                                    # Windows allows links to administrators only
        with served(self.root) as page:
            for path in ('/key.json', '/sealed/key.json', '/test.json', '/pairs.json', '/clips/', '/clips', '/clip/',
                         '/clip/key.json', '/clip/../key.json', '/clip/%2e%2e/key.json', '/clip/..%2fkey.json',
                         '/clip/one', '/clip/stray.mp4', '/clip/four.mp4', '/clip/none.mp4', '/clip/one.mp4%00',
                         '/clip/one.mp4/', '/clip/one.mp4?x', '/clip//one.mp4', '//etc/passwd', '/../key.json',
                         '/answers/first.jsonl', '/server.py', '/index.html', '/?x', '*', 'http://127.0.0.1/key.json'):
                status, _, data = page.ask(path)
                self.assertEqual(status, 404, path)
                self.assertNotIn(SECRET, data)
            self.assertEqual(page.ask('/key.json', 'PUT')[0], 501)
            self.assertEqual(page.server.server_address[0], '127.0.0.1')

    def test_foreign_pages_are_refused(self):
        with served(self.root) as page:
            self.assertEqual(page.ask('/', Host='evil.example')[0], 403)
            self.assertEqual(page.ask('/api/state', Origin='http://evil.example')[0], 403)
            self.assertEqual(page.ask('/', Host=f'localhost:{page.port}')[0], 200)
            self.assertEqual(page.post({}, Origin='null'), 403)

    def test_parts_of_clips(self):
        size = len(MOVIE)
        with served(self.root) as page:
            status, headers, data = page.ask('/clip/one.mp4')
            self.assertEqual((status, data, headers['Accept-Ranges']), (200, MOVIE, 'bytes'))
            for text, first, last in (('bytes=0-1', 0, 1), ('bytes=0-', 0, size - 1),
                                      ('bytes=700000-', 700000, size - 1), ('bytes=5-99999999', 5, size - 1),
                                      ('bytes=-10', size - 10, size - 1)):
                status, headers, data = page.ask('/clip/one.mp4', Range=text)
                self.assertEqual((status, headers['Content-Range']), (206, f'bytes {first}-{last}/{size}'))
                self.assertEqual(data, MOVIE[first:last + 1])
            self.assertEqual(page.ask('/clip/one.mp4', Range=f'bytes={size}-')[0], 416)
            self.assertEqual(page.ask('/clip/one.mp4', Range='bytes=a-b')[0], 200)
            status, headers, data = page.ask('/clip/one.mp4', 'HEAD')
            self.assertEqual((status, data, int(headers['Content-Length'])), (200, b'', size))

    def test_only_known_fields_are_saved(self):
        good = {**FIRST, 'rev': 1, 'choice': None, 'note': 'x\ny', 'junk': 'j',
                'marks': [{'clip': 'A', 't': 3.21, 'verdict': 'bad', 'junk': 1}, {'t': 'no'}, 7],
                'reasons': {'aim': {'A': 'bad', 'B': 'odd'}, 'other': {'A': 'good'}},
                'watched': {'A': 9, 'B': 1e99}, 'events': [[5, 'play', 'A'], 'no', [1, {'a': 2}]]}
        with served(self.root) as page:
            self.assertEqual(page.post(good), 200)
            row = self.lines()[-1]
            self.assertEqual((row['type'], row['reasons'], row['note']), ('draft', {'aim': {'A': 'bad'}}, 'x\ny'))
            self.assertEqual([mark['t'] for mark in row['marks']], [3.21])
            self.assertEqual(row['watched'], {'A': 9, 'B': 0})
            self.assertNotIn('junk', json.dumps(row))
            for bad in ({**good, 'pair': 9}, {**good, 'a': 'two'}, {**good, 'choice': 'C'}, {**good, 'rev': '1'},
                        {**good, 'pair': [1]}, [], b'{', b'[' * 100000):
                self.assertEqual(page.post(bad), 400)
            self.assertEqual(page.post(good, Content_Type='text/plain'), 415)
            self.assertEqual(page.post(b'x', Content_Length='99999999'), 413)
        self.assertEqual(len(self.lines()), 1)

    def test_answers_are_only_appended_and_go_on_after_a_crash(self):
        with served(self.root) as page:
            page.post({**FIRST, 'rev': 3, 'choice': 'B1'})
            page.post({**FIRST, 'rev': 2, 'choice': 'A1'})       # came late, does not count
            self.assertEqual(page.state()['saved']['1']['choice'], 'B1')
        with open(self.answers, 'a', encoding='utf-8') as file:
            file.write('{"type":"answer","pair":1,"a":"on')
        before = self.answers.read_bytes()
        with served(self.root) as page:
            self.assertEqual(page.state()['saved']['1']['choice'], 'B1')
            self.assertEqual(self.answers.read_bytes(), before)
            page.post({**FIRST, 'rev': 4, 'choice': '0'})
        self.assertTrue(self.answers.read_bytes().startswith(before + b'\n'))
        with served(self.root) as page:
            self.assertEqual(page.state()['saved']['1']['choice'], '0')

    def test_two_tabs(self):
        """Two tabs count their revisions apart: neither a draft nor an old copy may hide the newer choice."""
        with served(self.root) as page:
            def choices():
                """What the running server takes for the answer, and what the analysis reads."""
                read = server.read_answers(self.answers, page.server.test.known)
                return page.state()['saved']['2']['choice'], read[2]['choice']

            page.post({**SECOND, 'rev': 3, 'choice': 'A2', 'chosen_at': 1000, 'at': 1000})
            page.post({**SECOND, 'rev': 6, 'choice': None, 'chosen_at': None, 'at': 2000})
            self.assertEqual(choices(), ('A2', 'A2'))
            # Changed in the second tab, whose revisions are lower; then the first tab saves its old copy again.
            page.post({**SECOND, 'rev': 2, 'choice': 'B1', 'chosen_at': 3000, 'at': 3000})
            self.assertEqual(choices(), ('B1', 'B1'))
            page.post({**SECOND, 'rev': 9, 'choice': 'A2', 'chosen_at': 1000, 'at': 4000})
            self.assertEqual(choices(), ('B1', 'B1'))
            # A note after the choice counts, and one that comes late does not replace a newer one.
            page.post({**SECOND, 'rev': 4, 'choice': 'B1', 'chosen_at': 3000, 'at': 6000, 'note': 'new'})
            page.post({**SECOND, 'rev': 3, 'choice': 'B1', 'chosen_at': 3000, 'at': 5000, 'note': 'old'})
            self.assertEqual(page.state()['saved']['2']['note'], 'new')

    def test_either_side_is_offered_first_as_often(self):
        pairs = [(number, f'a{number}', f'b{number}') for number in range(54)]
        sides = server.first_sides(pairs)
        self.assertEqual(sides, server.first_sides(pairs))
        for start in range(0, 52, 4):
            self.assertEqual(sides[start:start + 4].count('A'), 2)

    def test_a_second_start(self):
        """The same session is only opened; another one on the same port is refused and says so."""
        write_clips(Folder(self.root), ('one', 'two', 'three', 'four'))
        with served(self.root) as page:
            self.assertEqual(json.loads(page.ask('/api/session')[2]),
                             {'session': 'first', 'mark': page.server.test.mark})
            call = [sys.executable, '-B', str(TOOLS / 'botbrain_blind.py'), 'serve', str(self.root), '--port',
                    str(page.port)]
            same = subprocess.run(call, capture_output=True, text=True, timeout=60)
            self.assertEqual(same.returncode, 0, same.stderr)
            self.assertIn('already running', same.stdout)
            for other in (['--session', 'second'], ['--trial'], ['--answers', str(self.root / 'elsewhere')]):
                refused = subprocess.run([*call, *other], capture_output=True, text=True, timeout=60)
                self.assertEqual(refused.returncode, 1)
                self.assertIn('another run', refused.stderr)

    def test_the_first_test_had_a_plain_list(self):
        path = self.root / 'pairs.json'
        path.write_text(json.dumps([FIRST, SECOND]))
        self.assertEqual(server.read_pairs(path), ([(1, 'one', 'two'), (2, 'three', 'four')], []))
        for bad in ([], {}, [[1, 'a', 'b']], [{**FIRST, 'b': 'one'}], [FIRST, FIRST], [{**FIRST, 'a': '../x'}],
                    {'pairs': [FIRST], 'stops': 'x'}):
            path.write_text(json.dumps(bad))
            with self.assertRaises(ValueError):
                server.read_pairs(path)


class FileTests(unittest.TestCase):
    def test_files_tell_nothing_by_size_date_or_words(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Folder(root)
            write_clips(folder, ('one', 'two', 'three'))
            paths = sorted(folder.clips.iterdir())
            before = {path: path.read_bytes() for path in paths}
            mp4.make_equal(paths)
            self.assertEqual(len({path.stat().st_size for path in paths}), 1)
            self.assertEqual({path.stat().st_mtime for path in paths}, {0.0})
            for path in paths:
                self.assertTrue(path.read_bytes().startswith(before[path]))
                about = mp4.describe(path)
                self.assertEqual((about['size'], about['seconds'], about['frames'], about['codec'], about['tracks']),
                                 ((1280, 720), 20.0, 1200, 'avc1', 1))
                self.assertFalse(about['dated'] or about['strange'])
            # Once more changes nothing, and a clip that was filmed anew fits in again.
            again = {path: path.read_bytes() for path in paths}
            mp4.make_equal(paths)
            self.assertEqual(again, {path: path.read_bytes() for path in paths})
            paths[0].write_bytes(movie(extra=3 * mp4.STEP))
            mp4.make_equal(paths)
            self.assertEqual(len({path.stat().st_size for path in paths}), 1)
            self.assertTrue(paths[1].read_bytes().startswith(before[paths[1]]))

    def test_dates_and_words_in_a_file_are_seen(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / 'x.mp4'
            path.write_bytes(movie(date=3))
            self.assertTrue(mp4.describe(path)['dated'])
            path.write_bytes(movie(telling=b'\0\0\0\x0cudta\0\0\0\0'))
            self.assertTrue(mp4.describe(path)['strange'])

    def test_the_check_names_clips_by_ids_and_sees_sizes(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Folder(root)
            write_clips(folder, ('one', 'two', 'three'))
            folder.pairs.write_text(json.dumps({'pairs': [FIRST, SECOND], 'stops': [2]}))
            test, said = server.open_test(folder.root, 'first', folder.answers), []
            self.assertFalse(server.check(test, said.append))
            self.assertIn('missing: four', said)
            self.assertTrue(any('differ in size' in line for line in said))
            write_clips(folder, ('one', 'two', 'three', 'four'))
            mp4.make_equal(folder.clips.iterdir())
            said.clear()
            self.assertTrue(server.check(test, said.append))
            self.assertFalse(any('differ in size' in line for line in said))

    def test_a_test_without_all_clips_is_shown_as_a_trial_only(self):
        with tempfile.TemporaryDirectory() as root, contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.object(server.Server, 'serve_forever') as shown:
            folder = Folder(root)
            write_clips(folder, ('one', 'two', 'three'))
            folder.pairs.write_text(json.dumps({'pairs': [FIRST, SECOND], 'stops': [2]}))
            with self.assertRaisesRegex(SettingsError, 'not in order'):
                server.serve(folder.root, 0, 'first', folder.answers)
            shown.assert_not_called()
            self.assertTrue(server.serve(folder.root, 0, 'trial', folder.root / 'trial', trial=True))
            write_clips(folder, ('one', 'two', 'three', 'four'))
            self.assertTrue(server.serve(folder.root, 0, 'first', folder.answers))
            self.assertEqual(shown.call_count, 2)


if __name__ == '__main__':
    unittest.main()
