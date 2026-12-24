"""Session folders and the game processes recorded in them.

A session folder holds session.json (the process), lock, client/ (the -automation folder), user/ (the player's
folder) and console.log (what the process printed). Sessions need macOS or another Unix.
"""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import threading
import time
import uuid

try:
    import fcntl
except ImportError:  # Windows: the module still imports, and locking reports that it is not supported.
    fcntl = None

EXIT_FAILED = 1
EXIT_TIMEOUT = 2
EXIT_NOT_RUNNING = 3

INBOX_NAME = 'commands.cfg'
RESULTS_NAME = 'results.log'
HEARTBEAT_NAME = 'heartbeat'
RECORD_NAME = 'session.json'
# Session names become folder names.
NAME_PATTERN = re.compile(r'[A-Za-z0-9_-][A-Za-z0-9._-]{0,63}')
POLL_SECONDS = 0.02
# A game without a heartbeat for this long is not responding. A map load blocks frames for a while.
RESPONSE_LIMIT_SECONDS = 120.0
STOP_GRACE_SECONDS = 10.0
# The system ends a killed process soon, unless it is stuck in the kernel.
KILL_SECONDS = 5.0
LAUNCH_LOCK_SECONDS = 10.0
TAIL_BYTES = 64 * 1024

# Processes launched by this Python process, by ID. Polling them reaps those that have ended.
_children = {}
# The locks that this thread holds, so that holding one twice does not wait for itself.
_held = threading.local()


class PlaytestError(Exception):
    """A failure with the exit status of the tool: 1 failed, 2 timeout, 3 not running or not responding.

    results holds the results of the commands before the one that failed, and failure the result of that command
    when the game gave one.
    """

    def __init__(self, message, exit_status=EXIT_FAILED, results=(), failure=None):
        super().__init__(message)
        self.exit_status = exit_status
        self.results = list(results)
        self.failure = failure


def write_atomically(path, content):
    """Writes under a temporary name first, so that a reader never sees half a file."""
    staging = path.with_name(f'{path.name}.{uuid.uuid4().hex[:8]}.tmp')
    staging.write_bytes(content)
    os.replace(staging, path)


def read_tail(path):
    """The end of a text file that another process writes; empty when there is none."""
    try:
        with path.open('rb') as stream:
            stream.seek(max(0, stream.seek(0, os.SEEK_END) - TAIL_BYTES))
            return stream.read().decode('utf-8', errors='replace')
    except OSError:
        return ''


def _start_time(pid):
    """When the process started, as ps prints it; None when it is not running."""
    try:
        # A fixed locale and time zone, so that every run of the tool reads the same text.
        output = subprocess.run(['/bin/ps', '-o', 'stat=,lstart=', '-p', str(pid)], capture_output=True, text=True,
                                env={'LC_ALL': 'C', 'TZ': 'UTC0'}).stdout
    except OSError:
        return None
    state, _, started = output.strip().partition(' ')
    # A zombie has ended and only waits for its parent.
    if not state or state.startswith('Z'):
        return None
    return started.strip()


def _runs(record):
    """Whether the process of the record still runs: its ID and its start time both match."""
    running = _start_time(record['pid']) == record['started']
    # After asking ps, so that a child it has just seen ended is reaped.
    child = _children.get(record['pid'])
    if child is not None:
        child.poll()
    return running


def _ended(record, timeout):
    deadline = time.monotonic() + timeout
    while _runs(record):
        if time.monotonic() >= deadline:
            return False
        time.sleep(POLL_SECONDS)
    return True


class Session:
    def __init__(self, root, name, crash_reports=None):
        if not NAME_PATTERN.fullmatch(name):
            raise PlaytestError(f'bad session name {name!r}: use at most 64 letters, digits, "-", "_" and ".", '
                                'not starting with a dot')
        self.name = name
        self.directory = Path(root) / name
        self.client = self.directory / 'client'
        self.user = self.directory / 'user'
        self.console = self.directory / 'console.log'
        self.record = self.directory / RECORD_NAME
        self.crash_reports = Path(crash_reports or Path.home() / 'Library' / 'Logs' / 'DiagnosticReports')

    @classmethod
    def all(cls, root):
        try:
            names = sorted(entry.name for entry in Path(root).iterdir() if entry.is_dir())
        except OSError:
            return []
        return [cls(root, name) for name in names if NAME_PATTERN.fullmatch(name)]

    @contextmanager
    def lock(self, timeout):
        """Keeps other commands off this session. A thread that already holds the lock may take it again."""
        if fcntl is None:
            raise PlaytestError('playtest sessions are not supported on this system')
        held = _held.__dict__.setdefault('paths', set())
        path = os.path.abspath(self.directory / 'lock')
        if path in held:
            yield
            return
        deadline = time.monotonic() + timeout
        self.directory.mkdir(parents=True, exist_ok=True)
        with open(path, 'ab') as stream:
            while True:
                try:
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except BlockingIOError:
                    if time.monotonic() >= deadline:
                        raise PlaytestError(f'timed out after {timeout:g}s waiting for another command on session '
                                            f'{self.name}', EXIT_TIMEOUT) from None
                    time.sleep(POLL_SECONDS)
            held.add(path)
            try:
                yield
            finally:
                held.discard(path)
                # Closing the file releases the lock.

    def launch(self, arguments, environment):
        """Starts the program in arguments[0], with environment added to that of this process."""
        with self.lock(LAUNCH_LOCK_SECONDS):
            if self.alive():
                raise PlaytestError(f'session {self.name} is already running')
            self.client.mkdir(exist_ok=True)
            self.user.mkdir(exist_ok=True)
            # What an earlier game of this session left must not be taken for the new one's.
            for name in (INBOX_NAME, RESULTS_NAME, HEARTBEAT_NAME):
                (self.client / name).unlink(missing_ok=True)
            created = time.time()
            try:
                with self.console.open('wb') as output:
                    # Its own process session, so that closing the terminal does not end the game.
                    process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL, stdout=output,
                                               stderr=subprocess.STDOUT, env={**os.environ, **environment},
                                               start_new_session=True)
            except OSError as error:
                raise PlaytestError(f'cannot start {arguments[0]}: {error}') from None
            _children[process.pid] = process
            try:
                record = {'pid': process.pid, 'started': _start_time(process.pid), 'runtime': str(arguments[0]),
                          'created': created}
                write_atomically(self.record, json.dumps(record).encode('utf-8'))
            except BaseException:
                # Without a record nothing could stop it later.
                process.kill()
                process.wait()
                raise

    def _read_record(self):
        try:
            record = json.loads(self.record.read_bytes())
            pid, started, created = record['pid'], record['started'], record['created']
        except (OSError, ValueError, TypeError, KeyError):
            return None
        # A process ID of 0 or below would name a group of processes.
        if type(pid) is not int or pid <= 1 or not isinstance(started, str) or not isinstance(created, (int, float)):
            return None
        return record

    def alive(self):
        record = self._read_record()
        return record is not None and _runs(record)

    def responding(self, limit=RESPONSE_LIMIT_SECONDS):
        """Whether the game ran a frame in the last limit seconds, or was launched in them and has run none."""
        record = self._read_record()
        if record is None:
            return False
        last = record['created']
        try:
            last = max(last, (self.client / HEARTBEAT_NAME).stat().st_mtime)
        except OSError:
            pass
        return time.time() - last <= limit

    def stop(self, grace=STOP_GRACE_SECONDS):
        """Asks the game to quit, then ends it by force. Signals only the process recorded when it was called."""
        record = self._read_record()
        if record is None or not _runs(record):
            return
        pid = record['pid']
        try:
            write_atomically(self.client / INBOX_NAME, b'quit\n')
        except OSError:
            pass  # The signals below still work.
        if _ended(record, grace):
            return
        for number, wait in ((signal.SIGTERM, grace), (signal.SIGKILL, KILL_SECONDS)):
            # Checked again before each signal: the ID may have passed to another program.
            if not _runs(record):
                return
            try:
                os.kill(pid, number)
            except ProcessLookupError:
                return
            if _ended(record, wait):
                return
        raise PlaytestError(f'process {pid} of session {self.name} does not end', EXIT_NOT_RUNNING)

    def console_tail(self, lines=20):
        return '\n'.join(read_tail(self.console).splitlines()[-lines:]) if lines > 0 else ''

    def crash_report(self, wait):
        """The crash report of the ended game, or None. The system takes a few seconds to write one.

        None without waiting when the game is known to have exited normally.
        """
        record = self._read_record()
        if record is None:
            return None
        child = _children.get(record['pid'])
        if child is not None and child.poll() == 0:
            return None
        names_process = re.compile(rb'"pid"\s*:\s*%d\b' % record['pid'])
        deadline = time.monotonic() + wait
        while True:
            reports = []
            for path in self.crash_reports.glob('hl-*.ips'):
                try:
                    modified = path.stat().st_mtime
                    # File times are coarser than the launch time.
                    if modified >= record['created'] - 1 and names_process.search(path.read_bytes()):
                        reports.append((modified, path))
                except OSError:
                    pass
            if reports:
                return max(reports)[1]
            if time.monotonic() >= deadline:
                return None
            time.sleep(POLL_SECONDS)
