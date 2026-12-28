"""The arguments and output of tools/playtest.py.

Each command returns the fields of its --json object and the text it prints without --json. Failures are raised as
PlaytestError, whose exit status becomes that of the tool.
"""
import argparse
from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
import uuid

from .protocol import QUEUED_PREFIXES, REPORT_WAIT_SECONDS, send
from .runtime import DATA_VARIABLE, PROGRAM_NAME, find_game_data, find_runtime
from .selftest import ROOT_FOLDER, ROOT_VARIABLE, SESSIONS as SELFTEST_SESSIONS, run_selftest
from .session import (CONSOLE_NAME, EXIT_FAILED, EXIT_NOT_RUNNING, EXIT_TIMEOUT, LAUNCH_LOCK_SECONDS, POLL_SECONDS,
                      RECORD_NAME, STOP_GRACE_SECONDS, PlaytestError, Session, fcntl)

REPOSITORY = Path(__file__).resolve().parents[2]
DEFAULT_SESSION = 'default'
MAX_SESSIONS = 4
DEFAULT_SIZE = '1280x720'
OPTION_EXAMPLE = '--option=-norenderthread'
SIZE_PATTERN = re.compile(r'([1-9][0-9]{0,4})x([1-9][0-9]{0,4})')
# A game that no command reaches for this long quits by itself.
IDLE_SECONDS = 1800.0
FRAME_LIMIT = 100
# The id of Counter-Strike, by which Steam knows a game it did not start itself.
STEAM_APP = '10'
# The whole start, up to a drawn menu.
START_SECONDS = 120.0
# The menu is found while it is still filling, so start waits for two equal images, but not longer than this.
SETTLE_SECONDS = 10.0
SETTLE_INTERVAL = 0.3
COMMAND_SECONDS = 120.0
REPORT_SECONDS = REPORT_WAIT_SECONDS
STOP_GRACE = STOP_GRACE_SECONDS
# Held while a start chooses and launches its game, and while sessions are listed or removed. No session name starts
# with a dot.
ROOT_LOCK_NAME = '.lock'
ROOT_LOCK_SECONDS = 30.0
LOCK_NAME = 'lock'
# What a session folder holds at its top, besides temporary files. Finder adds .DS_Store to a folder that someone views.
SESSION_ENTRIES = frozenset((LOCK_NAME, 'client', 'user', CONSOLE_NAME, RECORD_NAME, '.DS_Store'))
EARLIER_CONSOLE = re.compile(r'console\.[1-9][0-9]*\.log')
CONFIG_NAME = 'playtest.cfg'
# What exec prints when it does not run the file.
CONFIG_FAILURES = (f"couldn't exec {CONFIG_NAME}", f'exec {CONFIG_NAME}: ', 'exec: not enough space')
CONSOLE_LINES = 20
SIPS = '/usr/bin/sips'
IMAGE_SUFFIXES = ('.webp', '.png')
# The characters that the console skips before a command name.
CONSOLE_SPACES = ''.join(map(chr, range(ord(' ') + 1)))
CONSOLE_SPACE_RUN = re.compile(f'[{re.escape(CONSOLE_SPACES)}]+')
BATCH_LINE = re.compile(r'(\S+)[ \t]*(.*)', re.DOTALL)


class CommandError(PlaytestError):
    """A failure with further fields for the --json object."""

    def __init__(self, message, exit_status=EXIT_FAILED, **fields):
        super().__init__(message, exit_status)
        self.fields = fields


class _Parser(argparse.ArgumentParser):
    def __init__(self, *arguments, **options):
        super().__init__(*arguments, allow_abbrev=False, **options)

    def error(self, message):
        # argparse exits with 2, which here means a timeout.
        raise PlaytestError(f'{self.format_usage().strip()}\n{self.prog}: {message}', EXIT_FAILED)


def _user_root():
    return Path(REPOSITORY) / 'build' / 'playtest'


def _root():
    """Where the sessions are. The self-test keeps its own apart from the user's, and names the place.

    Only a folder of a self-test is taken: clean deletes below the root, and the game would ignore a relative one for
    its preferences, which would then be the player's.
    """
    value = os.environ.get(ROOT_VARIABLE)
    if not value:
        return _user_root()
    allowed = (Path(REPOSITORY) / ROOT_FOLDER).resolve()
    root = Path(value)
    if not root.is_absolute() or allowed not in root.resolve().parents:
        raise PlaytestError(f'{ROOT_VARIABLE}, which the self-test sets, must be an absolute path below {allowed}, '
                            f'not {value!r}')
    return root.resolve()


def _session(name):
    return Session(_root(), name or DEFAULT_SESSION)


@contextmanager
def _root_lock():
    root = _root()
    root.mkdir(parents=True, exist_ok=True)
    if fcntl is None:
        raise PlaytestError('playtest sessions are not supported on this system')
    deadline = time.monotonic() + ROOT_LOCK_SECONDS
    with open(root / ROOT_LOCK_NAME, 'ab') as stream:
        while True:
            try:
                fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise PlaytestError(f'timed out waiting for another playtest command in {root}',
                                        EXIT_TIMEOUT) from None
                time.sleep(POLL_SECONDS)
        yield


def _is_session(directory):
    """Whether the folder was made by this tool: it has a record, or is what a failed or listed session left."""
    if directory.is_symlink() or not directory.is_dir():
        return False
    if (directory / RECORD_NAME).exists():
        return Session(directory.parent, directory.name).wrote_record()
    return (directory / LOCK_NAME).is_file() and all(
        entry.name in SESSION_ENTRIES or EARLIER_CONSOLE.fullmatch(entry.name) or entry.name.endswith('.tmp')
        for entry in directory.iterdir())


def _sessions(root=None):
    return [session for session in Session.all(root or _root()) if _is_session(session.directory)]


def _recorded_pid(session):
    try:
        return json.loads(session.record.read_bytes())['pid']
    except (OSError, ValueError, KeyError, TypeError):
        return None


class _Interrupts:
    """Turns Ctrl-C and the signals that end a program into KeyboardInterrupt, so that a start can clean up."""

    NAMES = ('SIGINT', 'SIGTERM', 'SIGHUP')

    def __init__(self):
        self.armed = True
        self.received = False
        self.previous = {}

    def __enter__(self):
        if threading.current_thread() is threading.main_thread():
            for name in self.NAMES:
                number = getattr(signal, name, None)
                # One that is ignored, as under nohup, stays so.
                if number is not None and signal.getsignal(number) not in (signal.SIG_IGN, None):
                    self.previous[number] = signal.signal(number, self._receive)
        return self

    def __exit__(self, *error):
        for number, handler in self.previous.items():
            signal.signal(number, handler)

    def _receive(self, number, frame):
        self.received = True
        if self.armed:
            # Only the first one, so that another cannot cut the cleanup short.
            self.armed = False
            raise KeyboardInterrupt

    @contextmanager
    def deferred(self):
        """Holds an interrupt back until the end of the block, also one that ends in an error.

        Inside a part that nothing may interrupt, such as a cleanup, it stays held back.
        """
        armed, self.armed = self.armed, False
        try:
            yield
        finally:
            # Armed before looking, so that no interrupt falls between the two.
            self.armed = armed
            if armed and self.received:
                self.armed = False
                raise KeyboardInterrupt


def _check_free(session, force):
    """Refuses a start that would take over a running session or a foreign folder, or that is one too many."""
    directory = session.directory
    if directory.is_symlink() or (directory.exists() and not _is_session(directory)
                                  and (not directory.is_dir() or any(directory.iterdir()))):
        raise PlaytestError(f'{directory} exists and is not a session folder; use another name')
    if session.alive():
        raise PlaytestError(f'session {session.name} is already running')
    if not force:
        running = [other.name for other in _sessions() if other.alive()]
        if len(running) >= MAX_SESSIONS:
            raise PlaytestError(f'{len(running)} sessions are already running ({", ".join(running)}); stop one or '
                                'use --force')


def _parse_size(text):
    match = SIZE_PATTERN.fullmatch(text)
    if not match:
        raise PlaytestError(f'--size takes <width>x<height>, such as {DEFAULT_SIZE}, not {text!r}')
    return match.groups()


def _launch_command(session, runtime, data, arguments, size, record_audio):
    width, height = size
    command = [str(runtime / PROGRAM_NAME), '-game', 'cstrike', '-headless', '-automation', str(session.client),
               # -forceres keeps a size that no display mode has.
               '-w', width, '-h', height, '-forceres', '-windowed', '-novid',
               '-automation-idle', f'{arguments.idle_timeout:g}', '+developer', '1', '+fps_max', str(FRAME_LIMIT),
               *arguments.option]
    # The preferences folder is apart from the user data, and would otherwise be the player's.
    environment = {'CSE_USER_DATA_DIR': str(session.user), 'CSE_PREFERENCES_DIR': str(session.user / 'preferences'),
                   DATA_VARIABLE: str(data), 'SteamAppId': STEAM_APP, 'SteamGameId': STEAM_APP,
                   'SDL_AUDIO_DRIVER': 'dummy'}
    if record_audio:
        environment.update(SDL_AUDIO_DRIVER='disk', SDL_AUDIO_DISK_OUTPUT_FILE=record_audio)
    return command, environment


def _wait_until_drawn(session, deadline):
    """Takes images until two in a row are the same. Returns False if they still differ after SETTLE_SECONDS.

    deadline is that of the whole start: a screenshot that is not done by then has failed.
    """
    name = 'start-menu.webp'
    image = session.client / name
    settle_deadline = min(deadline, time.monotonic() + SETTLE_SECONDS)
    previous = None
    try:
        while True:
            send(session, [f'auto_screenshot {name}'], max(0.0, deadline - time.monotonic()),
                 report_wait=REPORT_SECONDS)
            current = image.read_bytes()
            if current == previous:
                return True
            previous = current
            time.sleep(max(0.0, min(SETTLE_INTERVAL, settle_deadline - time.monotonic())))
            if time.monotonic() >= settle_deadline:
                return False
    finally:
        image.unlink(missing_ok=True)


def _run_config(session, timeout):
    """Runs the config of start. Not on the command line, where the game's own config.cfg would run after it."""
    result = send(session, [f'auto_run exec {CONFIG_NAME}'], timeout, report_wait=REPORT_SECONDS)[0]
    output = result.data.get('output', '')
    if any(failure in output for failure in CONFIG_FAILURES):
        raise PlaytestError(f'the config was not run: {output.strip()}')


def _wait_for_menu(session, deadline, config):
    """Waits for the menu, runs the config there if there is one, and waits for the menu to be drawn.

    Returns False if it was still changing when the wait for that ended.
    """
    remaining = max(0.0, deadline - time.monotonic())
    # The game's own timeout is the longer one, so that running out of time is always reported as a timeout.
    wait = f'vgui_waitfor GameMenu timeout={math.ceil(remaining) + 1}'
    failure = 'the game menu did not appear'
    try:
        send(session, [wait], remaining, report_wait=REPORT_SECONDS)
        if config:
            failure = 'the config did not finish'
            _run_config(session, max(0.0, deadline - time.monotonic()))
        failure = 'the game menu could not be captured'
        return _wait_until_drawn(session, deadline)
    except PlaytestError as error:
        if error.exit_status != EXIT_TIMEOUT:
            raise
        raise PlaytestError(f'{failure} within {START_SECONDS:g}s', EXIT_TIMEOUT) from None


def _stop_failed_start(session, pid):
    """Stops the game of a failed start. Returns why it could not, or None."""
    try:
        # Not a game that another command has started on this name since.
        if _recorded_pid(session) == pid:
            session.stop(STOP_GRACE)
    except PlaytestError as error:
        return str(error)
    return None


def _start_failure(session, pid, error):
    """Stops the game of a failed start. Returns the failure to report, with the end of the game's console."""
    if isinstance(error, KeyboardInterrupt):
        problem = _stop_failed_start(session, pid)
        return CommandError(f'interrupted; {problem or "the game was stopped"}', session=session.name)
    message = str(error)
    # A game that ended by itself is reported with these already. Taken before the game is stopped.
    if 'last console lines:' not in message:
        tail = session.console_tail(CONSOLE_LINES)
        if tail:
            message += f'\nlast console lines:\n{tail}'
    message += f'\nconsole log: {session.console}'
    problem = _stop_failed_start(session, pid)
    if problem:
        message += f'\n{problem}'
    return CommandError(message, getattr(error, 'exit_status', EXIT_FAILED), session=session.name)


def _start(arguments):
    deadline = time.monotonic() + START_SECONDS
    size = _parse_size(arguments.size)
    if not (math.isfinite(arguments.idle_timeout) and arguments.idle_timeout >= 0):
        raise PlaytestError(f'--idle-timeout takes a number of seconds, not {arguments.idle_timeout:g}')
    # A value without its option would belong to the tool's own last option.
    if arguments.option and not arguments.option[0].startswith(('-', '+')):
        raise PlaytestError(f'--option takes an option of the game, such as {OPTION_EXAMPLE}, before any value, not '
                            f'{arguments.option[0]!r}')
    config = None
    if arguments.config:
        try:
            config = Path(arguments.config).read_bytes()
        except OSError as error:
            raise PlaytestError(f'cannot read the config {arguments.config}: {error.strerror}') from None
    record_audio = None
    if arguments.record_audio:
        # The game runs in another folder.
        record_audio = os.path.abspath(arguments.record_audio)
        if not os.path.isdir(os.path.dirname(record_audio)) or os.path.isdir(record_audio):
            raise PlaytestError(f'cannot record audio to {record_audio}: not a file in an existing folder')
    session = _session(arguments.session)
    runtime = find_runtime(REPOSITORY, arguments.runtime)
    data = find_game_data(os.environ, Path.home())
    command, environment = _launch_command(session, runtime, data, arguments, size, record_audio)
    pid = None
    interrupts = arguments.interrupts
    try:
        try:
            with _root_lock():
                _check_free(session, arguments.force)
                with session.lock(LAUNCH_LOCK_SECONDS):
                    if config is not None:
                        folder = session.user / 'cstrike'
                        folder.mkdir(parents=True, exist_ok=True)
                        (folder / CONFIG_NAME).write_bytes(config)
                    # An interrupt between the launch and here would leave the game running.
                    with interrupts.deferred():
                        session.launch(command, environment)
                        pid = _recorded_pid(session)
            settled = _wait_for_menu(session, deadline, config is not None)
        finally:
            # From here nothing interrupts: the start has succeeded, or its game is being stopped.
            interrupts.armed = False
    except BaseException as error:
        if pid is None:
            raise
        if not isinstance(error, (PlaytestError, OSError, KeyboardInterrupt)):
            _stop_failed_start(session, pid)
            raise
        raise _start_failure(session, pid, error) from None
    fields = {'session': session.name, 'pid': pid, 'directory': str(session.directory), 'runtime': str(runtime),
              'game_data': str(data), 'size': 'x'.join(size), 'settled': settled}
    text = f'session {session.name} is running (process {pid}) in {session.directory}\n'
    if not settled:
        text += f'the menu was still changing after {SETTLE_SECONDS:g} s\n'
    return fields, text


def _send_one(session, command):
    return send(session, [command], COMMAND_SECONDS, report_wait=REPORT_SECONDS)[0]


def _queued_prefix(command):
    """'vgui_' or 'auto_' when the command waits in the game's queue, and None for any other.

    Its result comes after that of a command which runs it, so that one would succeed whatever came of it.
    """
    # The name as the console reads it, as WaitsInQueue in the game does.
    name = command.lstrip(CONSOLE_SPACES).removeprefix('"').lower()
    return next((prefix for prefix in QUEUED_PREFIXES if name.startswith(prefix)), None)


def _refuse_queued(text):
    """Refuses run for a vgui_ or auto_ command."""
    prefix = _queued_prefix(text)
    if prefix == 'vgui_':
        raise PlaytestError(f'run cannot tell whether a vgui_ command worked; use menu for {text!r}')
    if prefix == 'auto_':
        raise PlaytestError(f'run cannot tell whether an auto_ command worked; use screenshot, show or hide instead '
                            f'of {text!r}')


def _refuse_queued_then(text):
    """Refuses vgui_then for a vgui_ or auto_ command."""
    name, *rest = CONSOLE_SPACE_RUN.split(text.lstrip(CONSOLE_SPACES), maxsplit=1)
    if name.lower() != 'vgui_then' or not rest:
        return
    # The game takes one pair of quotes around the whole argument away.
    prefix = _queued_prefix(rest[0].lstrip(CONSOLE_SPACES).removeprefix('"'))
    if prefix:
        advice = 'use menu' if prefix == 'vgui_' else 'use screenshot, show or hide'
        raise PlaytestError(f'vgui_then cannot tell whether the {prefix} command in {text!r} worked; send the inner '
                            f'command itself: {advice}')


def _run(session, text):
    if not text.strip():
        raise PlaytestError('run needs a console command')
    _refuse_queued(text)
    data = _send_one(session, f'auto_run {text}').data
    output = data.get('output', '')
    fields = {'output': output, 'truncated': data.get('truncated', False)}
    if output and not output.endswith('\n'):
        output += '\n'
    return fields, output


def _menu(session, text):
    if not text.lstrip().lower().startswith('vgui_'):
        raise PlaytestError(f'menu takes a vgui_ command, such as "vgui_dump", not {text!r}')
    _refuse_queued_then(text)
    lines = _send_one(session, text).lines
    return {'lines': lines}, ''.join(f'{line}\n' for line in lines)


def _convert(image, target):
    try:
        sips = subprocess.run([SIPS, '-s', 'format', 'png', str(image), '--out', str(target)], capture_output=True,
                              text=True, errors='replace')
    except OSError as error:
        raise PlaytestError(f'cannot convert the image to PNG: {SIPS}: {error.strerror}') from None
    # sips has exited with 0 after writing nothing.
    if sips.returncode != 0 or not target.is_file() or not target.stat().st_size:
        raise PlaytestError(f'cannot convert the image to PNG: {SIPS} exited with {sips.returncode}: '
                            f'{sips.stderr.strip()}')


def _screenshot(session, path):
    if '\0' in path:
        raise PlaytestError(f'a path cannot hold a NUL character: {path!r}')
    named = Path(os.path.abspath(path))
    suffix = named.suffix.lower()
    if suffix not in IMAGE_SUFFIXES:
        raise PlaytestError(f'the screenshot name must end in .webp or .png: {path!r}')
    # The file that a link points to is written, and the link stays.
    target = Path(os.path.realpath(named)) if named.is_symlink() else named
    if not target.parent.is_dir():
        raise PlaytestError(f'no such folder: {target.parent}')
    if target.is_dir():
        raise PlaytestError(f'{target} is a folder')
    unique = uuid.uuid4().hex[:12]
    image = session.client / f'shot-{unique}.webp'
    # Beside the target, so that the rename replaces it in one step.
    staging = target.parent / f'.playtest-{unique}{suffix}'
    try:
        _send_one(session, f'auto_screenshot {image.name}')
        if suffix == '.png':
            _convert(image, staging)
        else:
            shutil.copyfile(image, staging)
        os.replace(staging, target)
    except OSError as error:
        raise PlaytestError(f'cannot write {target}: {error.strerror or error}') from None
    finally:
        for leftover in (image, staging):
            try:
                leftover.unlink()
            except OSError:
                pass
    return {'file': str(named)}, f'{named}\n'


def _window(session, action):
    shown = _send_one(session, f'auto_window {action}').data.get('shown')
    return {'shown': shown}, f'session {session.name} is {"shown" if shown else "hidden"}\n'


# The commands that act on a running session, each given the rest of its line.
SESSION_COMMANDS = {
    'run': _run,
    'menu': _menu,
    'screenshot': _screenshot,
    'show': lambda session, text: _window(session, 'show'),
    'hide': lambda session, text: _window(session, 'hide'),
}


def _join_words(words):
    """The command line that the words of a run or menu make.

    One argument is the command as typed. Several are what the shell split, so those that the console would split
    again are quoted.
    """
    if len(words) == 1:
        return words[0]
    quoted = []
    for word in words:
        if not word or any(character == ';' or character.isspace() for character in word):
            if '"' in word:
                raise PlaytestError(f'cannot quote {word!r}: pass the whole command as one argument, as the console '
                                    'should read it')
            word = f'"{word}"'
        quoted.append(word)
    return ' '.join(quoted)


def _note(fields):
    """What a person should know about a result, which --json says in its fields."""
    if fields.get('truncated'):
        print('the output was cut at 64 KiB', file=sys.stderr)


def _session_command(arguments):
    words = getattr(arguments, 'words', [])
    if arguments.action in ('run', 'menu'):
        if words[:1] == ['--']:
            words = words[1:]
        text = _join_words(words)
    else:
        text = ''.join(words)
    session = _session(arguments.session)
    fields, output = SESSION_COMMANDS[arguments.action](session, text)
    if not arguments.json:
        _note(fields)
    return {'session': session.name, **fields}, output


def _batch_argument(word, rest):
    """The argument of a batch line, as SESSION_COMMANDS takes it."""
    if word not in SESSION_COMMANDS:
        raise PlaytestError(f'unknown batch command {word!r}; use {", ".join(SESSION_COMMANDS)}')
    if word in ('run', 'menu'):
        return rest
    try:
        words = shlex.split(rest)
    except ValueError as error:
        raise PlaytestError(f'{word}: {error}') from None
    expected = 1 if word == 'screenshot' else 0
    if len(words) != expected:
        raise PlaytestError(f'{word} takes {"one file name" if expected else "no arguments"}')
    return ''.join(words)


def _read_batch(path):
    try:
        if path == '-':
            stream = getattr(sys.stdin, 'buffer', sys.stdin)
            content = stream.read()
            return content.decode('utf-8-sig') if isinstance(content, bytes) else content
        return Path(path).read_bytes().decode('utf-8-sig')
    except OSError as error:
        raise PlaytestError(f'cannot read {path}: {error.strerror}') from None
    except UnicodeDecodeError:
        raise PlaytestError(f'{path} is not UTF-8 text') from None


def _batch(arguments):
    session = _session(arguments.session)
    results = []
    # Not splitlines, which would also split a command at characters such as U+2028.
    for number, line in enumerate(_read_batch(arguments.file).split('\n'), 1):
        line = line.rstrip('\r').lstrip()
        if not line or line.startswith('#'):
            continue
        word, rest = BATCH_LINE.fullmatch(line).groups()
        try:
            argument = _batch_argument(word, rest)
            fields, output = SESSION_COMMANDS[word](session, argument)
        except PlaytestError as error:
            failure = {'line': number, 'session': session.name, 'results': results}
            if error.failure and error.failure.lines:
                failure['lines'] = error.failure.lines
            raise CommandError(f'line {number}: {error}', error.exit_status, **failure) from None
        results.append({'line': number, 'command': word, **fields})
        if not arguments.json:
            _note(fields)
            sys.stdout.write(output)
            sys.stdout.flush()
    return {'session': session.name, 'results': results}, ''


def _list(arguments):
    entries = []
    if _root().is_dir():
        with _root_lock():
            for session in _sessions():
                if not session.record.exists():
                    continue
                entry = {'name': session.name, 'pid': _recorded_pid(session), 'directory': str(session.directory)}
                if session.alive():
                    entry['state'] = 'running' if session.responding() else 'not responding'
                else:
                    entry['state'] = 'stopped' if session.stopped() else 'exited'
                    # A command that still waits for this game needs the record to report how it ended.
                    try:
                        with session.lock(0):
                            if not session.alive():
                                session.record.unlink(missing_ok=True)
                    except PlaytestError as error:
                        if error.exit_status != EXIT_TIMEOUT:
                            raise
                entries.append(entry)
    text = ''.join('{name}  {state}  process {pid}  {directory}\n'.format(**entry) for entry in entries)
    return {'sessions': entries}, text or 'no sessions\n'


def _stop(arguments):
    if arguments.all and arguments.session:
        raise PlaytestError('use either --session or --all')
    # Waits for a start that is launching its game.
    with _root_lock():
        if arguments.all:
            sessions = [session for session in _sessions() if session.alive()]
        else:
            sessions = [_session(arguments.session)]
            if not sessions[0].alive():
                raise PlaytestError(f'session {sessions[0].name} is not running', EXIT_NOT_RUNNING)
    stopped, failures = [], []
    for session in sessions:
        try:
            session.stop(STOP_GRACE)
            stopped.append(session.name)
        except PlaytestError as error:
            failures.append(error)
    if failures:
        raise CommandError('\n'.join(map(str, failures)), failures[0].exit_status, stopped=stopped)
    text = ''.join(f'stopped session {name}\n' for name in stopped)
    return {'stopped': stopped}, text or 'no running sessions\n'


def _remove(session):
    """Deletes the folder of a session whose game has ended. Returns why not, or None."""
    running = 'is running; stop it first'
    try:
        with session.lock(0):
            if session.alive():
                return running
            shutil.rmtree(session.directory)
    except PlaytestError as error:
        if error.exit_status != EXIT_TIMEOUT:
            raise
        return running if session.alive() else 'is in use by another command'
    return None


def _clean(arguments):
    deleted, kept = [], []
    chosen = _session(arguments.session) if arguments.session else None
    if chosen and not _is_session(chosen.directory):
        raise PlaytestError(f'there is no session folder {chosen.directory}; nothing was deleted')
    if _root().is_dir():
        with _root_lock():
            for session in [chosen] if chosen else _sessions():
                try:
                    reason = _remove(session)
                except (PlaytestError, OSError) as error:
                    raise CommandError(f'cannot delete session {session.name}: {error}',
                                       getattr(error, 'exit_status', EXIT_FAILED), deleted=deleted,
                                       running=kept) from None
                if reason is None:
                    deleted.append(session.name)
                    # At once, so that a later failure does not hide what is gone.
                    if not arguments.json:
                        print(f'deleted session {session.name}', flush=True)
                elif chosen:
                    raise PlaytestError(f'session {session.name} {reason}')
                else:
                    kept.append(session.name)
    text = ''.join(f'kept session {name}, which is running or in use\n' for name in kept)
    if not deleted and not kept:
        text = 'nothing to clean\n'
    return {'deleted': deleted, 'running': kept}, text


def _selftest(arguments):
    if arguments.session:
        raise PlaytestError('selftest uses sessions of its own; do not give --session')
    others = [session.name for session in _sessions(_user_root()) if session.alive()]
    if len(others) + len(SELFTEST_SESSIONS) > MAX_SESSIONS:
        raise PlaytestError(f'{len(others)} playtest sessions are running ({", ".join(others)}); the self-test starts '
                            f'{len(SELFTEST_SESSIONS)} more, and at most {MAX_SESSIONS} run at once; stop some first')

    def report(line):
        if not arguments.json:
            print(line, flush=True)

    checks, folder = run_selftest(REPOSITORY, Path.home(), arguments.runtime, arguments.keep, arguments.interrupts,
                                  report, others)
    fields = {'checks': checks}
    text = ''
    if folder:
        fields['folder'] = str(folder)
        text = f'logs and images are in {folder}\n'
    failed = sum(check['status'] == 'fail' for check in checks)
    if failed:
        if not arguments.json:
            sys.stdout.write(text)
        raise CommandError(f'{failed} check(s) failed', **fields)
    return fields, text


def _parser():
    # Accepted before and after the command; SUPPRESS keeps one place from overwriting the other.
    common = _Parser(add_help=False)
    common.add_argument('--session', default=argparse.SUPPRESS, help=f'session name (default: {DEFAULT_SESSION})')
    common.add_argument('--json', action='store_true', default=argparse.SUPPRESS, help='print one JSON object')
    parser = _Parser(prog='playtest.py', parents=[common],
                     description='Runs the game without a visible window and drives it.',
                     epilog='Exit status: 0 success, 1 the command failed, 2 timeout, 3 the game is not running or '
                            'not responding.')
    commands = parser.add_subparsers(dest='action', metavar='command', required=True)

    def add(name, handler, description):
        command = commands.add_parser(name, parents=[common], help=description, description=description)
        command.set_defaults(handler=handler)
        return command

    start = add('start', _start, 'Start a game and wait for its menu.')
    start.add_argument('--runtime', help='folder of the build to run (default: the newest one)')
    start.add_argument('--config', help='config file to run at start')
    start.add_argument('--size', default=DEFAULT_SIZE, help=f'image size (default: {DEFAULT_SIZE})')
    start.add_argument('--record-audio', help='write the sound to this file (default: no sound)')
    start.add_argument('--idle-timeout', type=float, default=IDLE_SECONDS,
                       help=f'seconds without a command after which the game quits, 0 for never '
                            f'(default: {IDLE_SECONDS:g})')
    start.add_argument('--option', action='append', default=[], metavar='ARGUMENT',
                       help=f'also give the game this argument, as in {OPTION_EXAMPLE}; repeat it for more')
    start.add_argument('--force', action='store_true', help=f'run more than {MAX_SESSIONS} sessions')
    for name, description in (('run', 'Run a console command and print its output.'),
                              ('menu', 'Run a vgui_ command.')):
        add(name, _session_command, description).add_argument('words', nargs=argparse.REMAINDER, metavar='command')
    add('screenshot', _session_command, 'Save the image as .webp or .png.').add_argument('words', nargs=1,
                                                                                        metavar='file')
    add('show', _session_command, 'Show the window.')
    add('hide', _session_command, 'Hide the window again.')
    add('batch', _batch, 'Run commands from a file, one a line, up to the first failure.').add_argument(
        'file', help='file of commands, or - for standard input')
    add('list', _list, 'List the sessions and forget those whose game has ended.')
    add('stop', _stop, 'Quit the game.').add_argument('--all', action='store_true', help='stop every session')
    add('clean', _clean, 'Delete the folders of sessions that are not running.')
    # Without help=, so that the list of commands leaves it out; it is for work on the tool and the game.
    selftest = commands.add_parser('selftest', parents=[common], description='Check the tool on the built game.')
    selftest.set_defaults(handler=_selftest)
    selftest.add_argument('--runtime', help='folder of the build to check (default: the newest one)')
    selftest.add_argument('--keep', action='store_true', help='keep the logs and images also when nothing fails')
    return parser


def _fail(as_json, message, exit_status, fields):
    if as_json:
        print(json.dumps({'ok': False, 'error': message, 'exit_status': exit_status, **fields}))
    else:
        for line in fields.get('lines', []):
            print(line, file=sys.stderr)
        print(f'error: {message}', file=sys.stderr)
    return exit_status


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    # For usage errors, which leave no parsed arguments.
    as_json = '--json' in argv
    # Around the output too, so that a start that has succeeded is never reported as interrupted.
    with _Interrupts() as interrupts:
        try:
            if any('\0' in argument for argument in argv):
                raise PlaytestError('an argument cannot hold a NUL character')
            arguments = _parser().parse_args(argv, argparse.Namespace(session=None, json=False,
                                                                      interrupts=interrupts))
            as_json = arguments.json
            fields, text = arguments.handler(arguments)
        except SystemExit as error:  # --help
            return error.code or 0
        except PlaytestError as error:
            fields = dict(getattr(error, 'fields', {}))
            if error.failure and error.failure.lines:
                fields['lines'] = error.failure.lines
            return _fail(as_json, str(error), error.exit_status, fields)
        except OSError as error:
            return _fail(as_json, f'{error.filename or "system error"}: {error.strerror or error}', EXIT_FAILED, {})
        except KeyboardInterrupt:
            return _fail(as_json, 'interrupted', EXIT_FAILED, {})
        except Exception as error:
            # A mistake in the tool; a script that reads --json still gets its object.
            return _fail(as_json, f'unexpected {type(error).__name__}: {error}', EXIT_FAILED, {})
        if as_json:
            print(json.dumps({'ok': True, **fields}))
        else:
            sys.stdout.write(text)
        return 0
