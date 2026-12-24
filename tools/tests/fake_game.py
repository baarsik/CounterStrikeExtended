"""A stand-in for a game started with -automation: it speaks the file protocol of docs/vgui-automation.md.

Usage: fake_game.py <mode> <inbox directory>
   or: main() in a program named hl, given the game's own command line. It then takes the folder from -automation,
       writes its command line and environment to launch.json there, and takes its mode from FAKE_GAME_MODE.
       FAKE_GAME_FILL is the number of screenshots that differ from each other before the menu is complete.
       FAKE_GAME_SCREENSHOT makes a screenshot fail, stay stuck in the queue (stuck) or hang the game (hang).
       FAKE_GAME_PICTURE makes screenshots a 1280x720 PNG that changes when Options is open, FAKE_GAME_OPTIONS=broken
       makes the click that opens it fail, FAKE_GAME_FPS is the frame rate that host_speeds shows (100) and
       FAKE_GAME_WRITE names a file to write at the start. FAKE_GAME_CONFIG=missing makes exec find no file.

Modes: answer; slow (each batch takes a while); crash (dies when it reads a batch); hang (stops its heartbeat and
does nothing more when it reads a batch); ignore-quit (ignores both quit and SIGTERM); no-menu (vgui_waitfor waits out
its timeout and fails).

As the game, it writes a line to results.log when automation starts; auto_run _restart writes it again and loses the
rest of the batch, as a restart does. auto_run connect refuses a public address, unless FAKE_GAME_PUBLIC=allowed.

Besides vgui_mark, it knows the commands in Game.queued. As in the game, a failure skips the commands queued after it,
while other console commands still run, and an unknown command is only reported on the console. Every batch it reads is
appended to received.log.
"""
import base64
import json
import os
from pathlib import Path
import signal
import struct
import sys
import time
import zlib

POLL_SECONDS = 0.01
HEARTBEAT_SECONDS = 0.1
SLOW_SECONDS = 0.3
# Ends a stand-in that a broken test has left behind.
LIFETIME_SECONDS = 60.0
CRASH_STATUS = 70
# A WebP image of one pixel.
IMAGE = base64.b64decode('UklGRhoAAABXRUJQVlA4TA0AAAAvAAAAEAcQERGIiP4HAA==')
RECORDED_ENVIRONMENT = ('CSE_USER_DATA_DIR', 'CSE_PREFERENCES_DIR', 'CSE_GAME_DATA_DIR', 'SteamAppId', 'SteamGameId',
                        'SDL_AUDIO_DRIVER', 'SDL_AUDIO_DISK_OUTPUT_FILE')
PICTURE_SIZE = (1280, 720)
OPTIONS_COMMAND = 'command=OpenOptionsDialog'


def picture(options):
    """A PNG of many colors; its lower half is other colors while Options is open."""
    width, height = PICTURE_SIZE
    rows = []
    for half, blue in enumerate((0, 128 if options else 0)):
        row = b'\0' + bytes(value for x in range(width) for value in (x & 0xff, x >> 8, blue))
        rows += [row] * (height // 2)

    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))

    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(b''.join(rows), 1))
            + chunk(b'IEND', b''))


class Game:
    queued = frozenset(('auto_ping', 'auto_run', 'auto_split', 'auto_bytes', 'auto_fail', 'auto_stuck', 'auto_idle',
                        'auto_refused', 'auto_undeveloped', 'auto_screenshot', 'auto_window', 'vgui_cancel',
                        'vgui_click', 'vgui_dump', 'vgui_fail', 'vgui_stuck', 'vgui_then', 'vgui_waitfor'))

    def __init__(self, mode, directory):
        self.mode = mode
        self.directory = Path(directory)
        self.results = (self.directory / 'results.log').open('ab')
        self.announce()
        self.next_heartbeat = 0.0
        self.end = time.monotonic() + LIFETIME_SECONDS
        self.failed = False
        self.screenshots = 0
        self.options = False
        self.frames = False
        self.next_frame = 0.0

    def write(self, data):
        self.results.write(data)
        self.results.flush()

    def line(self, text):
        self.write(text.encode('utf-8') + b'\n')

    def announce(self):
        """The line with which the game says that it reads its inbox."""
        inbox, results = (json.dumps(str(self.directory / name)) for name in ('commands.cfg', 'results.log'))
        self.line(f'[vgui] automation inbox {inbox} results {results}')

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
            while self.frames and now >= self.next_frame:
                print(' 99 fps -- host(  9) sv(  0)', flush=True)
                self.next_frame += 1.0 / float(os.environ.get('FAKE_GAME_FPS', '100'))
            if now >= end:
                return
            time.sleep(min(POLL_SECONDS, end - now))

    def wait(self, seconds):
        """Waits as for a queued step of the game, which still reads its inbox: a quit does not wait for the queue."""
        inbox = self.directory / 'commands.cfg'
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.idle()
            if inbox.exists() and inbox.read_bytes() == b'quit\n' and self.mode != 'ignore-quit':
                sys.exit(0)

    def split_result(self):
        """Writes a result in two parts, cut inside a two-byte character."""
        data = '[auto] ok split {"text":"za\u017c\u00f3\u0142\u0107"}\n'.encode('utf-8')
        cut = data.index('\u017c'.encode('utf-8')) + 1
        self.write(data[:cut])
        self.idle(SLOW_SECONDS)
        self.write(data[cut:])

    def screenshot(self, name):
        if not name.endswith('.webp') or name.startswith('.') or any(character in '/\\:*?"<>|' for character in name):
            self.line('[auto] fail screenshot: the name must be a plain .webp file name')
            self.failed = True
            return
        behaviour = os.environ.get('FAKE_GAME_SCREENSHOT')
        if behaviour == 'stuck':
            self.wait(LIFETIME_SECONDS)
        elif behaviour == 'hang':
            time.sleep(LIFETIME_SECONDS)
            sys.exit(1)
        elif behaviour == 'fail':
            self.line(f'[auto] fail screenshot: cannot write {name}: No space left on device')
            self.failed = True
            return
        self.screenshots += 1
        filling = self.screenshots <= int(os.environ.get('FAKE_GAME_FILL', '0'))
        # A decoder ignores what follows the image, so the count only makes the files differ.
        content = picture(self.options) if os.environ.get('FAKE_GAME_PICTURE') else IMAGE
        content += str(self.screenshots).encode('ascii') if filling else b''
        (self.directory / (name + '.tmp')).write_bytes(content)
        os.replace(self.directory / (name + '.tmp'), self.directory / name)
        self.line('[auto] ok screenshot ' + json.dumps({'file': name, 'width': 1280, 'height': 720}))

    def command(self, command):
        """Runs one console command. Returns False when the rest of the batch and its marks are lost."""
        name, _, argument = command.partition(' ')
        if name == 'vgui_mark':
            self.line('[vgui] mark ' + argument)
        elif name == 'quit':
            if self.mode != 'ignore-quit':
                sys.exit(0)
        elif name not in self.queued:
            print(f'console: {command}', flush=True)
        elif self.failed:
            pass
        elif name == 'auto_ping':
            self.line('[auto] ok ping ' + json.dumps({'pid': os.getpid()}))
        elif name == 'auto_run':
            inner = argument.lstrip().removeprefix('"').lower()
            if argument == '_restart':
                self.announce()
                return False
            if inner.startswith(('vgui_', 'auto_')):
                self.line('[auto] fail run: cannot run a vgui_ or auto_ command, whose result would come after its '
                          'own; send that command itself')
                self.failed = True
                return True
            if argument.startswith('connect ') and os.environ.get('FAKE_GAME_PUBLIC') != 'allowed':
                argument = 'Headless sessions connect only to local servers.\n'
                print(argument, end='', flush=True)
            if argument.startswith('host_speeds '):
                self.frames = argument.endswith('1')
                self.next_frame = time.monotonic()
            elif argument.startswith('exec ') and os.environ.get('FAKE_GAME_CONFIG') == 'missing':
                argument = "couldn't " + argument + '\n'
            elif argument.startswith('echo ') and os.environ.get('FAKE_GAME_PICTURE'):
                # What the self-test reads back; other tests take the output for the command as it arrived.
                argument = argument[len('echo '):] + ' \n'
            # As the game does when a command prints more than it keeps.
            result = {'output': argument, 'truncated': True} if argument == 'much' else {'output': argument}
            self.line('[auto] ok run ' + json.dumps(result, ensure_ascii=False))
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
        elif name == 'auto_refused':
            self.line('[vgui] fail automation: the console command buffer is full; nothing in the inbox was run')
            return False
        elif name == 'auto_undeveloped':
            self.line('[vgui] cancelled 2 queued step(s): developer is no longer 1')
            return False
        elif name == 'vgui_cancel':
            self.line('[vgui] ok cancel nothing queued')
        elif name == 'vgui_dump':
            self.line('[vgui] #1 Panel "root"')
            # As in the game, the menu item that opens the dialog names it too.
            if os.environ.get('FAKE_GAME_PICTURE'):
                self.line('[vgui]   #3 menuitem "Options" command="OpenOptionsDialog"')
            if self.options:
                self.line('[vgui] #2 window path="TaskBar/OptionsDialog"')
            self.line('[vgui] ok dump count=1')
        elif name == 'auto_screenshot':
            self.screenshot(argument)
        elif name == 'auto_window':
            self.line('[auto] ok window ' + json.dumps({'shown': argument == 'show'}))
        elif name == 'vgui_click':
            if argument == OPTIONS_COMMAND and os.environ.get('FAKE_GAME_OPTIONS') == 'broken':
                self.line('[vgui] fail click: nothing matches')
                self.failed = True
            else:
                self.options = self.options or argument == OPTIONS_COMMAND
                self.line('[vgui] ok click ' + argument)
        elif name == 'vgui_then':
            # The game reports that the console command ran, whatever came of it.
            self.line('[vgui] ok then ' + json.dumps(argument.strip().strip('"')))
        elif name == 'vgui_stuck':
            self.wait(LIFETIME_SECONDS)
        elif name == 'vgui_waitfor':
            if self.mode == 'no-menu':
                self.wait(float(argument.rpartition('timeout=')[2]))
                self.line('[vgui] fail waitfor: timed out')
                self.failed = True
            else:
                self.line('[vgui] ok waitfor ' + argument.partition(' ')[0])
        elif name == 'vgui_fail':
            self.line('[vgui] candidate #2')
            self.line('[vgui] fail click: ' + argument)
            self.failed = True
        return True

    def batch(self, text):
        self.failed = False
        commands = text.splitlines()
        for index, command in enumerate(commands):
            failed = self.failed
            if not self.command(command):
                return
            if self.failed and not failed:
                count = sum(later.partition(' ')[0] in self.queued for later in commands[index + 1:])
                if count:
                    self.line(f'[vgui] skipped {count} queued command(s) after the failure')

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
            self.batch(batch.decode('utf-8'))


def main():
    if '-automation' in sys.argv:
        directory = sys.argv[sys.argv.index('-automation') + 1]
        mode = os.environ.get('FAKE_GAME_MODE', 'answer')
        launch = {'arguments': sys.argv, 'environment': {name: os.environ.get(name) for name in RECORDED_ENVIRONMENT}}
        (Path(directory) / 'launch.json').write_text(json.dumps(launch), encoding='utf-8')
        if os.environ.get('FAKE_GAME_WRITE'):
            Path(os.environ['FAKE_GAME_WRITE']).write_bytes(b'x')
    else:
        mode, directory = sys.argv[1:]
    if mode == 'ignore-quit':
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
    Game(mode, directory).run()


if __name__ == '__main__':
    main()
