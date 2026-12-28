"""Check when the self-play loop starts and stops its servers, with stand-ins for them."""
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import signal
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_rl_loop as loop  # noqa: E402

SECONDS = 180.0
SERVERS = 4
# What starting a server takes of the stand-in clock.
START_COST = 0.25


class Clock:
    """Time that passes only when somebody sleeps; interrupt_at has a sleep over that moment interrupted."""

    def __init__(self, interrupt_at=None):
        self.now = 1000.0
        self.interrupt_at = interrupt_at

    def time(self):
        return self.now

    monotonic = time

    def sleep(self, seconds):
        if seconds < 0:
            raise ValueError('sleep length must be non-negative')
        if self.interrupt_at is not None and self.now + seconds > self.interrupt_at:
            self.now, self.interrupt_at = self.interrupt_at, None
            raise KeyboardInterrupt
        self.now += seconds


class Server:
    """A process that ends when asked to, or by itself after lifetime seconds."""

    def __init__(self, clock, lifetime=None):
        clock.now += START_COST
        self.clock = clock
        self.started = clock.now
        self.lifetime = lifetime
        self.signals = []
        self.waited = False
        self.killed = False

    def poll(self):
        ended = self.lifetime is not None and self.clock.now >= self.started + self.lifetime
        return 0 if self.waited or ended else None

    def send_signal(self, number):
        self.signals.append((number, self.clock.now))

    def wait(self, timeout=None):
        if not self.signals and not self.killed and self.poll() is None:
            raise AssertionError('waits for a server that nobody asked to stop')
        self.waited = True
        return 0

    def kill(self):
        self.killed = True

    def played(self):
        return self.signals[0][1] - self.started


class LoopTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / 'cstrike/botbrain').mkdir(parents=True)
        (self.root / 'cstrike/eval.cfg').write_text('bot_quota 10\n')
        (self.root / 'model').write_bytes(b'model')
        self.folder = self.root / 'iter-0'
        self.folder.mkdir()
        self.servers = []
        self.lines = []

    def play(self, pause, clock=None, lifetimes=None, frozen=()):
        """frozen: which starts, counted from 0, give a server that never opens its recording."""
        self.clock = clock or Clock()

        def start(server, port, config, *rest):
            if len(self.servers) not in frozen:
                (self.folder / f's{port - 27100}-de_dust2-0.bbroll').write_bytes(b'')
            self.servers.append(Server(self.clock, (lifetimes or {}).get(len(self.servers))))
            return self.servers[-1]

        args = types.SimpleNamespace(server=str(self.root), config='eval.cfg', servers=SERVERS, base_port=27100,
                                     maps=['de_dust2'], seconds=SECONDS, timescale=2.0, max_players=12,
                                     start_pause=pause)
        with mock.patch.object(loop, 'start_server', start), mock.patch.object(loop, 'time', self.clock):
            return loop.play(args, 0, self.root / 'model', self.folder, self.lines.append)

    def test_servers_start_one_after_another_and_each_plays_in_full(self):
        pause = 5.0
        begin = 1000.0
        self.play(pause)
        self.assertEqual(len(self.servers), SERVERS)
        for before, after in zip(self.servers, self.servers[1:]):
            self.assertEqual(after.started - before.started, pause + START_COST)
        for server in self.servers:
            self.assertEqual(server.played(), SECONDS)
            # A second signal could end a server that still writes its rollout.
            self.assertEqual([number for number, _ in server.signals], [signal.SIGTERM])
            self.assertTrue(server.waited)
        self.assertEqual(self.clock.now - begin, SECONDS + (SERVERS - 1) * pause + SERVERS * START_COST)

    def test_without_a_pause_nobody_waits_between_starts(self):
        self.play(0.0)
        for before, after in zip(self.servers, self.servers[1:]):
            self.assertEqual(after.started - before.started, START_COST)
        self.assertEqual([server.played() for server in self.servers], [SECONDS] * SERVERS)

    def test_a_stop_during_the_pauses_ends_the_servers_that_run(self):
        # In the pause before the third server.
        with self.assertRaises(KeyboardInterrupt):
            self.play(5.0, Clock(interrupt_at=1007.0))
        self.assertEqual(len(self.servers), 2)
        for server in self.servers:
            self.assertEqual(server.signals, [(signal.SIGTERM, 1007.0)])
            self.assertTrue(server.waited)
        self.assertFalse((self.root / 'cstrike/botbrain/rl-0.bbmodel').exists())

    def test_a_stop_while_servers_end_signals_nobody_twice(self):
        # The first server has been asked to stop, the others have not.
        with self.assertRaises(KeyboardInterrupt):
            self.play(5.0, Clock(interrupt_at=1000.0 + START_COST + SECONDS + 1.0))
        self.assertEqual([len(server.signals) for server in self.servers], [1] * SERVERS)
        self.assertTrue(all(server.waited for server in self.servers))

    def test_servers_that_ended_early_are_named(self):
        self.play(5.0, lifetimes={2: 60.0})
        self.assertEqual(self.servers[2].signals, [])
        self.assertTrue(any('servers [2] exited early' in line for line in self.lines), self.lines)

    def test_a_server_that_records_nothing_is_started_again(self):
        rollouts = self.play(5.0, frozen={1})
        self.assertEqual(len(self.servers), SERVERS + 1)
        frozen, again = self.servers[1], self.servers[SERVERS]
        self.assertTrue(frozen.killed and frozen.waited)
        self.assertEqual(frozen.signals, [])
        self.assertGreaterEqual(again.started - frozen.started, loop.START_SECONDS)
        # Nobody plays longer or shorter for it.
        for server in [self.servers[0], *self.servers[2:]]:
            self.assertEqual(server.played(), SECONDS)
            self.assertEqual(len(server.signals), 1)
        self.assertEqual(len(rollouts), SERVERS)
        self.assertTrue(any('server 1 recorded nothing' in line for line in self.lines), self.lines)

    def test_a_server_is_started_again_only_once(self):
        self.play(5.0, frozen={1, SERVERS})
        self.assertEqual(len(self.servers), SERVERS + 1)
        self.assertEqual(self.servers[SERVERS].played(), SECONDS)

    def test_a_server_that_ends_before_it_records_is_started_again(self):
        self.play(5.0, lifetimes={0: 1.0}, frozen={0})
        self.assertEqual(len(self.servers), SERVERS + 1)
        self.assertFalse(any('exited early' in line for line in self.lines), self.lines)

    def test_a_stop_after_a_new_start_ends_it_too(self):
        with self.assertRaises(KeyboardInterrupt):
            self.play(5.0, Clock(interrupt_at=1100.0), frozen={1})
        for server in self.servers[:1] + self.servers[2:]:
            self.assertEqual(server.signals, [(signal.SIGTERM, 1100.0)])
        self.assertTrue(all(server.waited for server in self.servers))

    def options(self, *extra):
        """What play gets for these options."""
        with mock.patch.object(loop, 'play', return_value=[]) as play, redirect_stdout(io.StringIO()):
            loop.main(['--server', str(self.root), '--config', 'eval.cfg', '--model', str(self.root / 'model'),
                       '--work', str(self.root / 'work'), '--servers', str(SERVERS), *extra])
        return play.call_args.args[0]

    def test_the_option(self):
        self.assertEqual(self.options().start_pause, 0.0)
        self.assertEqual(self.options('--start-pause', '5').start_pause, 5.0)
        # The first server would have to stop before the last one starts.
        for refused in ('-1', 'nan', 'inf', '60'):
            with self.subTest(refused), redirect_stderr(io.StringIO()) as errors:
                with self.assertRaises(SystemExit):
                    self.options(f'--start-pause={refused}')
                self.assertIn('--start-pause', errors.getvalue())


if __name__ == '__main__':
    unittest.main()
