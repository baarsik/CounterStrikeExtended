"""Sessions and the inbox protocol of the playtest tool, against a stand-in game process."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from playtest import PlaytestError, Result, Session, send  # noqa: E402

FAKE_GAME = Path(__file__).resolve().parent / 'fake_game.py'
TIMEOUT = 10.0
GRACE = 0.3
START_SECONDS = 10.0


@unittest.skipIf(sys.platform == 'win32', 'sessions need fcntl and ps')
class SessionTestCase(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name) / 'sessions'
        self.reports = Path(directory.name) / 'reports'
        self.reports.mkdir()

    def session(self, name='one'):
        return Session(self.root, name, crash_reports=self.reports)

    def start(self, mode='answer', name='one'):
        session = self.session(name)
        self.addCleanup(session.stop, GRACE)
        session.launch([sys.executable, str(FAKE_GAME), mode, str(session.client)], {})
        deadline = time.monotonic() + START_SECONDS
        while not (session.client / 'heartbeat').exists():
            self.assertLess(time.monotonic(), deadline, session.console_tail())
            time.sleep(0.01)
        return session

    def failure(self, status, *arguments, **options):
        with self.assertRaises(PlaytestError) as raised:
            send(*arguments, **options)
        self.assertEqual(raised.exception.exit_status, status, str(raised.exception))
        return raised.exception

    def received(self, session):
        log = session.client / 'received.log'
        if not log.exists():
            return []
        return [json.loads(line) for line in log.read_text(encoding='utf-8').splitlines()]

    def pid(self, session):
        return json.loads((session.directory / 'session.json').read_text(encoding='utf-8'))['pid']


class SendTests(SessionTestCase):
    def test_results_in_order(self):
        session = self.start()
        results = send(session, ['auto_run a', 'vgui_dump', 'say hello', 'auto_ping'], TIMEOUT)
        self.assertEqual([result.verb for result in results], ['run', 'dump', 'say', 'ping'])
        self.assertTrue(all(result.ok for result in results))
        self.assertEqual(results[0], Result(True, 'run', {'output': 'a'}, '', []))
        self.assertEqual(results[1].lines, ['#1 Panel "root"', 'ok dump count=1'])
        self.assertEqual(results[2], Result(True, 'say', {}, '', []))
        self.assertEqual(results[3].data, {'pid': self.pid(session)})

    def test_failure_stops_batch(self):
        session = self.start()
        error = self.failure(1, session, ['auto_run a', 'auto_fail no such map', 'auto_run b', 'say never'], TIMEOUT)
        self.assertIn('no such map', str(error))
        self.assertEqual([result.data for result in error.results], [{'output': 'a'}])
        self.assertEqual(error.failure.reason, 'no such map')
        # A console command runs as soon as the game reads it, so it must not be in the batch that failed.
        self.assertNotIn('say never', ''.join(self.received(session)))
        self.assertEqual(send(session, ['auto_run c'], TIMEOUT)[0].data, {'output': 'c'})

    def test_menu_failure_keeps_its_detail_lines(self):
        error = self.failure(1, self.start(), ['vgui_fail ambiguous selector'], TIMEOUT)
        self.assertEqual(error.failure.reason, 'ambiguous selector')
        self.assertEqual(error.failure.lines, ['candidate #2', 'fail click: ambiguous selector'])

    def test_partial_line(self):
        results = send(self.start(), ['auto_split', 'auto_bytes'], TIMEOUT)
        self.assertEqual(results[0].data, {'text': 'za\u017c\u00f3\u0142\u0107'})
        self.assertEqual(results[1].data, {'output': '\ufffd'})

    def test_timeout(self):
        session = self.start()
        error = self.failure(2, session, ['auto_run a', 'auto_stuck 1'], 1.0)
        self.assertIn('auto_stuck 1', str(error))
        self.assertNotIn('auto_run a', str(error))
        self.assertEqual([result.data for result in error.results], [{'output': 'a'}])
        self.assertTrue(session.alive())

    def test_output_of_an_abandoned_command_is_not_taken(self):
        session = self.start('slow')
        self.failure(2, session, ['auto_fail old'], 0.45)
        self.assertEqual(send(session, ['auto_run new'], TIMEOUT)[0].data, {'output': 'new'})

    def test_unread_batch_is_withdrawn(self):
        session = self.start('hang')
        self.failure(2, session, ['auto_run a'], 0.3)
        self.failure(2, session, ['auto_run b'], 0.3)
        self.assertFalse((session.client / 'commands.cfg').exists())

    def test_crash(self):
        session = self.start('crash')
        report = self.reports / 'hl-2026-01-01-000000.ips'
        report.write_text('{"app_name":"hl"}\n{\n  "pid" : %d\n}\n' % self.pid(session))
        other = self.reports / 'hl-2026-01-01-000001.ips'
        other.write_text('{\n  "pid" : %d1\n}\n' % self.pid(session))
        started = time.monotonic()
        error = self.failure(3, session, ['auto_run a'], TIMEOUT)
        self.assertLess(time.monotonic() - started, 2.0)
        self.assertIn('not running', str(error))
        self.assertIn('about to crash', str(error))
        self.assertNotIn('console line 5\n', str(error))
        self.assertIn(str(report), str(error))

    def test_crash_without_report(self):
        session = self.start('crash')
        started = time.monotonic()
        error = self.failure(3, session, ['auto_run a'], TIMEOUT, report_wait=0.3)
        self.assertLess(time.monotonic() - started, 2.0)
        self.assertNotIn('crash report', str(error))

    def test_idle_quit_is_the_reason(self):
        session = self.start()
        started = time.monotonic()
        error = self.failure(3, session, ['auto_idle'], TIMEOUT)
        self.assertIn('automation idle for 5 seconds; quitting', str(error))
        later = self.failure(3, session, ['auto_ping'], TIMEOUT)
        self.assertIn('automation idle for 5 seconds; quitting', str(later))
        self.assertLess(time.monotonic() - started, 2.0)

    def test_never_started_session_is_not_running(self):
        self.failure(3, self.session('absent'), ['auto_ping'], TIMEOUT)
        self.assertEqual(Session.all(self.root), [])

    def test_hang(self):
        session = self.start('hang')
        error = self.failure(3, session, ['auto_run a'], TIMEOUT, response_limit=1.0)
        self.assertIn('not responding', str(error))
        self.assertTrue(session.alive())
        self.assertFalse(session.responding(1.0))
        self.assertTrue(session.responding())

    def test_lock(self):
        session = self.start('slow')
        outcomes = {}

        def work(name):
            try:
                commands = [f'auto_run {name}1', f'auto_run {name}2']
                outcomes[name] = [result.data['output'] for result in send(self.session(), commands, TIMEOUT)]
            except Exception as error:  # Reported by the assertion below.
                outcomes[name] = error

        threads = [threading.Thread(target=work, args=(name,)) for name in ('a', 'b')]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join(2 * TIMEOUT)
        self.assertEqual(outcomes, {'a': ['a1', 'a2'], 'b': ['b1', 'b2']})

    def test_lock_times_out_and_nests(self):
        session = self.start()
        errors = []

        def work():
            try:
                send(self.session(), ['auto_ping'], 0.2)
            except PlaytestError as error:
                errors.append(error.exit_status)

        with session.lock(TIMEOUT):
            thread = threading.Thread(target=work)
            thread.start()
            thread.join(TIMEOUT)
            self.assertTrue(send(session, ['auto_ping'], TIMEOUT)[0].ok)
        self.assertEqual(errors, [2])
        self.assertTrue(send(self.session(), ['auto_ping'], TIMEOUT)[0].ok)

    def test_refused_commands(self):
        session = self.start()
        for command in ('say a;b', 'say a\nquit', 'say a\rquit', 'say "a" ; quit', 'say "a\nb"'):
            with self.subTest(command):
                error = self.failure(1, session, ['auto_run first', command], TIMEOUT)
                self.assertIn('use one command at a time', str(error))
        self.failure(1, session, ['say a\0b'], TIMEOUT)
        self.failure(1, session, ['say \udcff'], TIMEOUT)
        self.assertEqual(self.received(session), [])
        self.assertFalse((session.client / 'commands.cfg').exists())
        send(session, ['say "a;b" \u017c', 'say "c', 'say "d;e"'], TIMEOUT)
        lines = ''.join(self.received(session)).split('\n')
        for command in ('say "a;b" \u017c', 'say "c', 'say "d;e"'):
            self.assertIn(command, lines)

    def test_large_batch(self):
        session = self.start()
        commands = [f'auto_run {number:02}' + 'x' * 500 for number in range(40)]
        results = send(session, commands, TIMEOUT)
        self.assertEqual([result.data['output'][:2] for result in results], [f'{number:02}' for number in range(40)])
        batches = self.received(session)
        self.assertGreater(len(batches), 2)
        self.assertTrue(all(len(batch.encode('utf-8')) <= 8 * 1024 for batch in batches))
        sent = [line for batch in batches for line in batch.splitlines() if not line.startswith('vgui_mark ')]
        self.assertEqual(sent, commands)
        longest = 'auto_run ' + '\u017c' * 507
        self.assertEqual(len(longest.encode('utf-8')), 1023)
        self.assertTrue(send(session, [longest], TIMEOUT)[0].ok)
        count = len(self.received(session))
        self.failure(1, session, ['auto_run a', longest + 'x'], TIMEOUT)
        self.assertEqual(len(self.received(session)), count)

    def test_cancel_does_not_wait_for_the_queue(self):
        session = self.start()
        self.assertTrue(send(session, ['vgui_cancel'], TIMEOUT)[0].ok)
        self.assertEqual(len(self.received(session)), 1)


class SessionTests(SessionTestCase):
    def test_launch_records_the_process(self):
        session = self.start()
        record = json.loads((session.directory / 'session.json').read_text(encoding='utf-8'))
        self.assertEqual(record['runtime'], sys.executable)
        self.assertLessEqual(record['created'], time.time())
        self.assertTrue(record['started'])
        self.assertTrue(session.user.is_dir())
        self.assertEqual(os.getsid(record['pid']), record['pid'])
        self.assertTrue(session.alive())
        self.assertIn('fake game ready', session.console_tail())
        self.assertEqual([other.name for other in Session.all(self.root)], ['one'])
        with self.assertRaises(PlaytestError):
            session.launch([sys.executable, '-c', 'pass'], {})

    def test_a_program_that_cannot_start_is_reported(self):
        with self.assertRaises(PlaytestError) as raised:
            self.session().launch([str(self.root / 'missing')], {})
        self.assertEqual(raised.exception.exit_status, 1)
        self.assertFalse(self.session().alive())

    def test_bad_names_are_refused(self):
        for name in ('', '.', '..', '.hidden', 'a/b', 'a b', '\u017c', 'a' * 65, 'a\n'):
            with self.subTest(name):
                with self.assertRaises(PlaytestError) as raised:
                    Session(self.root, name)
                self.assertEqual(raised.exception.exit_status, 1)
        Session(self.root, 'A-1_b.' + 'c' * 58)

    def test_damaged_record_is_not_alive(self):
        for name, content in (('a', b'{'), ('b', b'[]'), ('c', b'{"pid":"x"}'), ('d', b'\xff'), ('e', None),
                              ('f', b'{"pid":-1,"started":"x","created":1}')):
            (self.root / name).mkdir(parents=True)
            if content is not None:
                (self.root / name / 'session.json').write_bytes(content)
        sessions = Session.all(self.root)
        self.assertEqual([session.name for session in sessions], list('abcdef'))
        for session in sessions:
            self.assertFalse(session.alive())
            self.assertFalse(session.responding())
            self.assertEqual(session.console_tail(), '')
            session.stop(GRACE)

    def test_starting_game_is_judged_by_the_time_since_launch(self):
        session = self.session()
        self.addCleanup(session.stop, GRACE)
        session.launch([sys.executable, '-c', 'import time; time.sleep(30)'], {})
        self.assertTrue(session.responding(5.0))
        time.sleep(0.2)
        self.assertFalse(session.responding(0.1))

    def test_reused_pid(self):
        unrelated = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
        self.addCleanup(unrelated.wait)
        self.addCleanup(unrelated.kill)
        session = self.session()
        session.directory.mkdir(parents=True)
        (session.directory / 'session.json').write_text(json.dumps(
            {'pid': unrelated.pid, 'started': 'Thu Jan  1 00:00:00 1970', 'runtime': 'hl', 'created': time.time()}))
        self.assertFalse(session.alive())
        session.stop(GRACE)
        time.sleep(0.1)
        self.assertIsNone(unrelated.poll())

    def test_stop_quits(self):
        session = self.start()
        session.stop(TIMEOUT)
        self.assertFalse(session.alive())
        self.assertEqual(self.received(session), ['quit\n'])
        session.stop(GRACE)

    def test_stop_ends_a_hung_game(self):
        session = self.start('hang')
        self.failure(2, session, ['auto_ping'], 0.3)
        session.stop(GRACE)
        self.assertFalse(session.alive())

    def test_stop_kills_only_own(self):
        own = self.start('ignore-quit', 'own')
        other = self.start('ignore-quit', 'other')
        own.stop(GRACE)
        self.assertFalse(own.alive())
        self.assertTrue(other.alive())
        self.assertTrue(send(other, ['auto_ping'], TIMEOUT)[0].ok)


if __name__ == '__main__':
    unittest.main()
