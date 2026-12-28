"""The playtest self-test: its measurements, and whole runs against a stand-in game."""
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import time
import unittest
from unittest import mock
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_playtest_cli  # noqa: E402  (also puts tools/ on the path)
from test_playtest_cli import WAIT_SECONDS, CliTestCase, TemporaryTestCase  # noqa: E402
from playtest import cli, selftest  # noqa: E402

GAME = 500
OTHER = 40
CHECKS = ('start', 'screenshot', 'options', 'frame-rate', 'sessions', 'public-server', 'stop-all', 'hidden-window',
          'frontmost', 'dock', 'player-folder')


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
        self.assertEqual(selftest.judge_folder(True, 12, [], set()), ('ok', '12 files unchanged'))
        status, value = selftest.judge_folder(True, 12, ['changed /a', 'added /b'], set())
        self.assertEqual(status, 'fail')
        self.assertIn('changed /a', value)
        self.assertIn('added /b', value)
        status, value = selftest.judge_folder(True, 12, ['changed /a'], {OTHER})
        self.assertEqual(status, 'skip')
        self.assertIn(f'another game is running (process {OTHER})', value)
        status, value = selftest.judge_folder(False, 1, [], set())
        self.assertEqual(status, 'ok')
        self.assertIn('does not exist', value)

    @unittest.skipIf(sys.platform == 'win32' or os.geteuid() == 0, 'needs a folder that cannot be listed')
    def test_an_unreadable_folder_is_not_an_empty_one(self):
        folder = self.write('Library/Application Support/CounterStrikeExtended/saves/a').parent
        folder.chmod(0)
        self.addCleanup(folder.chmod, 0o755)
        with self.assertRaises(PermissionError):
            selftest.snapshot(self.temporary)


DISPLAYS = ([0, 0, 2560, 1440], [-1440, -700, 1440, 2560])


def sample(windows=(OTHER,), front=OTHER, regular=(OTHER,), desktop=(True, True)):
    listed = [[pid, 10, 40, 100, 100, 0] for pid in windows]
    for (x, y, width, height), shown in zip(DISPLAYS, desktop):
        if shown:
            listed.append([OTHER, x, y, width, 30, selftest.MENU_BAR_LEVEL])
        else:
            # What the window server puts behind a full-screen application.
            listed.append([OTHER, x, y, width, height, selftest.BACKDROP_LEVEL])
        # The wallpaper is listed either way.
        listed.append([OTHER, x, y, width, height, selftest.BACKDROP_LEVEL - 2])
    return {'displays': [list(display) for display in DISPLAYS], 'windows': listed, 'front': front,
            'regular': list(regular)}


def observed(*samples, game=(GAME,), problem=None, step=0.25, lifetime=None, end=None, bad=0):
    timed = [{'t': 100.0 + index * step, **each} for index, each in enumerate(samples)]
    last = timed[-1]['t'] if timed else 100.0
    return selftest.Observation(timed, set(game), set(), problem, lifetime or (100.0, last),
                                last if end is None else end, bad)


class ObservationTests(unittest.TestCase):
    def statuses(self, observation):
        return [status for status, _ in selftest.judge_screen(observation)]

    def test_a_game_that_stays_away(self):
        # The person switching between their own apps is not a failure.
        observation = observed(*[sample()] * 3, sample(front=41, windows=(41,)))
        self.assertEqual(self.statuses(observation), ['ok', 'ok', 'ok'])
        value = selftest.judge_screen(observation)[0][1]
        self.assertIn('4 of 4 samples', value)
        self.assertIn('display 1 (2560x1440)', value)
        self.assertIn('display 2 (1440x2560)', value)

    def test_each_intrusion_is_seen(self):
        good = [sample()] * 4
        self.assertEqual(self.statuses(observed(*good, sample(windows=(OTHER, GAME)))), ['fail', 'ok', 'ok'])
        self.assertEqual(self.statuses(observed(*good, sample(front=GAME))), ['ok', 'fail', 'ok'])
        self.assertEqual(self.statuses(observed(*good, sample(regular=(GAME,)))), ['ok', 'ok', 'fail'])

    def test_the_desktop_must_have_been_visible(self):
        covered = sample(desktop=(False, False))
        status, value = selftest.judge_screen(observed(sample(), *[covered] * 54))[0]
        self.assertEqual(status, 'skip', value)
        self.assertIn('1 of 55 samples', value)
        # Four of five is enough, less is not.
        self.assertEqual(self.statuses(observed(*[sample()] * 44, *[covered] * 11)), ['ok', 'ok', 'ok'])
        self.assertEqual(self.statuses(observed(*[sample()] * 43, *[covered] * 12)), ['skip', 'ok', 'ok'])
        # A window of the game is seen whatever else is on screen.
        shown = sample(windows=(GAME,), desktop=(False, False))
        self.assertEqual(self.statuses(observed(*[covered] * 4, shown)), ['fail', 'ok', 'ok'])

    def test_a_full_screen_application_on_either_display(self):
        for desktop, named in (((False, True), 'display 1 (2560x1440)'), ((True, False), 'display 2 (1440x2560)')):
            status, value = selftest.judge_screen(observed(*[sample(desktop=desktop)] * 4))[0]
            self.assertEqual(status, 'skip', value)
            self.assertIn(named, value)

    def test_a_display_connected_during_the_run(self):
        single = sample()
        single['displays'] = single['displays'][:1]
        status, value = selftest.judge_screen(observed(single, *[sample(desktop=(True, False))] * 9))[0]
        self.assertEqual(status, 'skip', value)
        self.assertIn('no desktop on display 2 (1440x2560)', value)
        status, value = selftest.judge_screen(observed(single, *[sample()] * 9))[0]
        self.assertEqual(status, 'ok', value)
        self.assertIn('display 2 (1440x2560)', value)

    def test_no_display_is_not_a_desktop(self):
        blind = sample()
        blind['displays'] = []
        status, value = selftest.judge_screen(observed(*[blind] * 8))[0]
        self.assertEqual(status, 'skip', value)
        self.assertIn('0 of 8 samples', value)

    def test_what_is_not_a_desktop(self):
        # A full-screen window below a notch, without a menu bar.
        notch = sample()
        notch['windows'] = [[OTHER, 0, 33, 2560, 1407, 0]]
        # The menu bar that slides in over a full-screen application.
        revealed = sample(desktop=(False, False))
        revealed['windows'] += sample()['windows']
        for covered in (notch, revealed):
            self.assertEqual(self.statuses(observed(*[covered] * 4)), ['skip', 'ok', 'ok'], covered)

    def test_only_the_time_the_game_ran_counts(self):
        covered = sample(desktop=(False, False))
        # The desktop was there before the game started and after it had ended.
        observation = observed(*[sample()] * 8, *[covered] * 8, *[sample()] * 8, lifetime=(102.0, 103.75))
        status, value = selftest.judge_screen(observation)[0]
        self.assertEqual(status, 'skip', value)
        self.assertIn('0 of 8 samples', value)

    def test_unreadable_samples_count_against_the_desktop(self):
        status, value = selftest.judge_screen(observed(*[sample()] * 4, bad=4))[0]
        self.assertEqual(status, 'skip', value)
        self.assertIn('4 of 8 samples', value)
        self.assertIn('4 unreadable', value)

    def test_a_blind_sampler_proves_nothing(self):
        good = [sample()] * 8
        nothing = sample()
        nothing.update(windows=[], front=None)
        for observation in (observed(), observed(*[nothing] * 8), observed(*good, game=()),
                            observed(*good, problem='the window sampler ended'),
                            # Too few while the game ran, holes, a late start and an early end.
                            observed(*good[:3]), observed(*good, step=2.5), observed(*good, lifetime=(90.0, 101.75)),
                            observed(*good, end=104.5)):
            self.assertEqual(self.statuses(observation), ['fail', 'fail', 'fail'], observation)

    @unittest.skipIf(sys.platform == 'win32', 'reads the process list of macOS')
    def test_the_processes_of_the_game(self):
        root = '/r/build/playtest-selftest/1'
        build = '/Users/x/CounterStrikeExtended/build/runtime-macos-arm64-release/runtime/Release'
        commands = {
            10: (1, '/b/hl', f'/b/hl -game cstrike -headless -automation {root}/selftest-a/client -w 1280'),
            11: (10, '/b/cse_cef_host', '/b/cse_cef_host.app/Contents/MacOS/cse_cef_host --cse-browser-host'),
            12: (11, '/b/cse_cef_host Helper (GPU)', '/b/cse_cef_host Helper (GPU) --type=gpu'),
            13: (1, '/b/cse_cef_host', f'/b/cse_cef_host --cse-storage={root}/selftest-b/user/preferences/browser'),
            20: (1, '/usr/bin/python3', f'/usr/bin/python3 /r/tools/playtest.py screenshot {root}/menu.png'),
            30: (1, '/Users/x/My Apps/CSE.app/Contents/MacOS/CSEGameEntry',
                 '/Users/x/My Apps/CSE.app/Contents/MacOS/CSEGameEntry -game cstrike'),
            31: (1, './hl', './hl -game cstrike'),
            32: (1, './hlds', './hlds -console -game cstrike'),
            33: (1, '/bin/zsh', '/bin/zsh -c ls /tmp/hl'),
            34: (1, f'{build}/hl', f'{build}/hl -game cstrike'),
            # Another playtest session, which keeps to its own folders.
            35: (1, f'{build}/hl', f'{build}/hl -game cstrike -headless -automation /r/build/playtest/a/client'),
            # One that someone started by hand to be driven, in a window and with their own preferences.
            36: (1, f'{build}/hl', f'{build}/hl -game cstrike -automation /tmp/auto'),
        }
        table = {pid: selftest.Process(parent, 'then', program, command)
                 for pid, (parent, program, command) in commands.items()}
        self.assertEqual(selftest.classify(table, Path(root)), ({10, 11, 12, 13}, {30, 31, 34, 36}))


@unittest.skipIf(sys.platform == 'win32', 'sessions need ps')
class ProcessTests(TemporaryTestCase):
    def child(self, arguments, **options):
        process = subprocess.Popen(arguments, stdout=subprocess.DEVNULL, **options)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process

    def test_a_game_run_from_a_build_folder(self):
        program = self.temporary / 'build' / 'runtime-macos-arm64-release' / 'hl'
        process = self.child([str(program), '30'], executable='/bin/sleep')
        _, foreign = selftest.classify(selftest.processes(), self.temporary / 'root')
        self.assertIn(process.pid, foreign)

    def test_helpers_whose_parent_has_ended(self):
        orphan = self.child(['/bin/sleep', '30'])
        started = selftest.processes()[orphan.pid].started

        class Seen:
            seen = {orphan.pid: started}

        test = selftest._Selftest(self.temporary, None, None, print, Seen())
        with mock.patch.object(selftest, 'EXIT_SECONDS', 0.0):
            self.assertEqual(test.left_over(), {orphan.pid})
            # The ID has passed to another program.
            Seen.seen = {orphan.pid: 'another time'}
            self.assertEqual(test.left_over(), set())


# Stands for osascript: it prints samples as the script does, in the way that its name says.
STAND_IN = """#!{python}
import json, sys, time
sample = json.loads({sample!r})
while True:
    print(json.dumps({{'t': time.time(), **sample}}), flush=True)
    {then}
    time.sleep(0.05)
"""


@unittest.skipIf(sys.platform == 'win32', 'sessions need ps')
class SamplerTests(TemporaryTestCase):
    def watch(self, then, seconds=1.5):
        program = self.temporary / 'osascript'
        program.write_text(STAND_IN.format(python=sys.executable, sample=json.dumps(sample()), then=then),
                           encoding='utf-8')
        program.chmod(0o755)
        root = self.temporary / 'root'
        root.mkdir()
        with mock.patch.object(selftest, 'OSASCRIPT', str(program)), \
                mock.patch.object(selftest, 'SAMPLE_SECONDS', 0.05), \
                mock.patch.object(selftest, 'MAXIMUM_GAP_SECONDS', 0.8):
            sampler = selftest.Sampler(root)
            sampler.start()
            game = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)', '-automation',
                                     f'{root}/a/client'])
            try:
                time.sleep(seconds)
                observation = sampler.stop()
            finally:
                game.kill()
                game.wait()
            return observation, [status for status, _ in selftest.judge_screen(observation)]

    def test_a_sampler_that_works(self):
        observation, statuses = self.watch('pass')
        self.assertEqual(statuses, ['ok', 'ok', 'ok'], observation)

    def test_a_sampler_that_hangs(self):
        _, statuses = self.watch('time.sleep(60)')
        self.assertEqual(statuses, ['fail', 'fail', 'fail'])

    def test_an_unreadable_line(self):
        observation, statuses = self.watch("print('{', flush=True) if time.time() % 1 < 0.1 else None")
        self.assertGreater(observation.bad, 0)
        self.assertTrue(observation.samples)
        self.assertEqual(statuses[1:], ['ok', 'ok'])


class FakeSampler:
    """Stands for the screen: one window of another program, and whatever a test puts in front."""

    front = OTHER
    seen = {}

    def __init__(self, root):
        self.root = root

    def start(self):
        pass

    def stop(self):
        return observed(*[sample(front=self.front)] * 8)


@unittest.skipUnless(sys.platform == 'darwin', 'screenshots are converted with sips')
class SelftestTests(CliTestCase):
    def setUp(self):
        super().setUp()
        for name in ('FAKE_GAME_PICTURE', 'FAKE_GAME_FPS', 'FAKE_GAME_WRITE', 'FAKE_GAME_OPTIONS', 'FAKE_GAME_PUBLIC'):
            os.environ.pop(name, None)
        os.environ['FAKE_GAME_PICTURE'] = '1'
        for name, value in (('Sampler', FakeSampler), ('START_GAP_SECONDS', 0.0), ('FRAME_SECONDS', 0.5),
                            ('FRAME_SETTLE_SECONDS', 0.1), ('AFTER_STOP_SECONDS', 0.0), ('REFUSAL_SECONDS', 0.5),
                            ('TOOL', self.tool())):
            patcher = mock.patch.object(selftest, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.folder = self.repository / 'build' / 'playtest-selftest'

    def tool(self):
        """tools/playtest.py for the repository of the test."""
        program = self.temporary / 'playtest_tool.py'
        program.write_text('from pathlib import Path\n'
                           'import sys\n'
                           f'sys.path.insert(0, {str(test_playtest_cli.TOOLS)!r})\n'
                           'from playtest import cli\n'
                           f'cli.REPOSITORY = Path({str(self.repository)!r})\n'
                           'sys.exit(cli.main())\n', encoding='utf-8')
        return program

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

    def test_a_game_that_joins_a_public_server(self):
        os.environ['FAKE_GAME_PUBLIC'] = 'allowed'
        results, output = self.selftest(1)
        self.assertEqual(results['public-server'][0], 'fail', output)
        self.assertIn('192.0.2.1', results['public-server'][1])
        self.assertEqual(results['sessions'][0], 'ok', output)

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

    def test_a_failed_start_that_launched_a_game(self):
        os.environ['FAKE_GAME_SCREENSHOT'] = 'fail'
        results, output = self.selftest(1)
        self.assertEqual(results['start'][0], 'fail', output)
        self.assertEqual(results['stop-all'], ('ok', 'the failed start left 0 process(es)'), output)

    def test_a_start_that_launched_nothing(self):
        (self.game / 'hl').unlink()
        results, output = self.selftest(1)
        self.assertEqual(results['start'][0], 'fail', output)
        self.assertEqual(results['stop-all'], ('skip', 'nothing was started'), output)

    def test_an_unreadable_player_folder(self):
        with mock.patch.object(selftest, 'snapshot', side_effect=PermissionError(13, 'Permission denied', '/p')):
            results, output = self.selftest(1)
        self.assertEqual(results['player-folder'][0], 'fail', output)
        self.assertIn('Permission denied', results['player-folder'][1])
        self.assertEqual(results['sessions'][0], 'ok', output)

    def test_the_sessions_of_the_person(self):
        self.expect(0, 'start', '--session', 'mine')
        results, output = self.selftest(0)
        self.assertIn('1 other session(s) running: mine', results['frame-rate'][1], output)
        self.assertTrue(self.session('mine').alive())
        self.expect(0, 'start', '--session', 'mine-too')
        self.expect(0, 'start', '--session', 'mine-three')
        _, errors = self.expect(1, 'selftest', '--runtime', str(self.game))
        self.assertIn('3 playtest sessions are running', errors)
        self.assertEqual(list(self.folder.glob('*')), [])

    def test_takes_no_session(self):
        _, errors = self.expect(1, '--session', 'mine', 'selftest')
        self.assertIn('selftest uses sessions of its own', errors)


if __name__ == '__main__':
    unittest.main()
