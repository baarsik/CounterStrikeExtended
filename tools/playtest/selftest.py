"""Proves on the built game that a session stays out of the way of the person at the computer and does its work.

It runs tools/playtest.py as a user would, with a session root of its own, while it watches the screen (through a
JavaScript for Automation script) and the processes (through ps). Needs macOS.
"""
from collections import namedtuple
import json
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
import zlib

from .session import PlaytestError

TOOL = Path(__file__).resolve().parents[1] / 'playtest.py'
ROOT_VARIABLE = 'CSE_PLAYTEST_ROOT'
ROOT_FOLDER = Path('build', 'playtest-selftest')
SESSIONS = ('selftest-a', 'selftest-b')
# In the order of the lines of a run.
CHECKS = ('start', 'screenshot', 'options', 'frame-rate', 'sessions', 'stop-all', 'hidden-window', 'frontmost', 'dock',
          'player-folder')
# The checks that need a running game; after a failure the later ones of these are not run.
DRIVEN_CHECKS = CHECKS[:5]
# So that games which a killed self-test leaves behind quit by themselves.
IDLE_SECONDS = 300
# Two games are not loaded at the same moment.
START_GAP_SECONDS = 10.0
IMAGE_SIZE = (1280, 720)
MINIMUM_COLORS = 1000
# The part of the image that the Options dialog must change.
MINIMUM_CHANGE = 0.05
FRAME_SECONDS = 3.0
# For the game to start printing a line a frame.
FRAME_SETTLE_SECONDS = 0.5
# Of the 100 frames a second that start asks for.
MINIMUM_FRAME_RATE = 90.0
# What host_speeds prints for every frame.
FRAME_LINE = b' fps -- host('
SAMPLE_SECONDS = 0.25
# Ends a screen sampler that a killed self-test leaves behind.
SAMPLER_SECONDS = 600
SAMPLER_START_SECONDS = 15.0
AFTER_STOP_SECONDS = 1.0
# The embedded browser's processes end a moment after their game.
EXIT_SECONDS = 5.0
TOOL_SECONDS = 180.0
LISTED_CHANGES = 10
OSASCRIPT = '/usr/bin/osascript'
PS = '/bin/ps'
# The program of a game, as distributed or built. Not the dedicated server, hlds.
GAME_PROGRAM = re.compile(r'(?:[^-]*/)?(?:hl|CSEGameEntry)(?: |$)')
PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'
# The bytes of a pixel of the two kinds of 8-bit color image.
PNG_PIXEL_BYTES = {2: 3, 6: 4}
# Writes a line of JSON four times a second: the main display, the windows on screen as [owner, x, y, width, height,
# level], the frontmost application and the applications that are in the Dock. None of this needs the Screen Recording
# permission.
SAMPLER_SCRIPT = '''
ObjC.import('AppKit');
ObjC.import('CoreGraphics');
function run(argv) {
    const interval = Number(argv[0]);
    const end = Date.now() + 1000 * Number(argv[1]);
    const output = $.NSFileHandle.fileHandleWithStandardOutput;
    while (Date.now() < end) {
        const list = ObjC.deepUnwrap(ObjC.castRefToObject(
            $.CGWindowListCopyWindowInfo($.kCGWindowListOptionOnScreenOnly, $.kCGNullWindowID)));
        const windows = list.map(w => [w.kCGWindowOwnerPID, w.kCGWindowBounds.X, w.kCGWindowBounds.Y,
                                       w.kCGWindowBounds.Width, w.kCGWindowBounds.Height, w.kCGWindowLayer]);
        const bounds = $.CGDisplayBounds($.CGMainDisplayID());
        const display = [bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height];
        const workspace = $.NSWorkspace.sharedWorkspace;
        const regular = workspace.runningApplications.js
            .filter(a => a.activationPolicy == $.NSApplicationActivationPolicyRegular).map(a => a.processIdentifier);
        const front = workspace.frontmostApplication;
        const line = JSON.stringify(
            {display: display, windows: windows, front: front.isNil() ? null : front.processIdentifier,
             regular: regular}) + '\\n';
        output.writeData($(line).dataUsingEncoding($.NSUTF8StringEncoding));
        // AppKit learns of changes only while the run loop runs.
        $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(interval));
    }
}
'''

# What the screen sampler and the process list saw during a run. problem says why the samples cannot be trusted.
Observation = namedtuple('Observation', 'samples game_pids foreign_pids problem')


class Image(namedtuple('Image', 'width height size pixels')):
    """A decoded image; size is the bytes of a pixel."""

    def _values(self):
        return (self.pixels[start:start + self.size] for start in range(0, len(self.pixels), self.size))

    def colors(self):
        return len(set(self._values()))

    def changed(self, other):
        """The part of the pixels that differ."""
        if self[:3] != other[:3]:
            return 1.0
        return sum(mine != theirs for mine, theirs in zip(self._values(), other._values())) / (self.width * self.height)


def _paeth(left, up, corner):
    estimate = left + up - corner
    to_left, to_up, to_corner = abs(estimate - left), abs(estimate - up), abs(estimate - corner)
    if to_left <= to_up and to_left <= to_corner:
        return left
    return up if to_up <= to_corner else corner


def read_png(content):
    """Decodes an 8-bit RGB or RGBA PNG without interlacing, which is what sips writes."""
    if not content.startswith(PNG_SIGNATURE):
        raise ValueError('not a PNG image')
    position, header, data = len(PNG_SIGNATURE), None, b''
    while position < len(content):
        length, name = struct.unpack_from('>I4s', content, position)
        body = content[position + 8:position + 8 + length]
        position += 12 + length
        if name == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif name == b'IDAT':
            data += body
    width, height, depth, kind, _, _, interlace = header
    if depth != 8 or kind not in PNG_PIXEL_BYTES or interlace:
        raise ValueError(f'unsupported PNG: depth {depth}, color type {kind}, interlace {interlace}')
    size = PNG_PIXEL_BYTES[kind]
    stride = width * size
    raw = zlib.decompress(data)
    pixels = bytearray()
    previous = bytearray(stride)
    for start in range(0, height * (stride + 1), stride + 1):
        way, line = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        if way == 1:
            for index in range(size, stride):
                line[index] = (line[index] + line[index - size]) & 0xff
        elif way == 2:
            line = bytearray((value + up) & 0xff for value, up in zip(line, previous))
        elif way in (3, 4):
            for index in range(stride):
                left = line[index - size] if index >= size else 0
                if way == 3:
                    near = (left + previous[index]) // 2
                else:
                    near = _paeth(left, previous[index], previous[index - size] if index >= size else 0)
                line[index] = (line[index] + near) & 0xff
        pixels += line
        previous = line
    return Image(width, height, size, bytes(pixels))


def snapshot(home):
    """The modification time of every file in the player's own folder and of the game's preference files."""
    library = Path(home) / 'Library'
    paths = list(library.glob('Preferences/org.counterstrikeextended*.plist'))
    for folder, folders, files in os.walk(library / 'Application Support' / 'CounterStrikeExtended'):
        # A link to a folder is listed as a folder, and is not followed.
        links = [name for name in folders if os.path.islink(os.path.join(folder, name))]
        paths += [os.path.join(folder, name) for name in files + links]
    times = {}
    for path in paths:
        try:
            times[str(path)] = os.lstat(path).st_mtime_ns
        except FileNotFoundError:
            pass
    return times


def compare(before, after):
    """What differs between two snapshots, one line a file."""
    return ([f'added {path}' for path in sorted(after.keys() - before.keys())]
            + [f'changed {path}' for path in sorted(before.keys() & after.keys()) if before[path] != after[path]]
            + [f'removed {path}' for path in sorted(before.keys() - after.keys())])


def judge_folder(files, changes, foreign_pids):
    """The status and value of the check of the player's folder."""
    if not changes:
        return 'ok', f'{files} files unchanged'
    listed = '; '.join(changes[:LISTED_CHANGES])
    if len(changes) > LISTED_CHANGES:
        listed += f'; and {len(changes) - LISTED_CHANGES} more'
    if foreign_pids:
        return 'skip', (f'another game is running (process {", ".join(map(str, sorted(foreign_pids)))}), which may '
                        f'have made the {len(changes)} change(s): {listed}')
    return 'fail', f'{len(changes)} change(s): {listed}'


def _full_screen(sample):
    """Whether a full-screen application has the main display, where the game would put its window.

    Its Space is then on screen, and a window on the desktop is not. A full-screen window reaches into the place of
    the menu bar, which other windows of the ordinary level, 0, cannot.
    """
    return any(window[5] == 0 and window[1:5] == sample['display'] for window in sample['windows'])


def judge_screen(observation):
    """The status and value of the three checks of the screen: windows, the frontmost application and the Dock."""
    samples, game = observation.samples, observation.game_pids
    problem = observation.problem
    if not problem and not samples:
        problem = 'the screen was never sampled'
    if not problem and not game:
        problem = 'no process of the game was seen'
    # On a desktop some program always has a window and one is always in front.
    if not problem and not (any(sample['windows'] for sample in samples)
                            and any(sample['front'] is not None for sample in samples)):
        problem = 'the sampler saw no window or no frontmost application at all'
    if problem:
        return [('fail', problem)] * 3
    seen = f'in {len(samples)} samples'
    windows = [window for sample in samples for window in sample['windows'] if window[0] in game]
    in_front = sum(sample['front'] in game for sample in samples)
    in_dock = sum(bool(game.intersection(sample['regular'])) for sample in samples)
    with_window = sum(any(window[0] in game for window in sample['windows']) for sample in samples)
    if windows:
        window = ('fail', f'a window of the game, {windows[0][3]:g}x{windows[0][4]:g}, was on screen in {with_window} '
                          f'of {len(samples)} samples')
    elif all(_full_screen(sample) for sample in samples):
        window = ('skip', 'a full-screen application had the main display throughout, so a window of the game would '
                          'not have been on screen; run again with the desktop in front')
    else:
        window = ('ok', f'no window of the {len(game)} process(es) of the game {seen}')
    return [
        window,
        ('fail', f'the game was in front in {in_front} of {len(samples)} samples') if in_front
        else ('ok', f'the game was never in front {seen}'),
        ('fail', f'the game was in the Dock in {in_dock} of {len(samples)} samples') if in_dock
        else ('ok', f'the game was never in the Dock {seen}'),
    ]


def processes():
    """The parent and command line of every process, by ID."""
    ps = subprocess.run([PS, '-axww', '-o', 'pid=,ppid=,command='], capture_output=True, text=True, errors='replace',
                        start_new_session=True, check=True)
    result = {}
    for line in ps.stdout.splitlines():
        fields = line.split(None, 2)
        if len(fields) == 3:
            result[int(fields[0])] = (int(fields[1]), fields[2])
    return result


def classify(table, root):
    """The IDs of the games under root with their child processes, and those of other games."""
    # The game is given its client folder, and the embedded browser its storage folder.
    marks = (f'-automation {root}{os.sep}', f'--cse-storage={root}{os.sep}')
    game = {pid for pid, (_, command) in table.items() if any(mark in command for mark in marks)}
    while True:
        children = {pid for pid, (parent, _) in table.items() if parent in game} - game
        if not children:
            break
        game |= children
    foreign = {pid for pid, (_, command) in table.items() if pid not in game and GAME_PROGRAM.match(command)}
    return game, foreign


class Sampler:
    """Watches the screen and the processes from start() to stop()."""

    def __init__(self, root):
        self.root = root
        self.log = root / 'screen.jsonl'
        self.errors = root / 'screen-errors.log'
        self.game_pids = set()
        self.foreign_pids = set()
        self.problem = None
        self.screen = None
        self.ended = threading.Event()
        self.watcher = threading.Thread(target=self._watch, daemon=True)

    def _look(self):
        game, foreign = classify(processes(), self.root)
        self.game_pids |= game
        self.foreign_pids |= foreign

    def _watch(self):
        try:
            while not self.ended.wait(SAMPLE_SECONDS):
                self._look()
        except Exception as error:
            self.problem = f'cannot list the processes: {error}'

    def start(self):
        """Returns once the first sample of the screen is there."""
        self._look()
        with self.log.open('wb') as output, self.errors.open('wb') as errors:
            self.screen = subprocess.Popen([OSASCRIPT, '-l', 'JavaScript', '-e', SAMPLER_SCRIPT, str(SAMPLE_SECONDS),
                                            str(SAMPLER_SECONDS)], stdin=subprocess.DEVNULL, stdout=output,
                                           stderr=errors, start_new_session=True)
        self.watcher.start()
        deadline = time.monotonic() + SAMPLER_START_SECONDS
        while not self.log.stat().st_size and self.screen.poll() is None and time.monotonic() < deadline:
            time.sleep(SAMPLE_SECONDS)

    def stop(self):
        self.ended.set()
        if self.watcher.is_alive():
            self.watcher.join()
        problem, samples = self.problem, []
        if self.screen is not None:
            if self.screen.poll() is not None:
                problem = f'the screen sampler ended: {self.errors.read_text(errors="replace").strip()[-300:]}'
            self.screen.kill()
            self.screen.wait()
            # The last line may be cut short.
            for line in self.log.read_bytes().split(b'\n')[:-1]:
                samples.append(json.loads(line))
        return Observation(samples, self.game_pids, self.foreign_pids, problem)


def frame_rate(console):
    """The frames a second of a game whose host_speeds prints a line a frame."""
    time.sleep(FRAME_SETTLE_SECONDS)
    start, offset = time.monotonic(), console.stat().st_size
    time.sleep(FRAME_SECONDS)
    seconds = time.monotonic() - start
    with console.open('rb') as stream:
        stream.seek(offset)
        return stream.read().count(FRAME_LINE) / seconds


def dialog_open(dump):
    """Whether a vgui_dump lists the Options dialog, and not only the menu item that opens it."""
    # The end of the dialog's panel path.
    return any('/OptionsDialog"' in line for line in dump)


class _Selftest:
    def __init__(self, root, runtime, interrupts, report):
        self.root = root
        self.runtime = runtime
        self.interrupts = interrupts
        self.report = report
        self.checks = {}
        # The sessions whose start succeeded.
        self.started = []
        # The tool processes that have not been waited for.
        self.running = []
        self.environment = {**os.environ, ROOT_VARIABLE: str(root)}

    def check(self, name, passed, value):
        self.record(name, 'ok' if passed else 'fail', value)

    def record(self, name, status, value):
        value = ' '.join(str(value).split())
        self.checks[name] = {'name': name, 'status': status, 'value': value}
        self.report(f'{status:<5} {name:<14} {value}')

    def begin(self, *arguments, session=None):
        command = [sys.executable, str(TOOL), '--json', *(['--session', session] if session else []), *arguments]
        # A signal to this process leaves the tool to finish what it is doing; cleanup interrupts it in order.
        with self.interrupts.deferred():
            process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True,
                                       env=self.environment, start_new_session=True)
            self.running.append(process)
        return process

    def finish(self, process):
        """The JSON object of the tool."""
        output, _ = process.communicate(timeout=TOOL_SECONDS)
        self.running.remove(process)
        try:
            result = json.loads(output)
        except ValueError:
            raise PlaytestError(f'the tool exited with {process.returncode} and printed {output!r}') from None
        if not result['ok']:
            raise PlaytestError(result['error'])
        return result

    def tool(self, *arguments, session=None):
        return self.finish(self.begin(*arguments, session=session))

    def start_arguments(self):
        runtime = ['--runtime', self.runtime] if self.runtime else []
        return ['start', '--idle-timeout', str(IDLE_SECONDS), *runtime]

    def capture(self, session, name):
        path = self.root / name
        self.tool('screenshot', str(path), session=session)
        return read_png(path.read_bytes())

    def dump(self, session):
        return self.tool('menu', 'vgui_dump', session=session)['lines']

    def drive(self):
        first, second = SESSIONS
        started = time.monotonic()
        result = self.tool(*self.start_arguments(), session=first)
        self.started.append(first)
        took = time.monotonic() - started
        self.check('start', result['settled'], f'menu drawn after {took:.1f} s'
                   + ('' if result['settled'] else ', and still changing'))

        menu = self.capture(first, 'menu.png')
        colors = menu.colors()
        self.check('screenshot', (menu.width, menu.height) == IMAGE_SIZE and colors > MINIMUM_COLORS,
                   f'{menu.width}x{menu.height}, {colors} colors')

        before = self.dump(first)
        self.tool('menu', 'vgui_click command=OpenOptionsDialog', session=first)
        self.tool('menu', 'vgui_waitfor OptionsDialog', session=first)
        after = self.dump(first)
        changed = menu.changed(self.capture(first, 'options.png'))
        opened = dialog_open(after) and not dialog_open(before)
        self.check('options', opened and changed >= MINIMUM_CHANGE,
                   f'vgui_dump went from {len(before)} to {len(after)} lines, {changed:.0%} of the pixels changed')

        # Before the second game starts, so that this one has the machine to itself.
        self.tool('run', 'host_speeds 1', session=first)
        rate = frame_rate(self.root / first / 'console.log')
        self.tool('run', 'host_speeds 0', session=first)
        self.check('frame-rate', rate >= MINIMUM_FRAME_RATE, f'{rate:.1f} frames a second')

        time.sleep(max(0.0, started + START_GAP_SECONDS - time.monotonic()))
        self.tool(*self.start_arguments(), session=second)
        self.started.append(second)
        running = [entry['name'] for entry in self.tool('list')['sessions'] if entry['state'] == 'running']
        echoes = [self.begin('run', f'echo only-{name}', session=name) for name in SESSIONS]
        outputs = [self.finish(process)['output'].strip() for process in echoes]
        untouched = not dialog_open(self.dump(second))
        separate = (outputs == [f'only-{name}' for name in SESSIONS] and untouched)
        self.check('sessions', running == list(SESSIONS) and separate,
                   f'{len(running)} running; each printed its own line: {outputs}; '
                   f'Options open in {second}: {"no" if untouched else "yes"}')

    def left_over(self):
        deadline = time.monotonic() + EXIT_SECONDS
        while True:
            game, _ = classify(processes(), self.root)
            if not game or time.monotonic() >= deadline:
                return game
            time.sleep(SAMPLE_SECONDS)

    def stop_all(self):
        # A tool that an interrupt left running stops its own game when it is interrupted in turn.
        for process in list(self.running):
            process.send_signal(signal.SIGINT)
            try:
                self.finish(process)
            except (PlaytestError, subprocess.TimeoutExpired):
                process.kill()
        stopped = self.tool('stop', '--all')['stopped']
        left = self.left_over()
        self.check('stop-all', set(self.started) <= set(stopped) and not left,
                   f'stopped {len(stopped)} session(s), {len(left)} process(es) left'
                   + (f': {sorted(left)}' if left else ''))


def run_selftest(repository, home, runtime, keep, interrupts, report):
    """Runs the checks, handing each line to report as soon as it is known.

    Returns the checks as dicts, and the folder with the logs and images when it was kept, or else None.
    """
    root = Path(repository).resolve() / ROOT_FOLDER / f'{time.strftime("%Y%m%d-%H%M%S")}-{os.getpid()}'
    root.mkdir(parents=True)
    test = _Selftest(root, os.path.abspath(runtime) if runtime else None, interrupts, report)
    before = snapshot(home)
    sampler = Sampler(root)
    observation = None
    error = None
    try:
        try:
            sampler.start()
            test.drive()
        except KeyboardInterrupt:
            error = 'interrupted'
        except Exception as failure:
            error = str(failure) or type(failure).__name__
        finally:
            # Nothing interrupts the cleanup.
            interrupts.armed = False
            for name in DRIVEN_CHECKS:
                if name not in test.checks:
                    test.record(name, 'fail' if error else 'skip', error or 'not run')
                    error = None
            try:
                test.stop_all()
            except Exception as failure:
                test.check('stop-all', False, failure)
        time.sleep(AFTER_STOP_SECONDS)
    finally:
        observation = sampler.stop()
    for name, (status, value) in zip(('hidden-window', 'frontmost', 'dock'), judge_screen(observation)):
        test.record(name, status, value)
    test.record('player-folder', *judge_folder(len(before), compare(before, snapshot(home)), observation.foreign_pids))
    if not keep and not any(check['status'] == 'fail' for check in test.checks.values()):
        shutil.rmtree(root)
        try:
            root.parent.rmdir()
        except OSError:
            pass  # Folders of other runs.
        root = None
    return list(test.checks.values()), root
