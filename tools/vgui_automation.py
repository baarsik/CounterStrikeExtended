#!/usr/bin/env python3
"""Send console commands to a running game through its -automation inbox and print the VGUI results.

The game must run with `-automation <dir> +developer 1`. Each call writes the commands to
<dir>/commands.cfg, appends a `vgui_mark` with a unique token and prints the `[vgui]` lines that the
game appends to <dir>/results.log until that mark arrives. See docs/vgui-automation.md.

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
# The game rejects a larger inbox file whole; see MaxInboxBytes in src/engine/vgui2/VGuiAutomation.cpp.
MAX_INBOX_BYTES = 8 * 1024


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
    batch = (''.join(command + '\n' for command in commands) + f'vgui_mark {token}\n').encode('utf-8')
    if len(batch) > MAX_INBOX_BYTES:
        print(f'fail: the batch is {len(batch)} bytes; the game accepts at most {MAX_INBOX_BYTES}. Split it.',
              file=sys.stderr)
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
    pending = ''
    mark = f'{LINE_PREFIX}mark {token}'
    while time.monotonic() < deadline:
        if results.exists():
            with results.open('r', encoding='utf-8', errors='replace') as stream:
                stream.seek(offset)
                chunk = stream.read()
                offset = stream.tell()
            pending += chunk
            lines = pending.split('\n')
            pending = lines.pop()
            for line in lines:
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
