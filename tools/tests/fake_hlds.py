"""A stand-in for a dedicated server whose learned bots play, for the tests of tools/botbrain_measure.py.

It takes hlds's command line in the server folder, reads the config it names, prints what a server prints and answers
mp_timeleft, version and quit on its input. Its game runs FAKE_HLDS_SPEED times as fast as real time, one round a
minute of the game. At quit it writes the end of its log and the play record that bot_brain_play asks for. Every start
adds a line to starts.txt: the time, the process, the port and the map.

FAKE_HLDS_MODE makes it fail: silent (loads no map; with FAKE_HLDS_FAILURES=n only the first n starts do), exit (ends
with status 3 at once), crash (ends with status 4 half a minute into the game), stall (its time stands still half a
minute into the game), stubborn (ignores quit and SIGTERM) or port (says that it took another port).
"""
from array import array
import os
from pathlib import Path
import re
import select
import signal
import struct
import sys
import time

COLUMNS = 27
SPACING = 0.043
BOTS = 10
FAILURE_SECONDS = 30.0
# Ends a stand-in that a broken test has left behind.
LIFETIME_SECONDS = 30.0
STAMP = 'L 12/25/2026 - 20:00:00: '


def say(text):
    print(text, flush=True)


def write_record(path, map_name, seconds):
    header = bytearray(128)
    struct.pack_into('<8s3If', header, 0, b'BBPLAY\0\0', 1, 128, COLUMNS, SPACING)
    header[24:24 + len(map_name)] = map_name.encode()
    with open(path, 'wb') as record:
        record.write(header)
        for index in range(int(seconds / SPACING)):
            for bot in range(1, BOTS + 1):
                record.write(array('f', [index * SPACING, bot] + [0.0] * (COLUMNS - 2)).tobytes())


def main():
    arguments = sys.argv[1:]

    def option(name):
        return arguments[arguments.index(name) + 1]

    port, map_name = int(option('-port')), option('+map')
    config = (Path('cstrike') / option('+servercfgfile')).read_text()
    settings = dict(re.findall(r'^(\w+) "(.*)"$', config, re.M))
    with open('starts.txt', 'a') as starts:
        starts.write(f'{time.time()} {os.getpid()} {port} {map_name}\n')
    mode = os.environ.get('FAKE_HLDS_MODE', '')
    failures = int(os.environ.get('FAKE_HLDS_FAILURES', '1000'))
    if len(Path('starts.txt').read_text().splitlines()) > failures:
        mode = ''
    if mode == 'exit':
        sys.exit(3)
    say(f'Server IP address 127.0.0.1:{port + (mode == "port")}')
    if mode == 'silent':
        time.sleep(LIFETIME_SECONDS)
    if mode == 'stubborn':
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
    say(STAMP + 'World triggered "Game_Commencing"')
    say(STAMP + 'World triggered "Round_Start"')

    began = time.monotonic()
    speed = float(os.environ['FAKE_HLDS_SPEED'])
    limit = float(settings['mp_timelimit']) * 60.0
    rounds = 1
    while time.monotonic() - began < LIFETIME_SECONDS:
        seconds = (time.monotonic() - began) * speed
        if mode == 'stall':
            seconds = min(seconds, FAILURE_SECONDS)
        if mode == 'crash' and seconds >= FAILURE_SECONDS:
            os._exit(4)
        while rounds * 60.0 < seconds:
            say(STAMP + 'Team "CT" triggered "Target_Saved" (CT "1") (T "0")')
            say(STAMP + 'World triggered "Round_Start"')
            rounds += 1
        if not select.select([sys.stdin], [], [], 0.005)[0]:
            continue
        command = os.read(0, 4096).decode()
        if 'version' in command:
            say('Commit: 0123456789')
        if 'mp_timeleft' in command:
            left = int(limit - seconds)
            say(f'"mp_timeleft" is "{left // 60:02d}:{left % 60:02d}"')
        if 'quit' in command and mode != 'stubborn':
            lived = BOTS * seconds
            say(f'bot_brain: round {map_name} 1 bots {BOTS} lived {lived:.1f} s game {seconds:.1f} s frames 100 '
                f'longest 0.049 s decisions {int(31.9 * lived)} throws 0')
            say(STAMP + 'Server shutdown')
            if int(settings['bot_brain']):
                write_record(f'{settings["bot_brain_play"]}{map_name}-0.bbplay', map_name, seconds)
            return


if __name__ == '__main__':
    main()
