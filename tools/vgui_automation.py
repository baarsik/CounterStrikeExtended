#!/usr/bin/env python3
"""Send console commands to a running game through its -automation inbox and print the VGUI results.

The game must run with `-automation <dir> +developer 1`. Each call writes the commands to
<dir>/commands.cfg between two `vgui_mark` commands with a unique token and prints the `[vgui]` lines
that the game appends to <dir>/results.log between those marks. See docs/vgui-automation.md.

Exit status: 0 when every command succeeded, 1 when a `[vgui] fail` line was printed, 2 on timeout.
"""
import argparse
import os
from pathlib import Path
import sys
import time
import uuid

INBOX_NAME = 'commands.cfg'
RESULTS_NAME = 'results.log'
LINE_PREFIX = '[vgui] '
POLL_SECONDS = 0.05
DEFAULT_TIMEOUT_SECONDS = 30.0
# The game rejects a larger inbox file whole; see MaxInboxBytes in src/engine/automation/Automation.cpp.
MAX_INBOX_BYTES = 8 * 1024
# The console cuts longer commands short; see MaxCommandLineBytes there.
MAX_COMMAND_LINE_BYTES = 1023


def longest_command_bytes(text):
    """Splits like the console: at line ends and at semicolons outside double quotes."""
    longest = 0
    length = 0
    quoted = False
    for byte in text:
        if byte == ord('"'):
            quoted = not quoted
        if byte == ord('\n') or (byte == ord(';') and not quoted):
            longest = max(longest, length)
            length = 0
            quoted = False
            continue
        length += 1
    return max(longest, length)


def wait_for_inbox(inbox, deadline):
    """The game deletes the inbox file once it has read it; do not overwrite unread commands."""
    while inbox.exists():
        if time.monotonic() >= deadline:
            return False
        time.sleep(POLL_SECONDS)
    return True


def send(directory, commands, timeout):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    inbox = directory / INBOX_NAME
    results = directory / RESULTS_NAME
    token = uuid.uuid4().hex[:12]
    # vgui_cancel acts as soon as it is read and clears the queue, start mark included, so a batch with it is not
    # gated on the start mark. Cancelling also ends any earlier batch, so its results cannot arrive later.
    gated = not any([word.lower() for word in command.split()[:1]] == ['vgui_cancel'] for command in commands)
    start = f'vgui_mark start-{token}\n' if gated else ''
    batch = (start + ''.join(command + '\n' for command in commands) + f'vgui_mark {token}\n').encode('utf-8')
    if len(batch) > MAX_INBOX_BYTES:
        print(f'fail: the batch is {len(batch)} bytes; the game accepts at most {MAX_INBOX_BYTES}. Split it.',
              file=sys.stderr)
        return 1
    if longest_command_bytes(batch) > MAX_COMMAND_LINE_BYTES:
        print(f'fail: a command is longer than {MAX_COMMAND_LINE_BYTES} bytes, which the console would cut short. '
              'Split it.', file=sys.stderr)
        return 1
    deadline = time.monotonic() + timeout
    if not wait_for_inbox(inbox, deadline):
        print(f'timed out: {inbox} was not consumed; is the game running with -automation and developer 1?',
              file=sys.stderr)
        return 2

    offset = results.stat().st_size if results.exists() else 0
    staging = directory / (INBOX_NAME + '.tmp')
    staging.write_bytes(batch)
    # The game polls for the inbox; renaming makes the whole batch appear at once.
    os.replace(staging, inbox)

    failed = False
    # Bytes, so that a line the game is still writing is never decoded with half of a UTF-8 character.
    pending = b''
    mark = f'{LINE_PREFIX}mark {token}'
    # Lines before the start mark belong to earlier batches, such as one that timed out.
    started = not gated
    while time.monotonic() < deadline:
        if results.exists():
            with results.open('rb') as stream:
                stream.seek(offset)
                chunk = stream.read()
                offset = stream.tell()
            pending += chunk
            lines = pending.split(b'\n')
            pending = lines.pop()
            for raw in lines:
                line = raw.decode('utf-8', errors='replace')
                if not started:
                    # The game reads this batch next, so a rejected inbox is this batch's.
                    if line.startswith(LINE_PREFIX + 'fail automation:'):
                        print(line[len(LINE_PREFIX):])
                        return 1
                    started = line == f'{LINE_PREFIX}mark start-{token}'
                    continue
                if line == mark:
                    return 1 if failed else 0
                if line.startswith(LINE_PREFIX):
                    print(line[len(LINE_PREFIX):])
                    failed = failed or line.startswith(LINE_PREFIX + 'fail ')
        time.sleep(POLL_SECONDS)
    print(f'timed out after {timeout:g}s waiting for the game to finish the commands', file=sys.stderr)
    return 2


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--dir', required=True, help='the folder passed to the game with -automation')
    parser.add_argument('--timeout', type=float, default=DEFAULT_TIMEOUT_SECONDS,
                        help='seconds to wait for all commands to finish (default %(default)s)')
    parser.add_argument('commands', nargs='*',
                        help='console commands, one per argument, e.g. "vgui_click text=Options"; '
                             'with none, waits until the game answers')
    arguments = parser.parse_args()
    return send(arguments.dir, arguments.commands, arguments.timeout)


if __name__ == '__main__':
    sys.exit(main())
