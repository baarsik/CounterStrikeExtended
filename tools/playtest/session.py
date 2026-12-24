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
CONSOLE_NAME = 'console.log'
# What session.json holds; stopped is added by stop.
RECORD_FIELDS = frozenset(('pid', 'started', 'runtime', 'created'))
# The logs of this many earlier games stay beside the current ones, as console.1.log (the newest) and so on.
KEPT_LOGS = 5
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
PS = '/bin/ps'
# A game whose last heartbeat is older than this ended long ago: its crash report is there or never comes.
RECENT_SECONDS = 30.0
# A quit that another command's batch has replaced is written again.
QUIT_REPEAT_SECONDS = 0.5
QUIT_BATCH = b'quit\n'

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
    try:
        staging.write_bytes(content)
        os.replace(staging, path)
    except OSError as error:
        # A full disk, for one, comes without the name of the file.
        error.filename = error.filename or str(path)
        try:
            staging.unlink()
        except OSError:
            pass
        raise


def _rotate(log):
    """Moves a log out of the way of the next game, and those of earlier games one place further."""
    if not log.exists():
        return
    places = [log] + [log.with_name(f'{log.stem}.{age}{log.suffix}') for age in range(1, KEPT_LOGS + 1)]
    # From the oldest, so that each move replaces a log that has already moved on, or the one to drop.
    for older, newer in zip(places[:0:-1], places[-2::-1]):
        if newer.exists():
            os.replace(newer, older)


def folder_error(name, path, error, **details):
    """The PlaytestError for an OSError from a session's files."""
    return PlaytestError(f'cannot use session {name}: {error.filename or path}: {error.strerror or error}', **details)


def read_tail(path):
    """The end of a text file that another process writes; empty when there is none."""
    try:
        with path.open('rb') as stream:
            stream.seek(max(0, stream.seek(0, os.SEEK_END) - TAIL_BYTES))
            return stream.read().decode('utf-8', errors='replace')
    except OSError:
        return ''


def _process_info(pid):
    """The state and the start time of a process as ps prints them; two empty strings when there is none."""
    try:
        # A fixed locale and time zone, so that every run of the tool reads the same text. Its own process session,
        # so that Ctrl-C in the terminal does not end it and leave the question unanswered.
        ps = subprocess.run([PS, '-o', 'stat=,lstart=', '-p', str(pid)], capture_output=True, text=True,
                            env={'LC_ALL': 'C', 'TZ': 'UTC0'}, start_new_session=True)
    except OSError as error:
        raise PlaytestError(f'cannot check process {pid}: {PS}: {error.strerror or error}') from None
    # ps exits with 1 and says nothing when there is no such process. Anything else is not an answer.
    if ps.returncode not in (0, 1) or (ps.returncode == 1 and ps.stderr.strip()):
        raise PlaytestError(f'cannot check process {pid}: {PS} exited with {ps.returncode}: {ps.stderr.strip()}')
    state, _, started = ps.stdout.strip().partition(' ')
    return state, started.strip()


def _runs(record):
    """Whether the process of the record still runs: its ID and its start time both match."""
    running = False
    if record['started'] is not None:
        state, started = _process_info(record['pid'])
        # A zombie has ended and only waits for its parent.
        running = bool(state) and not state.startswith('Z') and started == record['started']
    # After asking ps, so that a child it has just seen ended is reaped.
    child = _children.get(record['pid'])
    if child is not None:
        child.poll()
    return running


def _still_runs(record):
    """_runs, asked a second time when the first check fails, so that one failure does not abandon a game."""
    try:
        return _runs(record)
    except PlaytestError:
        time.sleep(POLL_SECONDS)
        return _runs(record)


def _ended(record, timeout, repeat=None):
    """Waits for the process to end, calling repeat now and then."""
    deadline = time.monotonic() + timeout
    next_repeat = time.monotonic() + QUIT_REPEAT_SECONDS
    while _still_runs(record):
        now = time.monotonic()
        if now >= deadline:
            return False
        if repeat and now >= next_repeat:
            next_repeat = now + QUIT_REPEAT_SECONDS
            repeat()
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
        self.console = self.directory / CONSOLE_NAME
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
        try:
            self.directory.mkdir(parents=True, exist_ok=True)
            stream = open(path, 'ab')
        except OSError as error:
            raise folder_error(self.name, path, error) from None
        with stream:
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
            try:
                self._launch(arguments, environment)
            except OSError as error:
                raise folder_error(self.name, self.directory, error) from None

    def _launch(self, arguments, environment):
        if self.alive():
            raise PlaytestError(f'session {self.name} is already running')
        self.client.mkdir(exist_ok=True)
        self.user.mkdir(exist_ok=True)
        # What an earlier game of this session left must not be taken for the new one's. Its logs stay.
        _rotate(self.console)
        _rotate(self.client / RESULTS_NAME)
        for name in (INBOX_NAME, HEARTBEAT_NAME):
            (self.client / name).unlink(missing_ok=True)
        created = time.time()
        with self.console.open('wb') as output:
            try:
                # Its own process session, so that closing the terminal does not end the game.
                process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL, stdout=output,
                                           stderr=subprocess.STDOUT, env={**os.environ, **environment},
                                           start_new_session=True)
            except OSError as error:
                raise PlaytestError(f'cannot start {arguments[0]}: {error}') from None
        _children[process.pid] = process
        try:
            # ps names the start time also of a program that has already ended and is not reaped yet. Without one
            # the session counts as not running, and its console and crash report can still be read.
            started = _process_info(process.pid)[1] or None
            record = {'pid': process.pid, 'started': started, 'runtime': str(arguments[0]), 'created': created}
            self._write_record(record)
        except BaseException:
            # Without a record nothing could stop it later.
            process.kill()
            process.wait()
            raise

    def _write_record(self, record):
        write_atomically(self.record, json.dumps(record).encode('utf-8'))

    def _read_record(self):
        try:
            record = json.loads(self.record.read_bytes())
            pid, started, created = record['pid'], record['started'], record['created']
        except (OSError, ValueError, TypeError, KeyError):
            return None
        # A process ID of 0 or below would name a group of processes.
        if (type(pid) is not int or pid <= 1 or not isinstance(started, (str, type(None)))
                or not isinstance(created, (int, float))):
            return None
        return record

    def wrote_record(self):
        """Whether session.json is one that this tool wrote, and not another program's file of that name."""
        record = self._read_record()
        return (record is not None and RECORD_FIELDS <= record.keys() <= RECORD_FIELDS | {'stopped'}
                and isinstance(record['runtime'], str) and isinstance(record.get('stopped', False), bool))

    def alive(self):
        record = self._read_record()
        return record is not None and _runs(record)

    def heartbeat(self):
        """When the game last wrote its heartbeat, or None."""
        try:
            return (self.client / HEARTBEAT_NAME).stat().st_mtime
        except OSError:
            return None

    def _last_sign(self, record):
        """When the game was last known to run: its launch, or a later heartbeat."""
        return max(record['created'], self.heartbeat() or 0)

    def responding(self, limit=RESPONSE_LIMIT_SECONDS):
        """Whether the game ran a frame in the last limit seconds, or was launched in them and has run none.

        It compares file times with the clock, so just after the computer has slept a running game can fail this
        check. A caller that waits should also see the heartbeat stay the same for a while, as send does.
        """
        record = self._read_record()
        return record is not None and time.time() - self._last_sign(record) <= limit

    def stopped(self):
        """Whether stop ended the game."""
        record = self._read_record()
        return record is not None and record.get('stopped') is True

    def _note_stopped(self, record, stopped):
        try:
            self._write_record({**record, 'stopped': stopped})
        except OSError:
            pass  # Only the search for a crash report depends on it.

    def stop(self, grace=STOP_GRACE_SECONDS):
        """Asks the game to quit, then ends it by force. Signals only the process recorded when it was called."""
        record = self._read_record()
        if record is None or not _still_runs(record):
            return
        pid = record['pid']
        inbox = self.client / INBOX_NAME
        # Before the game can end, for another command that is waiting for it.
        self._note_stopped(record, True)

        def ask():
            try:
                if not inbox.exists() or inbox.read_bytes() != QUIT_BATCH:
                    write_atomically(inbox, QUIT_BATCH)
            except OSError:
                pass  # The signals below still work.

        # A command that was about to write may replace the first quit, so it is repeated while the game runs.
        ask()
        if _ended(record, grace, ask):
            return
        for number, wait in ((signal.SIGTERM, grace), (signal.SIGKILL, KILL_SECONDS)):
            # Checked again before each signal: the ID may have passed to another program.
            if not _still_runs(record):
                return
            try:
                os.kill(pid, number)
            except ProcessLookupError:
                return
            if _ended(record, wait):
                return
        self._note_stopped(record, False)
        raise PlaytestError(f'process {pid} of session {self.name} does not end', EXIT_NOT_RUNNING)

    def console_tail(self, lines=20):
        return '\n'.join(read_tail(self.console).splitlines()[-lines:]) if lines > 0 else ''

    def crash_report(self, wait):
        """The crash report of the ended game, or None. The system takes a few seconds to write one.

        None without waiting when stop ended the game or it is known to have exited normally. For a game that ended
        long ago it looks only once.
        """
        record = self._read_record()
        if record is None or record.get('stopped') is True:
            return None
        if time.time() - self._last_sign(record) > RECENT_SECONDS:
            wait = 0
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
