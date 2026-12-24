"""A stand-in for a game started with -automation: it speaks the file protocol of docs/vgui-automation.md.

Usage: fake_game.py <mode> <inbox directory>

Modes: answer; slow (each batch takes a while); crash (dies when it reads a batch); hang (stops its heartbeat and
does nothing more when it reads a batch); ignore-quit (ignores both quit and SIGTERM).

Besides vgui_mark, it knows the commands below. Every batch it reads is appended to received.log.
"""
import json
import os
from pathlib import Path
import signal
import sys
import time

POLL_SECONDS = 0.01
HEARTBEAT_SECONDS = 0.1
SLOW_SECONDS = 0.3
# Ends a stand-in that a broken test has left behind.
LIFETIME_SECONDS = 60.0
CRASH_STATUS = 70


class Game:
    def __init__(self, mode, directory):
        self.mode = mode
        self.directory = Path(directory)
        self.results = (self.directory / 'results.log').open('ab')
        self.next_heartbeat = 0.0
        self.end = time.monotonic() + LIFETIME_SECONDS
        self.failed = False

    def write(self, data):
        self.results.write(data)
        self.results.flush()

    def line(self, text):
        self.write(text.encode('utf-8') + b'\n')

    def idle(self, seconds=POLL_SECONDS):
        """Passes time as a running game does: with a heartbeat."""
        end = time.monotonic() + seconds
        while True:
            now = time.monotonic()
            if now >= self.end:
                sys.exit(1)
            if now >= self.next_heartbeat:
                self.next_heartbeat = now + HEARTBEAT_SECONDS
                (self.directory / 'heartbeat').write_bytes(b'\n')
            if now >= end:
                return
            time.sleep(min(POLL_SECONDS, end - now))

    def split_result(self):
        """Writes a result in two parts, cut inside a two-byte character."""
        data = '[auto] ok split {"text":"za\u017c\u00f3\u0142\u0107"}\n'.encode('utf-8')
        cut = data.index('\u017c'.encode('utf-8')) + 1
        self.write(data[:cut])
        self.idle(SLOW_SECONDS)
        self.write(data[cut:])

    def command(self, command):
        name, _, argument = command.partition(' ')
        if name == 'vgui_mark':
            self.line('[vgui] mark ' + argument)
        elif name == 'quit':
            if self.mode != 'ignore-quit':
                sys.exit(0)
        elif self.failed:
            self.line(f'[vgui] skipped {name} after the failure')
        elif name == 'auto_ping':
            self.line('[auto] ok ping ' + json.dumps({'pid': os.getpid()}))
        elif name == 'auto_run':
            self.line('[auto] ok run ' + json.dumps({'output': argument}, ensure_ascii=False))
        elif name == 'auto_split':
            self.split_result()
        elif name == 'auto_bytes':
            self.write(b'[auto] ok bytes {"output":"\xff"}\n')
        elif name == 'auto_fail':
            self.line('[auto] fail fail: ' + argument)
            self.failed = True
        elif name == 'auto_stuck':
            self.idle(LIFETIME_SECONDS)
        elif name == 'auto_idle':
            self.line('[vgui] automation idle for 5 seconds; quitting')
            sys.exit(0)
        elif name == 'vgui_dump':
            self.line('[vgui] #1 Panel "root"')
            self.line('[vgui] ok dump count=1')
        elif name == 'vgui_fail':
            self.line('[vgui] candidate #2')
            self.line('[vgui] fail click: ' + argument)
            self.failed = True
        # Anything else is a console command: it runs and prints no result.

    def run(self):
        print('fake game ready', flush=True)
        inbox = self.directory / 'commands.cfg'
        while True:
            self.idle()
            try:
                batch = inbox.read_bytes()
            except FileNotFoundError:
                continue
            inbox.unlink()
            with (self.directory / 'received.log').open('ab') as stream:
                stream.write(json.dumps(batch.decode('utf-8')).encode('utf-8') + b'\n')
            if self.mode == 'crash':
                for number in range(30):
                    print(f'console line {number}')
                print('about to crash', flush=True)
                os._exit(CRASH_STATUS)
            if self.mode == 'hang':
                time.sleep(LIFETIME_SECONDS)
                sys.exit(1)
            if self.mode == 'slow':
                self.idle(SLOW_SECONDS)
            self.failed = False
            for command in batch.decode('utf-8').splitlines():
                self.command(command)


def main():
    mode, directory = sys.argv[1:]
    if mode == 'ignore-quit':
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
    Game(mode, directory).run()


if __name__ == '__main__':
    main()
