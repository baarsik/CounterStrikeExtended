"""Proves on the built game that a session stays out of the way of the person at the computer and does its work.

It runs tools/playtest.py as a user would, with a session root of its own, while it watches the screen (through a
JavaScript for Automation script) and the processes (through ps). Needs macOS.
"""
from collections import namedtuple
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
import zlib

from .session import RECORD_NAME, PlaytestError

TOOL = Path(__file__).resolve().parents[1] / 'playtest.py'
ROOT_VARIABLE = 'CSE_PLAYTEST_ROOT'
ROOT_FOLDER = Path('build', 'playtest-selftest')
SESSIONS = ('selftest-a', 'selftest-b')
# In the order of the lines of a run.
CHECKS = ('start', 'screenshot', 'options', 'frame-rate', 'sessions', 'public-server', 'stop-all', 'hidden-window',
          'frontmost', 'dock', 'player-folder')
# The checks that need a running game; after a failure the later ones of these are not run.
DRIVEN_CHECKS = CHECKS[:6]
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
# An address that is reserved for documentation (RFC 5737), so that nothing is there should the game try to join it.
PUBLIC_ADDRESS = '192.0.2.1:27015'
# What the game prints when it refuses a public server.
REFUSAL = 'Headless sessions connect only to local servers.'
REFUSAL_SECONDS = 5.0
SAMPLE_SECONDS = 0.25
# Fewer samples than this while the game ran prove nothing, and neither does a sampler that stops for longer than this.
MINIMUM_SAMPLES = 4
MAXIMUM_GAP_SECONDS = 2.0
# The part of the samples in the game's lifetime that must have a desktop to look at.
MINIMUM_DESKTOP = 0.8
# Window levels: the menu bar, and what the window server puts behind a full-screen application, one above the desktop.
MENU_BAR_LEVEL = 24
BACKDROP_LEVEL = -2147483622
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
# The programs of a game, as built and as distributed. Not the dedicated server, hlds.
GAME_PROGRAMS = ('hl', 'CSEGameEntry')
PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'
# The bytes of a pixel of the two kinds of 8-bit color image.
PNG_PIXEL_BYTES = {2: 3, 6: 4}
# Writes a line of JSON four times a second: the time, the bounds of the displays, the windows on screen as [owner, x,
# y, width, height, level], the frontmost application and the applications that are in the Dock. None of this needs the
# Screen Recording permission.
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
        const displays = $.NSScreen.screens.js.map(screen => {
            const bounds = $.CGDisplayBounds(screen.deviceDescription.objectForKey('NSScreenNumber').unsignedIntValue);
            return [bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height];
        });
        const workspace = $.NSWorkspace.sharedWorkspace;
        const regular = workspace.runningApplications.js
            .filter(a => a.activationPolicy == $.NSApplicationActivationPolicyRegular).map(a => a.processIdentifier);
        const front = workspace.frontmostApplication;
        const line = JSON.stringify({t: Date.now() / 1000, displays: displays, windows: windows,
            front: front.isNil() ? null : front.processIdentifier, regular: regular}) + '\\n';
        output.writeData($(line).dataUsingEncoding($.NSUTF8StringEncoding));
        // AppKit learns of changes only while the run loop runs.
        $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(interval));
    }
}
'''

# The fields of a sample of the screen.
SAMPLE_FIELDS = frozenset(('t', 'displays', 'windows', 'front', 'regular'))

# What the screen sampler and the process list saw during a run. problem says why the samples cannot be trusted,
# lifetime is when a process of the game was first and last seen, end is when the sampling ended and bad counts the
# samples that could not be read.
Observation = namedtuple('Observation', 'samples game_pids foreign_pids problem lifetime end bad')
# A line of the process list. program is the path the process was run by.
Process = namedtuple('Process', 'parent started program command')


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


def _player_folder(home):
    return Path(home) / 'Library' / 'Application Support' / 'CounterStrikeExtended'


def _unless_missing(error):
    if not isinstance(error, FileNotFoundError):
        raise error


def snapshot(home):
    """The modification time of every file in the player's own folder and of the game's preference files.

    Raises OSError when a part of them cannot be read: it must not look like an empty one.
    """
    paths = []
    try:
        with os.scandir(Path(home) / 'Library' / 'Preferences') as entries:
            paths = [entry.path for entry in entries
                     if entry.name.startswith('org.counterstrikeextended') and entry.name.endswith('.plist')]
    except FileNotFoundError:
        pass
    for folder, folders, files in os.walk(_player_folder(home), onerror=_unless_missing):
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


def judge_folder(exists, files, changes, foreign_pids):
    """The status and value of the check of the player's folder. exists says whether there is such a folder."""
    if not changes:
        value = f'{files} files unchanged'
        return 'ok', value if exists else f"the player's folder does not exist; {value}"
    listed = '; '.join(changes[:LISTED_CHANGES])
    if len(changes) > LISTED_CHANGES:
        listed += f'; and {len(changes) - LISTED_CHANGES} more'
    if foreign_pids:
        return 'skip', (f'another game is running (process {", ".join(map(str, sorted(foreign_pids)))}), which may '
                        f'have made the {len(changes)} change(s): {listed}')
    return 'fail', f'{len(changes)} change(s): {listed}'


def _shows_desktop(display, windows):
    """Whether a desktop is in front on the display, so that a new window there would be on screen.

    A desktop has the menu bar. A full-screen application has none, wherever its window starts, and the menu bar that
    slides in over it comes with the backdrop still there. A menu bar that hides itself reads as no desktop.
    """
    x, y, width, _ = display
    menu_bar = any(window[5] == MENU_BAR_LEVEL and window[1:4] == [x, y, width] for window in windows)
    return menu_bar and not any(window[5] == BACKDROP_LEVEL and window[1:5] == display for window in windows)


def _display_names(displays, numbers):
    """Names the displays of these numbers; displays holds the bounds of each by its number."""
    return ', '.join(f'display {number + 1} ({displays[number][2]:g}x{displays[number][3]:g})' for number in numbers)


def _alive(observation):
    """The samples taken while the game ran."""
    first, last = observation.lifetime
    return [sample for sample in observation.samples if first <= sample['t'] <= last]


def _sampling_problem(observation):
    """Why the samples say nothing about the game, or None."""
    if observation.problem:
        return observation.problem
    if not observation.samples:
        return 'the screen was never sampled'
    if not observation.game_pids:
        return 'no process of the game was seen'
    # On a desktop some program always has a window and one is always in front.
    if not (any(sample['windows'] for sample in observation.samples)
            and any(sample['front'] is not None for sample in observation.samples)):
        return 'the sampler saw no window or no frontmost application at all'
    times = [sample['t'] for sample in observation.samples]
    if len(_alive(observation)) < MINIMUM_SAMPLES:
        return f'only {len(_alive(observation))} samples were taken while the game ran'
    if times[0] - observation.lifetime[0] > MAXIMUM_GAP_SECONDS:
        return f'the sampling started {times[0] - observation.lifetime[0]:.1f} s after the game'
    gap = max(later - earlier for earlier, later in zip(times, times[1:]))
    if gap > MAXIMUM_GAP_SECONDS:
        return f'the screen was not sampled for {gap:.1f} s'
    if observation.end - times[-1] > MAXIMUM_GAP_SECONDS:
        return f'the sampling stopped {observation.end - times[-1]:.1f} s before the end'
    return None


def _judge_windows(observation):
    """The status and value of the check that no window of the game was on screen."""
    samples, game = observation.samples, observation.game_pids
    shown = [[window for window in sample['windows'] if window[0] in game] for sample in samples]
    shown = [windows for windows in shown if windows]
    # A window that was seen was there, whatever else is wrong with the sampling.
    if shown:
        return 'fail', (f'a window of the game, {shown[0][0][3]:g}x{shown[0][0][4]:g}, was on screen in {len(shown)} '
                        f'of {len(samples)} samples')
    problem = _sampling_problem(observation)
    if problem:
        return 'fail', problem
    alive = _alive(observation)
    # The game may put its window on any display, so each of them needs its desktop.
    desktops = [[_shows_desktop(display, sample['windows']) for display in sample['displays']] for sample in alive]
    # A sample without displays shows no desktop.
    judged = sum(bool(desktop) and all(desktop) for desktop in desktops)
    total = len(alive) + observation.bad
    # Displays can be connected during the run.
    displays = {number: display for sample in alive for number, display in enumerate(sample['displays'])}
    unreadable = f' ({observation.bad} unreadable)' if observation.bad else ''
    if judged < MINIMUM_DESKTOP * total:
        hidden = sorted({number for desktop in desktops for number, visible in enumerate(desktop) if not visible})
        where = f'; no desktop on {_display_names(displays, hidden)}' if hidden else ''
        return 'skip', (f'a desktop was on every display in {judged} of {total} samples while the game ran'
                        f'{unreadable}, {MINIMUM_DESKTOP:.0%} needed{where}; leave full screen and run again')
    return 'ok', (f'no window of the {len(game)} process(es) of the game in {judged} of {total} samples with a desktop '
                  f'on {_display_names(displays, sorted(displays))}{unreadable}')


def judge_screen(observation):
    """The status and value of the three checks of the screen: windows, the frontmost application and the Dock."""
    window = _judge_windows(observation)
    problem = _sampling_problem(observation)
    if problem:
        return [window, ('fail', problem), ('fail', problem)]
    samples, game = observation.samples, observation.game_pids
    seen = f'in {len(samples)} samples' + (f' ({observation.bad} unreadable)' if observation.bad else '')
    in_front = sum(sample['front'] in game for sample in samples)
    in_dock = sum(bool(game.intersection(sample['regular'])) for sample in samples)
    return [
        window,
        ('fail', f'the game was in front in {in_front} of {len(samples)} samples') if in_front
        else ('ok', f'the game was never in front {seen}'),
        ('fail', f'the game was in the Dock in {in_dock} of {len(samples)} samples') if in_dock
        else ('ok', f'the game was never in the Dock {seen}'),
    ]


def _ps(columns):
    # The C locale for times only, so that paths are printed as they are.
    environment = {name: value for name, value in os.environ.items() if name != 'LC_ALL'}
    environment.update(LC_TIME='C', TZ='UTC0')
    return subprocess.run([PS, '-axww', '-o', columns], capture_output=True, text=True, errors='replace',
                          env=environment, start_new_session=True, check=True).stdout.splitlines()


def processes():
    """Every process by its ID."""
    programs = {}
    for line in _ps('pid=,comm='):
        pid, _, program = line.strip().partition(' ')
        programs[int(pid)] = program.strip()
    result = {}
    # The start time is five words.
    for line in _ps('pid=,ppid=,lstart=,command='):
        fields = line.split(None, 7)
        if len(fields) == 8:
            pid = int(fields[0])
            result[pid] = Process(int(fields[1]), ' '.join(fields[2:7]), programs.get(pid, ''), fields[7])
    return result


def _is_playtest_session(command):
    """A game that keeps away from the player's folders, so that no change there may be put down to it."""
    words = command.split()
    return '-headless' in words and '-automation' in words


def classify(table, root):
    """The IDs of the games under root with their child processes, and those of other games."""
    # The game is given its client folder, and the embedded browser its storage folder.
    marks = (f'-automation {root}{os.sep}', f'--cse-storage={root}{os.sep}')
    game = {pid for pid, process in table.items() if any(mark in process.command for mark in marks)}
    while True:
        children = {pid for pid, process in table.items() if process.parent in game} - game
        if not children:
            break
        game |= children
    foreign = {pid for pid, process in table.items()
               if pid not in game and os.path.basename(process.program) in GAME_PROGRAMS
               and not _is_playtest_session(process.command)}
    return game, foreign


def _read_sample(line):
    """A sample of the screen, or None when the line is not one."""
    try:
        sample = json.loads(line)
    except ValueError:
        return None
    return sample if isinstance(sample, dict) and SAMPLE_FIELDS <= sample.keys() else None


class Sampler:
    """Watches the screen and the processes from start() to stop()."""

    def __init__(self, root):
        self.root = root
        self.log = root / 'screen.jsonl'
        self.errors = root / 'screen-errors.log'
        # The start time of every process of the game that was seen, by its ID.
        self.seen = {}
        self.lifetime = None
        self.foreign_pids = set()
        self.problem = None
        self.screen = None
        self.ended = threading.Event()
        self.watcher = threading.Thread(target=self._watch, daemon=True)

    def _look(self):
        table = processes()
        game, foreign = classify(table, self.root)
        if game:
            now = time.time()
            self.lifetime = (self.lifetime[0] if self.lifetime else now, now)
        self.seen.update((pid, table[pid].started) for pid in game)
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
        end = time.time()
        problem, samples, bad = self.problem, [], 0
        if self.screen is not None:
            if self.screen.poll() is not None:
                problem = f'the screen sampler ended: {self.errors.read_text(errors="replace").strip()[-300:]}'
            self.screen.kill()
            self.screen.wait()
            # The last line may be cut short.
            for line in self.log.read_bytes().split(b'\n')[:-1]:
                sample = _read_sample(line)
                if sample is None:
                    bad += 1
                else:
                    samples.append(sample)
        return Observation(samples, set(self.seen), self.foreign_pids, problem, self.lifetime, end, bad)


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


def refused(console, offset):
    """Whether the game prints the refusal of a public server, after offset in its console, within REFUSAL_SECONDS."""
    deadline = time.monotonic() + REFUSAL_SECONDS
    while True:
        with console.open('rb') as stream:
            stream.seek(offset)
            if REFUSAL.encode('ascii') in stream.read():
                return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(SAMPLE_SECONDS)


class _Selftest:
    def __init__(self, root, runtime, interrupts, report, sampler, others=()):
        self.sampler = sampler
        # The sessions of the person that run beside the self-test.
        self.others = list(others)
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
        beside = f'; {len(self.others)} other session(s) running: {", ".join(self.others)}' if self.others else ''
        self.check('frame-rate', rate >= MINIMUM_FRAME_RATE, f'{rate:.1f} frames a second{beside}')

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

        console = self.root / first / 'console.log'
        offset = console.stat().st_size
        self.tool('run', f'connect {PUBLIC_ADDRESS}', session=first)
        passed = refused(console, offset)
        self.check('public-server', passed, f'connect {PUBLIC_ADDRESS} was {"" if passed else "not "}refused')

    def left_over(self):
        deadline = time.monotonic() + EXIT_SECONDS
        while True:
            table = processes()
            game, _ = classify(table, self.root)
            # Also those seen earlier, such as helpers whose game has ended. The start time tells an ID that has passed
            # to another program.
            game |= {pid for pid, started in self.sampler.seen.copy().items()
                     if pid in table and table[pid].started == started}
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
        # A start that failed after its launch has stopped its game itself, and left the record of it.
        launched = any((self.root / name / RECORD_NAME).exists() for name in SESSIONS)
        if not (launched or stopped or left):
            self.record('stop-all', 'skip', 'nothing was started')
            return
        if self.started or stopped:
            value = f'stopped {len(stopped)} session(s), {len(left)} process(es) left'
        else:
            value = f'the failed start left {len(left)} process(es)'
        self.check('stop-all', set(self.started) <= set(stopped) and not left,
                   value + (f': {sorted(left)}' if left else ''))


def _player_check(home, before, foreign_pids):
    """The status and value of the check of the player's folder. before is its snapshot, or why there is none."""
    try:
        if isinstance(before, OSError):
            raise before
        changes = compare(before, snapshot(home))
        return judge_folder(_player_folder(home).exists(), len(before), changes, foreign_pids)
    except OSError as error:
        return 'fail', f"cannot read the player's files: {error}"


def run_selftest(repository, home, runtime, keep, interrupts, report, others=()):
    """Runs the checks, handing each line to report as soon as it is known.

    Returns the checks as dicts, and the folder with the logs and images when it was kept, or else None.
    """
    root = Path(repository).resolve() / ROOT_FOLDER / f'{time.strftime("%Y%m%d-%H%M%S")}-{os.getpid()}'
    root.mkdir(parents=True)
    try:
        before = snapshot(home)
    except OSError as error:
        before = error
    sampler = Sampler(root)
    test = _Selftest(root, os.path.abspath(runtime) if runtime else None, interrupts, report, sampler, others)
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
    test.record('player-folder', *_player_check(home, before, observation.foreign_pids))
    if not keep and not any(check['status'] == 'fail' for check in test.checks.values()):
        shutil.rmtree(root)
        try:
            root.parent.rmdir()
        except OSError:
            pass  # Folders of other runs.
        root = None
    return list(test.checks.values()), root
