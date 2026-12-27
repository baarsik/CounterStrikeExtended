"""The playtest command-line tool, against a stand-in game in a temporary repository."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from playtest import PlaytestError, Session, cli, runtime, session as session_module  # noqa: E402

FAKE_GAME = Path(__file__).resolve().parent / 'fake_game.py'
GRACE = 0.3
WAIT_SECONDS = 10.0
NOT_BUILT = 'Build the game first: python3 tools/build.py'


def make_game(folder, age=0.0):
    """A runtime folder whose hl is the stand-in game."""
    folder.mkdir(parents=True, exist_ok=True)
    program = folder / 'hl'
    program.write_text(f'#!{sys.executable}\n'
                       'import sys\n'
                       f'sys.path.insert(0, {str(FAKE_GAME.parent)!r})\n'
                       'import fake_game\n'
                       'fake_game.main()\n', encoding='utf-8')
    program.chmod(0o755)
    modified = time.time() - age
    os.utime(program, (modified, modified))
    return folder


def make_data(folder, names=('cstrike', 'valve')):
    for name in names:
        (folder / name).mkdir(parents=True, exist_ok=True)
    return folder


class TemporaryTestCase(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        # Resolved, because the tool reports resolved paths and /var is a link on macOS.
        self.temporary = Path(directory.name).resolve()


class RuntimeTests(TemporaryTestCase):
    def build(self, name, age=0.0, configuration='Release'):
        return make_game(self.temporary / 'build' / name / 'runtime' / configuration, age)

    def test_newest_build_wins(self):
        self.build('runtime-macos-arm64-release', age=100)
        newer = self.build('runtime-macos-arm64-debug', age=50, configuration='Debug')
        self.build('runtime-windows-x64-release')
        (self.temporary / 'build' / 'runtime-macos-arm64-empty' / 'runtime' / 'Release').mkdir(parents=True)
        self.assertEqual(runtime.find_runtime(self.temporary, None), newer)

    def test_a_rebuilt_library_makes_a_build_newer(self):
        rebuilt = self.build('runtime-macos-arm64-release', age=100)
        self.build('runtime-macos-arm64-debug', age=50)
        (rebuilt / 'hw.dylib').write_bytes(b'')
        self.assertEqual(runtime.find_runtime(self.temporary, None), rebuilt)

    def test_other_files_do_not_make_a_build_newer(self):
        older = self.build('runtime-macos-arm64-release', age=100)
        newer = self.build('runtime-macos-arm64-debug', age=50)
        (older / '.DS_Store').write_bytes(b'')
        (older / 'qconsole.log').write_bytes(b'')
        self.assertEqual(runtime.find_runtime(self.temporary, None), newer)

    def test_explicit_folder_overrides(self):
        self.build('runtime-macos-arm64-release')
        other = make_game(self.temporary / 'other' / 'runtime' / 'Release', age=100)
        self.assertEqual(runtime.find_runtime(self.temporary, self.temporary / 'other'), other)
        self.assertEqual(runtime.find_runtime(self.temporary, str(other)), other)
        with self.assertRaisesRegex(PlaytestError, 'no game in .*missing'):
            runtime.find_runtime(self.temporary, self.temporary / 'missing')

    def test_no_build(self):
        with self.assertRaises(PlaytestError) as raised:
            runtime.find_runtime(self.temporary, None)
        self.assertEqual(str(raised.exception), NOT_BUILT)


class GameDataTests(TemporaryTestCase):
    def setUp(self):
        super().setUp()
        self.home = self.temporary / 'home'
        support = self.home / 'Library' / 'Application Support'
        self.imported = support / 'CounterStrikeExtended' / 'GameData'
        self.steam = support / 'Steam' / 'steamapps' / 'common' / 'Half-Life'
        self.chosen = self.temporary / 'chosen'
        self.environment = {'CSE_GAME_DATA_DIR': str(self.chosen)}

    def test_order(self):
        for folder in (self.steam, self.imported, self.chosen):
            make_data(folder)
            self.assertEqual(runtime.find_game_data(self.environment, self.home), folder)
        self.assertEqual(runtime.find_game_data({}, self.home), self.imported)

    def test_incomplete_folder_is_skipped(self):
        make_data(self.chosen, ['cstrike'])
        make_data(self.imported, ['valve'])
        make_data(self.steam)
        self.assertEqual(runtime.find_game_data(self.environment, self.home), self.steam)

    def test_none_found_lists_every_place(self):
        with self.assertRaises(PlaytestError) as raised:
            runtime.find_game_data(self.environment, self.home)
        for folder in (self.chosen, self.imported, self.steam):
            self.assertIn(str(folder), str(raised.exception))
        with self.assertRaisesRegex(PlaytestError, 'CSE_GAME_DATA_DIR is not set'):
            runtime.find_game_data({}, self.home)


@unittest.skipIf(sys.platform == 'win32', 'sessions need fcntl and ps')
class CliTestCase(TemporaryTestCase):
    def setUp(self):
        super().setUp()
        self.repository = self.temporary / 'repository'
        self.root = self.repository / 'build' / 'playtest'
        self.game = make_game(self.repository / 'build' / 'runtime-macos-arm64-release' / 'runtime' / 'Release')
        self.data = make_data(self.temporary / 'data')
        self.home = self.temporary / 'home'
        self.home.mkdir()
        self.work = self.temporary / 'work'
        self.work.mkdir()
        environment = mock.patch.dict(os.environ, {'HOME': str(self.home), 'CSE_GAME_DATA_DIR': str(self.data)})
        environment.start()
        self.addCleanup(environment.stop)
        for name in ('FAKE_GAME_MODE', 'FAKE_GAME_FILL', 'FAKE_GAME_SCREENSHOT', 'FAKE_GAME_CONFIG',
                     'CSE_PLAYTEST_ROOT'):
            os.environ.pop(name, None)
        self.patch('REPOSITORY', self.repository)
        self.patch('STOP_GRACE', GRACE)
        self.patch('SETTLE_INTERVAL', 0.02)
        self.patch('REPORT_SECONDS', 0.1)
        previous = os.getcwd()
        os.chdir(self.work)
        self.addCleanup(os.chdir, previous)
        self.addCleanup(self.stop_games)

    def patch(self, name, value):
        patcher = mock.patch.object(cli, name, value)
        patcher.start()
        self.addCleanup(patcher.stop)

    def stop_games(self):
        for session in Session.all(self.root):
            session.stop(GRACE)

    def mode(self, mode):
        os.environ['FAKE_GAME_MODE'] = mode

    def run_tool(self, *arguments, stdin=None):
        output, errors = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors), \
                mock.patch.object(sys, 'stdin', io.StringIO(stdin or '')):
            status = cli.main(list(arguments))
        return status, output.getvalue(), errors.getvalue()

    def expect(self, status, *arguments, **options):
        actual, output, errors = self.run_tool(*arguments, **options)
        self.assertEqual(actual, status, output + errors)
        return output, errors

    def json(self, status, *arguments, **options):
        output, _ = self.expect(status, '--json', *arguments, **options)
        self.assertEqual(output.count('\n'), 1, output)
        report = json.loads(output)
        self.assertEqual(report['ok'], status == 0)
        if status:
            self.assertEqual(report['exit_status'], status)
        return report

    def session(self, name='default'):
        return Session(self.root, name)

    def client_file(self, name, session='default'):
        return self.session(session).client / name

    def received(self, session='default'):
        """The commands the game was sent, without the marks of the protocol."""
        log = self.client_file('received.log', session)
        if not log.exists():
            return []
        return [line for batch in log.read_text(encoding='utf-8').splitlines()
                for line in json.loads(batch).splitlines() if not line.startswith('vgui_mark ')]

    def launched(self, session='default'):
        return json.loads(self.client_file('launch.json', session).read_text(encoding='utf-8'))


class StartTests(CliTestCase):
    def test_launch_arguments_and_environment(self):
        self.expect(0, 'start')
        session = self.session()
        launched = self.launched()
        self.assertEqual(launched['arguments'], [
            str(self.game / 'hl'), '-game', 'cstrike', '-headless', '-automation', str(session.client),
            '-w', '1280', '-h', '720', '-forceres', '-windowed', '-novid', '-automation-idle', '1800',
            '+developer', '1', '+fps_max', '100'])
        self.assertEqual(launched['environment'], {
            'CSE_USER_DATA_DIR': str(session.user), 'CSE_PREFERENCES_DIR': str(session.user / 'preferences'),
            'CSE_GAME_DATA_DIR': str(self.data), 'SteamAppId': '10', 'SteamGameId': '10', 'SDL_AUDIO_DRIVER': 'dummy',
            'SDL_AUDIO_DISK_OUTPUT_FILE': None})
        self.assertTrue(self.received()[0].startswith('vgui_waitfor GameMenu timeout='))

    def test_options(self):
        config = self.work / 'my settings.cfg'
        config.write_bytes(b'echo ready\n')
        other = make_game(self.temporary / 'other')
        self.expect(0, 'start', '--session', 'two', '--runtime', str(other), '--config', 'my settings.cfg',
                    '--size', '1000x700', '--record-audio', 'sound.raw', '--idle-timeout', '2.5')
        launched = self.launched('two')
        arguments = launched['arguments']
        self.assertEqual(arguments[0], str(other / 'hl'))
        self.assertEqual(arguments[arguments.index('-w'):][:4], ['-w', '1000', '-h', '700'])
        self.assertEqual(arguments[arguments.index('-automation-idle') + 1], '2.5')
        self.assertNotIn('+exec', arguments)
        # Once the menu is there, so that the game's own config.cfg has run, and before its image is awaited.
        sent = self.received('two')
        self.assertTrue(sent[0].startswith('vgui_waitfor GameMenu '))
        self.assertEqual(sent[1], 'auto_run exec playtest.cfg')
        self.assertTrue(sent[2].startswith('auto_screenshot '))
        self.assertEqual((self.session('two').user / 'cstrike' / 'playtest.cfg').read_bytes(), b'echo ready\n')
        self.assertEqual(launched['environment']['SDL_AUDIO_DRIVER'], 'disk')
        self.assertEqual(launched['environment']['SDL_AUDIO_DISK_OUTPUT_FILE'], str(self.work / 'sound.raw'))

    def test_game_options_follow_those_of_the_tool(self):
        self.expect(0, 'start', '--option=-norenderthread', '--option=-port', '--option=27049')
        self.assertEqual(self.launched()['arguments'][-5:], ['+fps_max', '100', '-norenderthread', '-port', '27049'])

    def test_a_config_that_does_not_run_fails_the_start(self):
        (self.work / 'my.cfg').write_bytes(b'echo ready\n')
        os.environ['FAKE_GAME_CONFIG'] = 'missing'
        error = self.json(1, 'start', '--config', 'my.cfg')['error']
        self.assertIn("couldn't exec playtest.cfg", error)
        self.assertFalse(self.session().alive())

    def test_bad_options_fail_before_anything_starts(self):
        for arguments in (('--config', 'missing.cfg'), ('--size', '1280'), ('--size', '0x720'),
                          ('--record-audio', 'missing/sound.raw'), ('--idle-timeout', '-1'),
                          ('--idle-timeout', 'nan'), ('--runtime', 'missing'), ('--session', 'a/b'),
                          ('--option=27049', '--option=-port'), ('--option=',), ('--option', '-norenderthread')):
            with self.subTest(arguments):
                self.json(1, 'start', *arguments)
                self.assertFalse(self.root.exists() and Session.all(self.root))
        os.environ['CSE_GAME_DATA_DIR'] = str(self.temporary / 'missing')
        self.assertIn('game data', self.json(1, 'start')['error'])
        shutil.rmtree(self.repository / 'build')
        os.environ['CSE_GAME_DATA_DIR'] = str(self.data)
        self.assertEqual(self.json(1, 'start')['error'], NOT_BUILT)

    def test_waits_until_the_menu_is_drawn(self):
        os.environ['FAKE_GAME_FILL'] = '3'
        self.assertIs(self.json(0, 'start')['settled'], True)
        # Three images of a menu that is still filling, then two that are the same.
        self.assertEqual(sum(line.startswith('auto_screenshot ') for line in self.received()), 5)
        self.assertEqual(list(self.session().client.glob('*.webp*')), [])

    def test_an_image_that_keeps_changing_does_not_fail_the_start(self):
        os.environ['FAKE_GAME_FILL'] = '1000000'
        self.patch('SETTLE_SECONDS', 0.5)
        output, _ = self.expect(0, 'start')
        self.assertIn('the menu was still changing after 0.5 s', output)
        self.assertTrue(self.session().alive())
        self.assertEqual(list(self.session().client.glob('*.webp*')), [])
        self.assertIs(self.json(0, 'start', '--session', 'two')['settled'], False)

    def test_start_fails_without_a_drawn_menu(self):
        self.patch('START_SECONDS', 1.5)
        for behaviour, status, message in (('fail', 1, 'No space left on device'), ('stuck', 2, 'menu'),
                                           ('hang', 2, 'menu')):
            with self.subTest(behaviour):
                os.environ['FAKE_GAME_SCREENSHOT'] = behaviour
                report = self.json(status, 'start')
                self.assertIn(message, report['error'])
                self.assertFalse(self.session().alive())

    def test_failed_start_stops_the_game_and_shows_its_console(self):
        self.mode('crash')
        report = self.json(3, 'start')
        self.assertIn('about to crash', report['error'])
        self.assertIn(str(self.session().console), report['error'])
        self.assertFalse(self.session().alive())

    def test_menu_that_does_not_come(self):
        self.mode('no-menu')
        self.patch('START_SECONDS', 0.6)
        report = self.json(2, 'start')
        self.assertIn('the game menu did not appear within 0.6s', report['error'])
        self.assertIn('fake game ready', report['error'])
        self.assertFalse(self.session().alive())

    def test_hung_game_is_stopped(self):
        self.mode('hang')
        self.patch('START_SECONDS', 0.6)
        self.json(2, 'start')
        self.assertFalse(self.session().alive())

    def test_running_name_is_refused(self):
        self.expect(0, 'start')
        pid = self.session().record.read_bytes()
        self.assertIn('already running', self.json(1, 'start', '--force')['error'])
        self.assertEqual(self.session().record.read_bytes(), pid)
        self.assertTrue(self.session().alive())

    def test_stopped_session_is_reused_with_its_settings(self):
        self.expect(0, 'start')
        (self.session().user / 'kept').write_bytes(b'x')
        self.expect(0, 'stop')
        self.expect(0, 'start')
        self.assertTrue((self.session().user / 'kept').exists())

    def test_restart_keeps_the_logs(self):
        self.expect(0, 'start')
        self.expect(0, 'run', 'first game')
        self.expect(0, 'stop')
        self.expect(0, 'start')
        session = self.session()
        self.assertIn('fake game ready', (session.directory / 'console.1.log').read_text(encoding='utf-8'))
        self.assertIn('first game', (session.client / 'results.1.log').read_text(encoding='utf-8'))
        self.expect(0, 'stop')
        # Without its record the folder still counts as a session, so it is reused and cleaned.
        self.expect(0, 'list')
        self.expect(0, 'start')
        self.expect(0, 'stop')
        self.expect(0, 'list')
        self.assertEqual(self.json(0, 'clean')['deleted'], ['default'])

    def test_fifth_session_needs_force(self):
        self.patch('MAX_SESSIONS', 2)
        self.expect(0, 'start', '--session', 'a')
        self.expect(0, 'start', '--session', 'b')
        report = self.json(1, 'start', '--session', 'c')
        self.assertIn('--force', report['error'])
        self.assertFalse(self.session('c').directory.exists())
        self.expect(0, 'start', '--session', 'c', '--force')

    def test_the_limit_is_four(self):
        self.assertEqual(cli.MAX_SESSIONS, 4)

    def test_foreign_folder_is_not_taken_over(self):
        foreign = self.root / 'manual'
        (foreign / 'client').mkdir(parents=True)
        self.assertIn('not a session folder', self.json(1, 'start', '--session', 'manual')['error'])
        self.assertEqual([path.name for path in foreign.iterdir()], ['client'])

    def test_a_folder_viewed_in_finder_is_still_a_session(self):
        for command in ('start', 'clean'):
            with self.subTest(command):
                self.expect(0, 'start')
                self.expect(0, 'stop')
                # Removes the record, so only the entries of the folder tell that it is a session.
                self.expect(0, 'list')
                (self.session().directory / '.DS_Store').write_bytes(b'x')
                self.expect(0, command)
                self.expect(0, 'stop', '--all')
        self.assertFalse(self.session().directory.exists())


class CommandTests(CliTestCase):
    def setUp(self):
        super().setUp()
        self.expect(0, 'start')

    def test_run(self):
        output, errors = self.expect(0, 'run', 'echo "a  b;c" zażółć')
        self.assertEqual((output, errors), ('echo "a  b;c" zażółć\n', ''))
        self.assertEqual(self.received()[-1], 'auto_run echo "a  b;c" zażółć')
        self.assertEqual(self.expect(0, 'run', 'say', '--json', '-x')[0], 'say --json -x\n')
        self.assertEqual(self.json(0, 'run', 'version')['output'], 'version')

    def test_several_words_keep_their_bounds(self):
        for words, sent in ((['name', 'My Name'], 'name "My Name"'),
                            (['say', 'a;b', '', 'c\td'], 'say "a;b" "" "c\td"'),
                            (['echo', 'x"y'], 'echo x"y'), (['--', 'version'], 'version'),
                            (['name  "as typed"'], 'name  "as typed"')):
            with self.subTest(words):
                self.expect(0, 'run', *words)
                self.assertEqual(self.received()[-1], f'auto_run {sent}')
        self.expect(0, 'menu', 'vgui_click', 'text=Change filters')
        self.assertEqual(self.received()[-1], 'vgui_click "text=Change filters"')
        self.expect(0, 'menu', '--', 'vgui_dump')
        count = len(self.received())
        for words in (['say', 'a "b" c'], ['say', 'a;"']):
            with self.subTest(words):
                self.assertIn('as one argument', self.json(1, 'run', *words)['error'])
        self.assertEqual(len(self.received()), count)

    def test_note_about_cut_output_is_not_part_of_json(self):
        self.assertIn('cut at 64 KiB', self.expect(0, 'run', 'much')[1])
        self.assertIn('cut at 64 KiB', self.expect(0, 'batch', '-', stdin='run much\n')[1])
        for arguments, options in ((('run', 'much'), {}), (('batch', '-'), {'stdin': 'run much\n'})):
            output, errors = self.expect(0, '--json', *arguments, **options)
            self.assertEqual(errors, '')

    def test_screenshot_writes_through_a_link(self):
        real = self.work / 'real.webp'
        real.write_bytes(b'old')
        link = self.work / 'link.webp'
        link.symlink_to('real.webp')
        self.expect(0, 'screenshot', 'link.webp')
        self.assertTrue(link.is_symlink())
        self.assertTrue(real.read_bytes().startswith(b'RIFF'))

    def test_nul_is_refused(self):
        for report in (self.json(1, 'screenshot', 'a\0.webp'), self.json(1, 'run', 'say a\0b'),
                       self.json(1, 'batch', '-', stdin='screenshot a\0.webp\n'),
                       self.json(1, 'batch', '-', stdin='run say a\0b\n')):
            self.assertIn('NUL', report['error'])

    def test_run_refuses_what_would_be_split(self):
        for command in ('say a;b', 'say a\nquit'):
            with self.subTest(command):
                self.assertIn('one command at a time', self.json(1, 'run', command)['error'])
        self.json(1, 'run')
        self.json(1, 'run', ' ')

    def test_run_refuses_commands_of_the_queue(self):
        """Their results would come after the mark of run, so a failure would pass for success."""
        count = len(self.received())
        for command in ('vgui_click Nothing', '  VGUI_Click x', '\t"vgui_click" x', '"Vgui_dump"'):
            with self.subTest(command):
                self.assertIn('use menu', self.json(1, 'run', command)['error'])
        for command in ('auto_window show', ' "AUTO_run" vgui_click x', 'auto_ping'):
            with self.subTest(command):
                self.assertIn('use screenshot, show or hide', self.json(1, 'run', command)['error'])
        self.assertIn('use menu', self.json(1, 'run', 'vgui_click', 'Nothing')['error'])
        report = self.json(1, 'batch', '-', stdin='run a\nrun vgui_click Nothing\n')
        self.assertEqual(report['line'], 2)
        self.assertIn('use menu', report['error'])
        self.assertEqual(self.received()[count:], ['auto_run a'])
        # Only the name of the command counts.
        self.expect(0, 'run', 'echo vgui_click')

    def test_a_restart_of_the_game_fails_the_command_at_once(self):
        self.patch('COMMAND_SECONDS', WAIT_SECONDS)
        started = time.monotonic()
        report = self.json(1, 'run', '_restart')
        self.assertIn('the game restarted and lost the command', report['error'])
        self.assertLess(time.monotonic() - started, WAIT_SECONDS / 2)
        # The restart is behind the next call.
        self.assertEqual(self.json(0, 'run', 'version')['output'], 'version')

    def test_menu_refuses_queued_commands_after_vgui_then(self):
        """Their results would come after the mark of menu, so a failure would pass for success."""
        count = len(self.received())
        for command in ('vgui_then vgui_click X', '  VGUI_Then  VGUI_Click X', 'vgui_then "vgui_click X"',
                        'vgui_then\t"  vgui_click X"', 'vgui_then "vgui_click" X', 'vgui_then auto_window show',
                        'vgui_then "auto_run vgui_click X"', 'vgui_then vgui_then vgui_click X'):
            with self.subTest(command):
                self.assertIn('send the inner command itself', self.json(1, 'menu', command)['error'])
        self.assertIn('send the inner command itself', self.json(1, 'menu', 'vgui_then', 'vgui_click X')['error'])
        report = self.json(1, 'batch', '-', stdin='run a\nmenu vgui_then vgui_click X\n')
        self.assertEqual(report['line'], 2)
        self.assertIn('send the inner command itself', report['error'])
        self.assertEqual(self.received()[count:], ['auto_run a'])
        # Plain console commands, also ones that only mention such a name, still go to the game.
        for command in ('vgui_then echo vgui_click', 'vgui_then "map de_dust2"'):
            with self.subTest(command):
                self.assertTrue(self.json(0, 'menu', command)['lines'][0].startswith('ok then '))
                self.assertEqual(self.received()[-1], command)

    def test_menu(self):
        output, _ = self.expect(0, 'menu', 'vgui_dump')
        self.assertEqual(output, '#1 Panel "root"\nok dump count=1\n')
        self.assertEqual(self.json(0, 'menu', 'vgui_click', 'command=X')['lines'], ['ok click command=X'])
        output, errors = self.expect(1, 'menu', 'vgui_fail ambiguous')
        self.assertIn('candidate #2', errors)
        self.assertEqual(self.json(1, 'menu', 'vgui_fail x')['lines'], ['candidate #2', 'fail click: x'])
        self.assertIn('is the command name right?', self.json(1, 'menu', 'vgui_clik x')['error'])
        self.assertIn('vgui_', self.json(1, 'menu', 'quit')['error'])
        self.assertTrue(self.session().alive())

    def test_timeout(self):
        self.patch('COMMAND_SECONDS', 0.3)
        self.json(2, 'menu', 'vgui_stuck')

    def test_show_and_hide(self):
        self.assertEqual(self.json(0, 'show')['shown'], True)
        self.assertEqual(self.json(0, 'hide')['shown'], False)
        self.assertEqual(self.received()[-2:], ['auto_window show', 'auto_window hide'])

    def test_screenshot(self):
        target = self.work / 'menu.webp'
        target.write_bytes(b'old')
        self.assertEqual(self.expect(0, 'screenshot', 'menu.webp')[0], f'{target}\n')
        self.assertTrue(target.read_bytes().startswith(b'RIFF'))
        self.assertEqual(list(self.session().client.glob('*.webp*')), [])
        self.assertEqual([path.name for path in self.work.iterdir()], ['menu.webp'])

    @unittest.skipUnless(os.path.exists('/usr/bin/sips'), 'needs sips')
    def test_screenshot_as_png(self):
        target = self.work / 'my menu.PNG'
        self.assertEqual(self.json(0, 'screenshot', str(target))['file'], str(target))
        self.assertTrue(target.read_bytes().startswith(b'\x89PNG'))
        self.assertEqual([path.name for path in self.work.iterdir()], ['my menu.PNG'])

    def test_screenshot_keeps_the_old_file_without_a_new_image(self):
        target = self.work / 'menu.png'
        target.write_bytes(b'old')
        for program in ('/usr/bin/false', '/usr/bin/true', str(self.temporary / 'absent')):
            with self.subTest(program):
                self.patch('SIPS', program)
                self.assertIn('PNG', self.json(1, 'screenshot', 'menu.png')['error'])
                self.assertEqual(target.read_bytes(), b'old')
                self.assertEqual([path.name for path in self.work.iterdir()], ['menu.png'])
        self.expect(0, 'stop')
        self.json(3, 'screenshot', 'menu.png')
        self.assertEqual(target.read_bytes(), b'old')

    def test_screenshot_target_is_checked_before_the_game_is_asked(self):
        count = len(self.received())
        (self.work / 'folder.webp').mkdir()
        for target in ('missing/menu.webp', 'folder.webp', 'menu.jpg', 'menu'):
            with self.subTest(target):
                self.json(1, 'screenshot', target)
        self.assertEqual(len(self.received()), count)

    def test_batch_from_standard_input(self):
        lines = '# a comment\n\n  run echo "a  b"\nmenu vgui_click #12 text=Q\\&A\nscreenshot "a b.webp"\nshow\nhide\n'
        output, errors = self.expect(0, 'batch', '-', stdin=lines)
        self.assertEqual(errors, '')
        self.assertIn('echo "a  b"\n', output)
        self.assertIn('ok click #12 text=Q\\&A\n', output)
        self.assertTrue((self.work / 'a b.webp').exists())
        self.assertIn('auto_run echo "a  b"', self.received())
        self.assertIn('vgui_click #12 text=Q\\&A', self.received())
        report = self.json(0, 'batch', '-', stdin=lines)
        self.assertEqual([result['line'] for result in report['results']], [3, 4, 5, 6, 7])
        self.assertEqual(report['results'][0]['output'], 'echo "a  b"')

    def test_batch_stops_at_the_first_failure(self):
        (self.work / 'steps.txt').write_bytes(b'run a\r\nmenu vgui_clik x\r\nrun never\r\n')
        output, errors = self.expect(1, 'batch', 'steps.txt')
        self.assertEqual(output, 'a\n')
        self.assertIn('line 2: ', errors)
        self.assertNotIn('auto_run never', self.received())
        report = self.json(1, 'batch', 'steps.txt')
        self.assertEqual(report['line'], 2)
        self.assertEqual([result['output'] for result in report['results']], ['a'])

    def test_batch_refuses_bad_lines(self):
        for line in ('start', 'stop', 'batch x', 'run', 'screenshot', 'screenshot a.webp b.webp', 'screenshot "a',
                     'show now'):
            with self.subTest(line):
                report = self.json(1, 'batch', '-', stdin=f'run a\n{line}\n')
                self.assertEqual(report['line'], 2)
                self.assertIn('line 2: ', report['error'])
        self.json(1, 'batch', 'missing.txt')
        self.assertTrue(self.session().alive())


class SessionCommandTests(CliTestCase):
    def test_not_running(self):
        for arguments in (('run', 'x'), ('menu', 'vgui_dump'), ('show',), ('screenshot', 'a.webp'), ('stop',)):
            with self.subTest(arguments):
                self.assertIn('not running', self.json(3, *arguments)['error'])
        self.assertFalse(self.session().directory.exists())

    def test_stop_and_stop_all(self):
        for name in ('a', 'b', 'c'):
            self.expect(0, 'start', '--session', name)
        self.assertEqual(self.json(0, '--session', 'a', 'run', 'first')['output'], 'first')
        self.assertEqual(self.json(0, 'run', '--session', 'b', 'second')['output'], 'second')
        self.assertEqual(self.json(0, 'stop', '--session', 'a')['stopped'], ['a'])
        self.assertFalse(self.session('a').alive())
        self.assertTrue(self.session('b').alive())
        self.json(1, 'stop', '--all', '--session', 'b')
        self.assertEqual(self.json(0, 'stop', '--all')['stopped'], ['b', 'c'])
        self.assertFalse(any(session.alive() for session in Session.all(self.root)))
        self.assertEqual(self.json(0, 'stop', '--all')['stopped'], [])

    def make_foreign(self):
        """What is under the root and is no session, as earlier manual checks left it."""
        (self.root / 'manual' / 'client').mkdir(parents=True)
        (self.root / 'manual' / 'user').mkdir()
        (self.root / 'loose.log').write_bytes(b'x')
        (self.root / 'evidence').mkdir()
        (self.root / 'evidence' / 'shot.png').write_bytes(b'x')
        outside = self.temporary / 'outside'
        outside.mkdir()
        (outside / 'session.json').write_bytes(b'{}')
        (self.root / 'link').symlink_to(outside)
        return ['evidence', 'link', 'loose.log', 'manual']

    def left(self):
        return sorted(path.name for path in self.root.iterdir() if path.name != '.lock')

    def test_list_removes_records_of_dead_sessions(self):
        self.assertEqual(self.json(0, 'list')['sessions'], [])
        self.expect(0, 'start', '--session', 'run')
        self.expect(0, 'start', '--session', 'done')
        self.expect(0, 'stop', '--session', 'done')
        self.make_foreign()
        sessions = self.json(0, 'list')['sessions']
        self.assertEqual([(entry['name'], entry['state']) for entry in sessions],
                         [('done', 'stopped'), ('run', 'running')])
        self.assertFalse(self.session('done').record.exists())
        self.assertTrue(self.session('done').console.exists())
        self.assertTrue(self.session('run').record.exists())
        output, _ = self.expect(0, 'list')
        self.assertIn('run', output)
        self.assertNotIn('done', output)
        self.assertTrue((self.temporary / 'outside' / 'session.json').exists())

    def test_clean(self):
        self.expect(0, 'clean')
        self.expect(0, 'start', '--session', 'run')
        self.expect(0, 'start', '--session', 'listed')
        self.expect(0, 'start', '--session', 'kept')
        for name in ('listed', 'kept'):
            self.expect(0, 'stop', '--session', name)
        foreign = self.make_foreign()
        # A start that failed before the game ran leaves no record.
        (self.game / 'hl').write_bytes(b'not a program')
        self.json(1, 'start', '--session', 'failed')
        self.assertEqual(self.json(0, 'clean', '--session', 'listed')['deleted'], ['listed'])
        self.assertEqual(self.left(), sorted(foreign + ['failed', 'kept', 'run']))
        self.expect(0, 'list')
        report = self.json(0, 'clean')
        self.assertEqual((report['deleted'], report['running']), (['failed', 'kept'], ['run']))
        self.assertEqual(self.left(), sorted(foreign + ['run']))
        self.assertTrue(self.session('run').alive())
        self.assertIn('is running', self.json(1, 'clean', '--session', 'run')['error'])
        for name in ('manual', 'link', 'absent'):
            with self.subTest(name):
                self.json(1, 'clean', '--session', name)
        self.assertEqual(self.left(), sorted(foreign + ['run']))
        self.assertTrue((self.temporary / 'outside' / 'session.json').exists())


class FailureTests(CliTestCase):
    def test_clean_reports_what_it_deleted_before_a_failure(self):
        for name in ('a', 'b'):
            self.expect(0, 'start', '--session', name)
        self.expect(0, 'stop', '--all')
        remove = shutil.rmtree

        def fails_for_b(path, *arguments, **options):
            if Path(path).name == 'b':
                raise PermissionError(13, 'Permission denied', str(path))
            remove(path, *arguments, **options)

        with mock.patch.object(shutil, 'rmtree', fails_for_b):
            report = self.json(1, 'clean')
            self.assertIn('Permission denied', report['error'])
            self.assertEqual(report['deleted'], ['a'])
            self.expect(0, 'start', '--session', 'a')
            self.expect(0, 'stop', '--session', 'a')
            output, errors = self.expect(1, 'clean')
        self.assertEqual(output, 'deleted session a\n')
        self.assertIn('Permission denied', errors)

    def test_unexpected_error_is_still_one_object(self):
        with mock.patch.object(cli, 'find_runtime', side_effect=RuntimeError('surprise')):
            self.assertIn('surprise', self.json(1, 'start')['error'])
            output, errors = self.expect(1, 'start')
        self.assertEqual(output, '')
        self.assertEqual(errors, 'error: unexpected RuntimeError: surprise\n')


class UsageTests(CliTestCase):
    def test_usage_errors_exit_with_1(self):
        for arguments in ((), ('nothing',), ('start', '--size'), ('batch',), ('list', '--unknown')):
            with self.subTest(arguments):
                output, errors = self.expect(1, *arguments)
                self.assertEqual(output, '')
                self.assertIn('usage:', errors)
        self.json(1, 'nothing')
        self.assertIn('start', self.expect(0, '--help')[0])


class ScriptTests(CliTestCase):
    """The entry point as a separate process, from a copy of the tool in the temporary repository."""

    def setUp(self):
        super().setUp()
        shutil.copytree(TOOLS / 'playtest', self.repository / 'tools' / 'playtest',
                        ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copy(TOOLS / 'playtest.py', self.repository / 'tools' / 'playtest.py')

    def script(self, *arguments):
        process = subprocess.Popen([sys.executable, str(self.repository / 'tools' / 'playtest.py'), *arguments],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                   # Tests that run in the background of a shell inherit an ignored Ctrl-C.
                                   preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        return process

    def starting(self):
        """A start that waits for a menu that does not come."""
        self.mode('no-menu')
        process = self.script('--json', 'start')
        deadline = time.monotonic() + WAIT_SECONDS
        while not (self.session().record.exists()
                   and any(line.startswith('vgui_waitfor ') for line in self.received())):
            self.assertLess(time.monotonic(), deadline)
            time.sleep(0.01)
        return process

    def test_runs_from_another_folder(self):
        process = self.script('list')
        output, errors = process.communicate(timeout=WAIT_SECONDS)
        self.assertEqual((process.returncode, output, errors), (0, 'no sessions\n', ''))

    def test_interrupted_start_leaves_no_game(self):
        for number in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(number):
                shutil.rmtree(self.root, ignore_errors=True)
                process = self.starting()
                pid = json.loads(self.session().record.read_bytes())['pid']
                process.send_signal(number)
                output, errors = process.communicate(timeout=WAIT_SECONDS)
                self.assertEqual(process.returncode, 1, output + errors)
                self.assertIn('interrupted', json.loads(output)['error'])
                self.assertFalse(self.session().alive())
                state = session_module._process_info(pid)[0]
                self.assertTrue(not state or state.startswith('Z'), state)

    def patched(self, patches, *arguments):
        """The tool in its own process group, as under a terminal, with names of its modules changed."""
        tools = self.repository / 'tools'
        code = ('import os, signal, sys\n'
                f'sys.path.insert(0, {str(tools)!r})\n'
                'from playtest import cli, session\n'
                f'{patches}\n'
                # What the tool puts back when it has finished must not end it on a late Ctrl-C.
                'signal.signal(signal.SIGINT, lambda *ignored: None)\n'
                'status = cli.main(sys.argv[1:])\n'
                'sys.stdout.flush()\n'
                # Without the shutdown of the interpreter, which restores the default and would let one end it.
                'os._exit(status)\n')
        process = subprocess.Popen([sys.executable, '-c', code, *arguments], stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, start_new_session=True)
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        return process

    def await_path(self, found):
        deadline = time.monotonic() + WAIT_SECONDS
        while not found():
            self.assertLess(time.monotonic(), deadline)
            time.sleep(0.005)

    def interrupted(self, process):
        output, errors = process.communicate(timeout=WAIT_SECONDS)
        self.assertEqual(process.returncode, 1, output + errors)
        self.assertIn('interrupted', json.loads(output)['error'])
        self.assertFalse(self.session().alive())

    def test_repeated_interrupts_leave_no_hung_game(self):
        self.mode('hang')
        for attempt in range(3):
            with self.subTest(attempt):
                shutil.rmtree(self.root, ignore_errors=True)
                process = self.patched('cli.STOP_GRACE = 0.3', '--json', 'start')
                self.await_path(self.client_file('received.log').exists)
                deadline = time.monotonic() + WAIT_SECONDS
                while process.poll() is None and time.monotonic() < deadline:
                    try:
                        os.killpg(process.pid, signal.SIGINT)
                    except (PermissionError, ProcessLookupError):
                        break  # It has just ended; macOS says the first of these for a group of only a zombie.
                    time.sleep(0.003)
                self.interrupted(process)

    def test_interrupt_while_the_launch_looks_at_its_process(self):
        looked = self.temporary / 'looked'
        program = self.temporary / 'ps'
        program.write_text(f'#!/bin/sh\nif [ ! -e {looked} ]; then /usr/bin/touch {looked}; /bin/sleep 0.5; fi\n'
                           'exec /bin/ps "$@"\n')
        program.chmod(0o755)
        self.mode('no-menu')
        process = self.patched(f'session.PS = {str(program)!r}', '--json', 'start')
        self.await_path(looked.exists)
        os.killpg(process.pid, signal.SIGINT)
        self.interrupted(process)

    def test_stop_during_start(self):
        process = self.starting()
        self.expect(0, 'stop')
        output, errors = process.communicate(timeout=WAIT_SECONDS)
        self.assertEqual(process.returncode, 3, output + errors)
        self.assertFalse(self.session().alive())


class RootTests(CliTestCase):
    """CSE_PLAYTEST_ROOT, which the self-test sets, and what clean deletes."""

    def test_the_root_of_a_self_test(self):
        root = self.repository / 'build' / 'playtest-selftest' / 'one'
        os.environ['CSE_PLAYTEST_ROOT'] = str(root)
        self.expect(0, 'start')
        self.assertTrue((root / 'default' / 'session.json').is_file())
        self.expect(0, 'stop')

    def test_other_roots_are_refused(self):
        inside = self.repository / 'build' / 'playtest-selftest'
        inside.mkdir(parents=True)
        outside = self.temporary / 'scratch'
        kept = outside / 'project' / 'session.json'
        kept.parent.mkdir(parents=True)
        kept.write_text('{}', encoding='utf-8')
        (inside / 'link').symlink_to(outside)
        for value in (str(outside), 'build/playtest-selftest/one', str(inside), str(inside / 'link'),
                      str(inside / '..' / 'playtest')):
            with self.subTest(value):
                os.environ['CSE_PLAYTEST_ROOT'] = value
                for command in ('start', 'clean', 'list'):
                    self.assertIn('CSE_PLAYTEST_ROOT', self.json(1, command)['error'])
                self.assertTrue(kept.is_file())

    def test_clean_keeps_folders_that_other_programs_recorded(self):
        records = ({}, {'pid': 5}, {'pid': 5, 'started': None, 'runtime': 'hl', 'created': 1.0, 'user': 'x'},
                   {'pid': 'x', 'started': None, 'runtime': 'hl', 'created': 1.0}, [1])
        for number, record in enumerate(records):
            folder = self.root / f'foreign-{number}'
            folder.mkdir(parents=True)
            (folder / 'session.json').write_text(json.dumps(record), encoding='utf-8')
            (folder / 'lock').write_bytes(b'')
        output, _ = self.expect(0, 'clean')
        self.assertEqual(output, 'nothing to clean\n')
        self.expect(1, '--session', 'foreign-0', 'clean')
        self.assertEqual(len(list(self.root.glob('foreign-*'))), len(records))
        self.expect(0, 'start')
        self.expect(0, 'stop')
        self.assertEqual(self.json(0, 'clean')['deleted'], ['default'])


if __name__ == '__main__':
    unittest.main()
