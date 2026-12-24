"""Sends console commands to the game of a session and collects their results; see docs/vgui-automation.md.

Every command is followed by a vgui_mark, so that the lines before a mark belong to the command before it. A first
batch holds only a mark: when it arrives, the commands of an abandoned call are over, so that they can neither pass
their results for ours nor make the game skip ours.
"""
from collections import deque
from dataclasses import dataclass, field
import json
import os
import time
import uuid

from .session import (EXIT_FAILED, EXIT_NOT_RUNNING, EXIT_TIMEOUT, INBOX_NAME, POLL_SECONDS, RESPONSE_LIMIT_SECONDS,
                      RESULTS_NAME, PlaytestError, folder_error, read_tail, write_atomically)

VGUI_PREFIX = '[vgui] '
AUTO_PREFIX = '[auto] '
MARK_COMMAND = 'vgui_mark'
CANCEL_COMMAND = 'vgui_cancel'
# Commands of these kinds wait in the game's queue for the ones before them.
QUEUED_PREFIXES = ('auto_', 'vgui_')
# These two print as soon as the game reads them.
IMMEDIATE_COMMANDS = (CANCEL_COMMAND, 'vgui_help')
# The limits of the game; see src/engine/automation/Automation.cpp.
MAX_INBOX_BYTES = 8 * 1024
MAX_COMMAND_BYTES = 1023
IDLE_QUIT = VGUI_PREFIX + 'automation idle for '
# What the game writes when it starts to read its inbox. A second one in a session is a restart (_restart, or a video
# change that needs one), which keeps the process and loses the queue, marks included.
STARTED = VGUI_PREFIX + 'automation inbox '
# Asking whether the process still runs starts ps, so not on every poll.
LIVENESS_SECONDS = 0.2
# While waiting, an old heartbeat must also stay unchanged this long (or for the response limit, if that is shorter).
# File times alone would condemn a running game just after the computer has slept.
CONFIRM_SECONDS = 5.0
NO_RESULT = 'the game gave no result; is the command name right?'
# The lines that answer vgui_cancel. Others may come from the command it cancels.
CANCEL_ANSWERS = tuple(VGUI_PREFIX + answer for answer in ('ok cancel', 'cancelled ', 'fail cancel'))
REPORT_WAIT_SECONDS = 3.0
CONSOLE_LINES = 20


@dataclass
class Result:
    ok: bool
    verb: str
    data: dict = field(default_factory=dict)
    reason: str = ''
    # The [vgui] lines of the command, without the prefix.
    lines: list = field(default_factory=list)


def _name(command):
    """The command name as the console looks it up."""
    words = command.split()
    return words[0].lower() if words else ''


def _verb(name):
    for prefix in QUEUED_PREFIXES:
        if name.startswith(prefix):
            return name[len(prefix):]
    return name


def _encode(command):
    """The bytes of one command, refused unless the console would take them as one unchanged command."""
    quoted = False
    for character in command:
        if character == '"':
            quoted = not quoted
        if character in '\r\n' or (character == ';' and not quoted):
            raise PlaytestError(f'use one command at a time, without line breaks or unquoted ";": {command!r}')
    if '\0' in command:
        raise PlaytestError(f'a command cannot hold a NUL character: {command!r}')
    try:
        data = command.encode('utf-8')
    except UnicodeEncodeError:
        raise PlaytestError(f'a command is not valid text: {command!r}') from None
    if len(data) > MAX_COMMAND_BYTES:
        raise PlaytestError(f'a command is {len(data)} bytes; the console cuts it short after {MAX_COMMAND_BYTES}')
    return data


def _batches(commands, token):
    """Groups the commands into inbox files, each a (content, indices of its commands) pair."""
    batches = []
    content = b''
    indices = []
    for index, command in enumerate(commands):
        entry = _encode(command) + f'\n{MARK_COMMAND} {token}-{index}\n'.encode('ascii')
        name = _name(command)
        # A command outside the queue runs as soon as it is read, so it starts a batch: the commands before it have
        # then finished, and none of them failed.
        alone = not name.startswith(QUEUED_PREFIXES) or name in IMMEDIATE_COMMANDS
        if indices and (alone or len(content) + len(entry) > MAX_INBOX_BYTES):
            batches.append((content, indices))
            content = b''
            indices = []
        content += entry
        indices.append(index)
    if indices:
        batches.append((content, indices))
    return batches


def _result(command, lines):
    """What the lines between two marks say about the command."""
    name = _name(command)
    if name == CANCEL_COMMAND:
        lines = [line for line in lines if line.startswith(CANCEL_ANSWERS)]
    result = Result(True, _verb(name))
    answered = False
    for line in lines:
        if line.startswith(VGUI_PREFIX):
            text = line[len(VGUI_PREFIX):]
            result.lines.append(text)
            if result.ok and text.startswith('fail '):
                result.ok = False
                result.reason = text.partition(': ')[2] or text
            elif result.ok and text.startswith('skipped '):
                result.ok = False
                result.reason = text
            continue
        answered = True
        status, _, rest = line[len(AUTO_PREFIX):].partition(' ')
        if status == 'fail':
            result.ok = False
            result.verb, _, result.reason = rest.partition(': ')
        elif status == 'ok':
            result.verb, _, text = rest.partition(' ')
            try:
                result.data = json.loads(text)
            except ValueError:
                result.ok = False
                result.reason = f'unreadable result: {text}'
    # The game reports an unknown command only on its console, so silence is not success for these.
    if name.startswith('vgui_'):
        answered = bool(result.lines)
    if result.ok and name.startswith(QUEUED_PREFIXES) and not answered:
        result.ok = False
        result.reason = NO_RESULT
    return result


class _Exchange:
    """One call of send: writes inbox files and reads what the game appends to its results log."""

    def __init__(self, session, timeout, response_limit, report_wait):
        self.session = session
        self.timeout = timeout
        self.deadline = time.monotonic() + timeout
        self.response_limit = response_limit
        self.report_wait = report_wait
        self.inbox = session.client / INBOX_NAME
        self.log = session.client / RESULTS_NAME
        self.results = []
        # What the game is waited for, for messages.
        self.waiting = ''
        self.next_liveness = 0.0
        self.offset = self.log.stat().st_size if self.log.exists() else 0
        # The log is new for each game and begins with its STARTED line.
        self.started = self.offset > 0
        # Bytes, so that a line the game is still writing is never decoded with half of a UTF-8 character.
        self.partial = b''
        self.lines = deque()
        self.beat = session.heartbeat()
        self.beat_since = time.monotonic()

    def hung(self):
        """Whether the heartbeat is older than the limit and has not changed for a while under our eyes."""
        now = time.monotonic()
        beat = self.session.heartbeat()
        if beat != self.beat:
            self.beat = beat
            self.beat_since = now
        return (not self.session.responding(self.response_limit)
                and now - self.beat_since >= min(self.response_limit, CONFIRM_SECONDS))

    def read(self):
        """Takes in the new whole lines of the results log. Returns whether there were any."""
        try:
            with self.log.open('rb') as stream:
                stream.seek(self.offset)
                chunk = stream.read()
                self.offset = stream.tell()
        except OSError:
            return False
        *lines, self.partial = (self.partial + chunk).split(b'\n')
        self.lines.extend(line.rstrip(b'\r').decode('utf-8', errors='replace') for line in lines)
        return bool(lines)

    def error(self, message, status, failure=None):
        return PlaytestError(message, status, self.results, failure)

    def not_running(self):
        message = f'the game of session {self.session.name} is not running'
        idle = [line for line in read_tail(self.log).splitlines() if line.startswith(IDLE_QUIT)]
        if idle:
            message += f': {idle[-1][len(VGUI_PREFIX):]}'
        elif self.session.stopped():
            message += ': it was stopped'
        if self.waiting:
            message += f' (waiting for {self.waiting})'
        tail = self.session.console_tail(CONSOLE_LINES)
        if tail:
            message += f'\nlast console lines:\n{tail}'
        report = None if idle else self.session.crash_report(self.report_wait)
        if report:
            message += f'\ncrash report: {report}'
        return self.error(message, EXIT_NOT_RUNNING)

    def pause(self):
        """Sleeps one poll, unless the wait has to end. Returns at once when the game left more lines."""
        now = time.monotonic()
        expired = now >= self.deadline
        if expired or now >= self.next_liveness:
            self.next_liveness = now + LIVENESS_SECONDS
            if not self.session.alive():
                # It may have written its last lines since they were read.
                if self.read():
                    return
                raise self.not_running()
            if self.hung():
                raise self.error(f'the game of session {self.session.name} is not responding: no heartbeat for '
                                 f'{self.response_limit:g}s (waiting for {self.waiting}); it is left running',
                                 EXIT_NOT_RUNNING)
        if expired:
            raise self.error(f'timed out after {self.timeout:g}s waiting for {self.waiting}; if the game never '
                             'answers, check that it runs with -automation and developer 1', EXIT_TIMEOUT)
        time.sleep(POLL_SECONDS)

    def write(self, content):
        # The game deletes the inbox once it has read it; unread commands must not be overwritten.
        while self.inbox.exists():
            self.pause()
        write_atomically(self.inbox, content)

    def withdraw(self, content):
        """Removes our unread batch, so that the game does not run it after we have given up."""
        try:
            if self.inbox.read_bytes() == content:
                os.unlink(self.inbox)
        except OSError:
            pass

    def await_mark(self, mark, cancelling=False):
        """The result lines printed before the mark."""
        expected = f'{VGUI_PREFIX}mark {mark}'
        lines = []
        while True:
            while self.lines:
                line = self.lines.popleft()
                if line == expected:
                    return lines
                if line.startswith(STARTED):
                    if self.started:
                        raise self.error(f'{self.waiting}: the game restarted and lost the command', EXIT_FAILED)
                    self.started = True
                # The inbox was not run, or the queue was emptied, marks included: the mark will not come.
                if line.startswith(VGUI_PREFIX + 'fail automation:') or (
                        line.startswith(VGUI_PREFIX + 'cancelled ') and not cancelling):
                    raise self.error(f'{self.waiting}: {line[len(VGUI_PREFIX):]}', EXIT_FAILED)
                if line.startswith((VGUI_PREFIX, AUTO_PREFIX)):
                    lines.append(line)
            if not self.read():
                self.pause()


def send(session, commands, timeout, *, response_limit=RESPONSE_LIMIT_SECONDS, report_wait=REPORT_WAIT_SECONDS):
    """Runs the commands in order and returns one Result for each.

    Raises PlaytestError for the first command that fails, and when the game does not finish them within timeout
    seconds, has stopped, or has had no heartbeat for response_limit seconds. A crash report of a stopped game is
    waited for during report_wait seconds. Do not send quit: Session.stop does that.
    """
    commands = list(commands)
    token = uuid.uuid4().hex[:12]
    batches = _batches(commands, token)
    if not batches:
        return []
    try:
        return _exchange_batches(session, commands, batches, token, timeout, response_limit, report_wait)
    except OSError as error:
        raise folder_error(session.name, session.directory, error) from None


def _exchange_batches(session, commands, batches, token, timeout, response_limit, report_wait):
    # A session that was never launched gets no folder.
    if not session.record.exists():
        raise PlaytestError(f'session {session.name} is not running', EXIT_NOT_RUNNING)
    with session.lock(timeout):
        exchange = _Exchange(session, timeout, response_limit, report_wait)
        if not session.alive():
            raise exchange.not_running()
        # Cancelling is for a queue that is stuck, so it does not wait for the queue.
        if _name(commands[0]) != CANCEL_COMMAND:
            batches.insert(0, (f'{MARK_COMMAND} {token}-start\n'.encode('ascii'), []))
        for content, indices in batches:
            exchange.waiting = repr(commands[indices[0] if indices else 0])
            try:
                exchange.write(content)
                if not indices:
                    exchange.await_mark(f'{token}-start')
                for index in indices:
                    command = commands[index]
                    exchange.waiting = repr(command)
                    cancelling = _name(command) == CANCEL_COMMAND
                    result = _result(command, exchange.await_mark(f'{token}-{index}', cancelling))
                    if not result.ok:
                        raise exchange.error(f'{command}: {result.reason}', EXIT_FAILED, result)
                    exchange.results.append(result)
            except PlaytestError as error:
                exchange.withdraw(content)
                # One from the session itself does not know what has already run.
                error.results = error.results or list(exchange.results)
                raise
            except OSError as error:
                raise folder_error(session.name, session.directory, error, results=exchange.results) from None
        return exchange.results
