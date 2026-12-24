"""The playtest self-test: its measurements, and whole runs against a stand-in game."""
import os
from pathlib import Path
import signal
import struct
import sys
import time
import unittest
from unittest import mock
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_playtest_cli  # noqa: E402  (also puts tools/ on the path)
from test_playtest_cli import WAIT_SECONDS, CliTestCase, TemporaryTestCase  # noqa: E402
from playtest import selftest  # noqa: E402

GAME = 500
OTHER = 40
CHECKS = ('start', 'screenshot', 'options', 'frame-rate', 'sessions', 'stop-all', 'hidden-window', 'frontmost', 'dock',
          'player-folder')


def chunk(name, data):
    return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))


def filtered(rows, size, kind):
    """The rows as a PNG holds them, all with the filter of this kind."""
    previous = bytes(len(rows[0]))
    result = b''
    for row in rows:
        line = bytearray()
        for index, value in enumerate(row):
            left = row[index - size] if index >= size else 0
            up = previous[index]
            corner = previous[index - size] if index >= size else 0
            estimate = left + up - corner
            paeth = min((left, up, corner), key=lambda near: abs(estimate - near))
            line.append((value - (0, left, up, (left + up) // 2, paeth)[kind]) & 0xff)
        result += bytes((kind,)) + line
        previous = row
    return result


def png(rows, size, kind=0, depth=8):
    header = struct.pack('>IIBBBBB', len(rows[0]) // size, len(rows), depth, {3: 2, 4: 6}[size], 0, 0, 0)
    return (selftest.PNG_SIGNATURE + chunk(b'IHDR', header)
            + chunk(b'IDAT', zlib.compress(filtered(rows, size, kind))) + chunk(b'IEND', b''))


class ImageTests(unittest.TestCase):
    def test_every_filter(self):
        for size in (3, 4):
            rows = [bytes((x * 37 + y * 91 + x * x) % 251 for x in range(7 * size)) for y in range(5)]
            for kind in range(5):
                image = selftest.read_png(png(rows, size, kind))
                self.assertEqual((image.width, image.height, image.size), (7, 5, size), kind)
                self.assertEqual(image.pixels, b''.join(rows), (size, kind))

    def test_colors_and_changed_pixels(self):
        first = selftest.read_png(png([b'\1\2\3\1\2\3\4\5\6'], 3))
        second = selftest.read_png(png([b'\1\2\3\x07\x08\x09\4\5\6'], 3))
        self.assertEqual(first.colors(), 2)
        self.assertEqual(second.colors(), 3)
        self.assertAlmostEqual(first.changed(second), 1 / 3)
        self.assertEqual(first.changed(first), 0)
        self.assertEqual(first.changed(selftest.read_png(png([b'\1\2\3'], 3))), 1)

    def test_unreadable_images(self):
        for content in (b'GIF89a', png([b'\1\2\3'], 3, depth=16)):
            with self.assertRaises(ValueError):
                selftest.read_png(content)


class FolderTests(TemporaryTestCase):
    def write(self, name, content=b'x', modified=1000):
        path = self.temporary / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        os.utime(path, (modified, modified))
        return path

    def test_snapshot_covers_the_player_folder_and_preferences(self):
        support = 'Library/Application Support/CounterStrikeExtended'
        kept = [self.write(f'{support}/GameData/valve/pak0.pak'), self.write(f'{support}/hl.conf'),
                self.write('Library/Preferences/org.counterstrikeextended.settings.plist')]
        self.write('Library/Preferences/org.other.plist')
        self.assertEqual(sorted(selftest.snapshot(self.temporary)), sorted(map(str, kept)))

    def test_changed_added_and_removed_files(self):
        touched = self.write('Library/Application Support/CounterStrikeExtended/a')
        removed = self.write('Library/Application Support/CounterStrikeExtended/b')
        self.write('Library/Application Support/CounterStrikeExtended/c')
        before = selftest.snapshot(self.temporary)
        self.assertEqual(selftest.compare(before, selftest.snapshot(self.temporary)), [])
        os.utime(touched, (2000, 2000))
        removed.unlink()
        added = self.write('Library/Application Support/CounterStrikeExtended/d')
        self.assertEqual(selftest.compare(before, selftest.snapshot(self.temporary)),
                         [f'added {added}', f'changed {touched}', f'removed {removed}'])

    def test_verdict(self):
        self.assertEqual(selftest.judge_folder(12, [], set()), ('ok', '12 files unchanged'))
        status, value = selftest.judge_folder(12, ['changed /a', 'added /b'], set())
        self.assertEqual(status, 'fail')
        self.assertIn('changed /a', value)
        self.assertIn('added /b', value)
        status, value = selftest.judge_folder(12, ['changed /a'], {OTHER})
        self.assertEqual(status, 'skip')
        self.assertIn(f'another game is running (process {OTHER})', value)


DISPLAY = [0, 0, 2560, 1440]


def sample(windows=(OTHER,), front=OTHER, regular=(OTHER,), covered=False):
    listed = [[pid, 10, 40, 100, 100, 0] for pid in windows]
    if covered:
        # A full-screen application: it reaches to the top of the main display, where the menu bar otherwise is.
        listed.append([OTHER, 0, 0, 2560, 1440, 0])
    return {'display': DISPLAY, 'windows': listed, 'front': front, 'regular': list(regular)}


def observed(*samples, game=(GAME,), problem=None):
    return selftest.Observation(list(samples), set(game), set(), problem)


class ObservationTests(unittest.TestCase):
    def statuses(self, observation):
        return [status for status, _ in selftest.judge_screen(observation)]

    def test_a_game_that_stays_away(self):
        # The person switching between their own apps is not a failure.
        self.assertEqual(self.statuses(observed(sample(), sample(front=41, windows=(41,)))), ['ok', 'ok', 'ok'])

    def test_each_intrusion_is_seen(self):
        self.assertEqual(self.statuses(observed(sample(), sample(windows=(OTHER, GAME)))), ['fail', 'ok', 'ok'])
        self.assertEqual(self.statuses(observed(sample(front=GAME))), ['ok', 'fail', 'ok'])
        self.assertEqual(self.statuses(observed(sample(regular=(GAME,)))), ['ok', 'ok', 'fail'])

    def test_a_full_screen_application_hides_what_the_game_would_show(self):
        covered = sample(covered=True)
        self.assertEqual(self.statuses(observed(covered, covered)), ['skip', 'ok', 'ok'])
        self.assertIn('full-screen', selftest.judge_screen(observed(covered))[0][1])
        # One look at the desktop is enough, and a window of the game is seen whatever covers it.
        self.assertEqual(self.statuses(observed(covered, sample())), ['ok', 'ok', 'ok'])
        self.assertEqual(self.statuses(observed(sample(windows=(GAME,), covered=True))), ['fail', 'ok', 'ok'])
        # The wallpaper covers the display too, below the windows.
        wallpaper = sample()
        wallpaper['windows'].append([OTHER, 0, 0, 2560, 1440, -2147483624])
        self.assertEqual(self.statuses(observed(wallpaper)), ['ok', 'ok', 'ok'])

    def test_a_blind_sampler_proves_nothing(self):
        for observation in (observed(), observed(sample(windows=(), front=None)), observed(sample(), game=()),
                            observed(sample(), problem='the window sampler ended')):
            self.assertEqual(self.statuses(observation), ['fail', 'fail', 'fail'], observation)

    def test_the_processes_of_the_game(self):
        root = '/r/build/playtest-selftest/1'
        processes = {
            10: (1, f'/b/hl -game cstrike -headless -automation {root}/selftest-a/client -w 1280'),
            11: (10, '/b/cse_cef_host.app/Contents/MacOS/cse_cef_host --cse-browser-host'),
            12: (11, '/b/cse_cef_host Helper (GPU).app/Contents/MacOS/cse_cef_host Helper (GPU) --type=gpu'),
            13: (1, f'/b/cse_cef_host --cse-storage={root}/selftest-b/user/preferences/browser'),
            20: (1, f'/usr/bin/python3 /r/tools/playtest.py screenshot {root}/menu.png'),
            30: (1, '/Users/x/My Apps/CSE.app/Contents/MacOS/CSEGameEntry -game cstrike'),
            31: (1, './hl -game cstrike'),
            32: (1, './hlds -console -game cstrike'),
            33: (1, '/bin/zsh -c ls /tmp/hl'),
        }
        self.assertEqual(selftest.classify(processes, Path(root)), ({10, 11, 12, 13}, {30, 31}))


class FakeSampler:
    """Stands for the screen: one window of another program, and whatever a test puts in front."""

    front = OTHER

    def __init__(self, root):
        self.root = root

    def start(self):
        pass

    def stop(self):
        return observed(sample(front=self.front))


@unittest.skipUnless(sys.platform == 'darwin', 'screenshots are converted with sips')
class SelftestTests(CliTestCase):
    def setUp(self):
        super().setUp()
        for name in ('FAKE_GAME_PICTURE', 'FAKE_GAME_FPS', 'FAKE_GAME_WRITE', 'FAKE_GAME_OPTIONS'):
            os.environ.pop(name, None)
        os.environ['FAKE_GAME_PICTURE'] = '1'
        for name, value in (('Sampler', FakeSampler), ('START_GAP_SECONDS', 0.0), ('FRAME_SECONDS', 0.5),
                            ('FRAME_SETTLE_SECONDS', 0.1), ('AFTER_STOP_SECONDS', 0.0)):
            patcher = mock.patch.object(selftest, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.folder = self.repository / 'build' / 'playtest-selftest'

    def selftest(self, status, *arguments):
        output, errors = self.expect(status, 'selftest', '--runtime', str(self.game), *arguments)
        lines = [line.split(None, 2) for line in output.splitlines() if line.split()[0] in ('ok', 'fail', 'skip')]
        return {name: (state, value) for state, name, value in lines}, output + errors

    def assert_no_games(self):
        game, _ = selftest.classify(selftest.processes(), self.folder)
        self.assertEqual(game, set())

    def test_a_good_run(self):
        results, output = self.selftest(0)
        self.assertEqual(tuple(results), CHECKS, output)
        self.assertEqual({state for state, _ in results.values()}, {'ok'}, output)
        self.assertIn('1280x720', results['screenshot'][1])
        # Nothing is left, and the sessions of the person running it were not used.
        self.assertFalse(self.folder.exists())
        self.assertFalse(self.root.exists())
        self.assert_no_games()

    def test_json_and_keep(self):
        report = self.json(0, 'selftest', '--runtime', str(self.game), '--keep')
        self.assertEqual([check['name'] for check in report['checks']], list(CHECKS))
        self.assertEqual({check['status'] for check in report['checks']}, {'ok'})
        folder = Path(report['folder'])
        self.assertEqual(folder.parent, self.folder)
        for name in ('menu.png', 'options.png', 'selftest-a/console.log', 'selftest-b/console.log'):
            self.assertTrue((folder / name).is_file(), name)

    def test_failures_keep_the_folder_and_end_the_games(self):
        os.environ['FAKE_GAME_OPTIONS'] = 'broken'
        os.environ['FAKE_GAME_FPS'] = '40'
        with mock.patch.object(FakeSampler, 'front', GAME):
            results, output = self.selftest(1)
        self.assertEqual(results['options'][0], 'fail', output)
        self.assertEqual(results['frontmost'][0], 'fail', output)
        # What depends on the failed step is not run; the rest is still judged.
        self.assertEqual(results['frame-rate'][0], 'skip', output)
        self.assertEqual(results['sessions'][0], 'skip', output)
        self.assertEqual(results['stop-all'][0], 'ok', output)
        self.assertEqual(results['player-folder'][0], 'ok', output)
        folder, = self.folder.iterdir()
        self.assertIn(str(folder), output)
        self.assertTrue((folder / 'selftest-a' / 'console.log').is_file())
        self.assert_no_games()

    def test_a_slow_game_and_a_changed_player_folder(self):
        os.environ['FAKE_GAME_FPS'] = '40'
        written = self.home / 'Library' / 'Application Support' / 'CounterStrikeExtended' / 'settings.cfg'
        written.parent.mkdir(parents=True)
        os.environ['FAKE_GAME_WRITE'] = str(written)
        results, output = self.selftest(1)
        self.assertEqual(results['frame-rate'][0], 'fail', output)
        self.assertEqual(results['player-folder'][0], 'fail', output)
        self.assertIn(f'added {written}', results['player-folder'][1])

    def test_a_flat_image_and_a_process_that_stays(self):
        del os.environ['FAKE_GAME_PICTURE']
        with mock.patch.object(selftest._Selftest, 'left_over', return_value={GAME}):
            results, output = self.selftest(1)
        self.assertEqual(results['screenshot'], ('fail', '1x1, 1 colors'), output)
        self.assertEqual(results['stop-all'][0], 'fail', output)
        self.assertIn(f'1 process(es) left: [{GAME}]', results['stop-all'][1])

    def test_an_interrupt_ends_the_games(self):
        def interrupt(console):
            # A real signal, as Ctrl-C sends, so that the tool knows one has arrived.
            os.kill(os.getpid(), signal.SIGINT)
            time.sleep(WAIT_SECONDS)

        # Also when the tests run in the background, which ignores SIGINT.
        previous = signal.signal(signal.SIGINT, signal.default_int_handler)
        self.addCleanup(signal.signal, signal.SIGINT, previous)
        with mock.patch.object(selftest, 'frame_rate', interrupt):
            results, output = self.selftest(1)
        self.assertEqual(tuple(results), CHECKS, output)
        self.assertEqual(results['frame-rate'], ('fail', 'interrupted'), output)
        self.assertEqual(results['stop-all'][0], 'ok', output)
        self.assert_no_games()

    def test_hidden_from_the_help(self):
        output, _ = self.expect(0, '--help')
        self.assertNotIn('selftest', output)

    def test_takes_no_session(self):
        _, errors = self.expect(1, '--session', 'mine', 'selftest')
        self.assertIn('selftest uses sessions of its own', errors)


if __name__ == '__main__':
    unittest.main()
