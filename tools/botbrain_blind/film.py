"""Films the clips of a test: players of HLTV recordings through their own eyes, by a patched copy of the client.

The client runs hidden through tools/playtest.py. The first picture of a clip shows the server's time that the key
names. sealed/logs/<id>.log tells where the picture was and looked in each frame. A clip that is there with a whole log
is not filmed again. Clips are made recording by recording, the recordings in random order, and no id is printed but of
clips that failed: clips named one after another would be of one source. Their files hold no dates.
"""
import json
import os
import random
import signal
import subprocess
import sys
import time

from botbrain_blind import programs, record, rows
from botbrain_blind.settings import SettingsError, stamp

SESSION = 'blind-film'
PLAYTEST = programs.ROOT / 'tools/playtest.py'
SESSION_FOLDER = programs.ROOT / 'build/playtest' / SESSION
USER = SESSION_FOLDER / 'user/cstrike'
CONFIG = programs.HERE / 'film/film.cfg'
WIDTH, HEIGHT, RATE = 1280, 720, 60
# Frames before a clip, in which the view, the weapon and the effects settle.
LEAD = 5 * RATE
IDLE_SECONDS = 900
TRIES = 3
# The picture is ex_interp (film.cfg) behind the newest frame of the recording. What else frames hold waits for it:
# messages for the first frame after it, the players' states for the one nearest to it.
ENVIRONMENT = {**os.environ, 'CSE_FILM_MESSAGE_DELAY': '0.2', 'CSE_FILM_STATE_DELAY': '0.175'}


class Trouble(Exception):
    pass


def say(line):
    print(time.strftime('%H:%M:%S'), line, flush=True)


def own_pid():
    try:
        session = json.loads((SESSION_FOLDER / 'session.json').read_text())
        return None if session.get('stopped') else session['pid']
    except (OSError, ValueError, KeyError):
        return None


def playtest(*arguments, timeout=180):
    done = subprocess.run([sys.executable, '-B', str(PLAYTEST), '--json', '--session', SESSION, *arguments],
                          capture_output=True, text=True, env=ENVIRONMENT, timeout=timeout)
    try:
        answer = json.loads(done.stdout)
    except ValueError as error:
        raise Trouble(f'playtest {arguments[0]}: {done.stdout[-300:]} {done.stderr[-300:]}') from error
    if not answer['ok']:
        raise Trouble(f'playtest {arguments[0]}: {answer["error"]}')
    return answer.get('output', '')


def running():
    done = subprocess.run([sys.executable, '-B', str(PLAYTEST), '--json', 'list'], capture_output=True, text=True)
    return any(session['name'] == SESSION and session['state'] in ('running', 'not responding')
               for session in json.loads(done.stdout).get('sessions', []))


def stop():
    try:
        playtest('stop')
    except (Trouble, subprocess.TimeoutExpired) as error:
        say(f'stop: {error}')


def wait_until_free():
    while why := record.in_the_way(but=(own_pid(),)):
        if own_pid() and running():
            say(f'stopping the client: {why}')
            stop()
        say(f'waiting: {why}')
        time.sleep(20)


def complete(log, frames):
    """Whether a log tells of a whole clip."""
    try:
        lines = log.read_text().splitlines()
    except OSError:
        return False
    return bool(lines) and lines[-1] == 'END done' and sum(line.startswith('F ') for line in lines) == frames


def frames_of(clip):
    return round(clip['seconds'] * RATE)


class Client:
    def __init__(self, folder):
        self.folder = folder
        self.demo = None
        self.count = 0

    def show(self, demo):
        """Opens a recording. The game sees a copy under a name that says nothing."""
        if not running():
            wait_until_free()
            say('starting the client')
            playtest('start', '--runtime', str(programs.CLIENT / 'build/runtime-macos-arm64-release'),
                     '--config', str(CONFIG), '--size', f'{WIDTH}x{HEIGHT}', '--idle-timeout', str(IDLE_SECONDS))
            self.demo = None
        if demo == self.demo:
            return
        USER.mkdir(parents=True, exist_ok=True)
        for old in USER.glob('film-*.dem'):
            old.unlink()
        self.count += 1
        name = f'film-{os.getpid()}-{self.count}'
        if subprocess.run(['cp', '-c', demo, str(USER / f'{name}.dem')], capture_output=True).returncode:
            raise Trouble('the recording cannot be copied')
        playtest('run', f'viewdemo {name}')
        self.demo = demo
        # Without the clock the recording is read as fast as the Mac can.
        time.sleep(1)
        playtest('run', f'host_framerate {1 / RATE:.6f}')

    def film(self, name, clip):
        frames = frames_of(clip)
        out = self.folder.clips / f'{name}.mp4'
        log = self.folder.logs / f'{name}.log'
        work = self.folder.work
        for place in (self.folder.clips, self.folder.logs, work):
            place.mkdir(parents=True, exist_ok=True)
        self.show(clip['demo'])
        pictures, draft = work / f'{os.getpid()}.rgb', work / f'{os.getpid()}.mp4'
        pictures.unlink(missing_ok=True)
        os.mkfifo(pictures)
        encoder = subprocess.Popen([str(programs.program('clip')), 'encode', str(pictures), str(draft), str(WIDTH),
                                    str(HEIGHT), str(frames)],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            for _ in range(80):
                answer = playtest('run', f'film {clip["slot"]} {clip["start"]:.4f} {frames} {LEAD} {pictures} {log}')
                if 'not ready' not in answer:
                    break
                time.sleep(0.5)
            if 'film: started' not in answer:
                raise Trouble(f'the client does not film: {answer.strip()[-200:]}')
            output, _ = encoder.communicate(timeout=300)
            if encoder.returncode or not complete(log, frames):
                raise Trouble(f'no complete clip: {output.strip()[-200:]}')
        finally:
            if encoder.poll() is None:
                encoder.kill()
                encoder.wait()
            pictures.unlink(missing_ok=True)
            for left in work.glob(f'{os.getpid()}.mp4.sb-*'):
                left.unlink()
        os.replace(draft, out)
        os.utime(out, (0, 0))


def to_film(folder, key, spares=True):
    """The clips that lack a film or its log, by recording and time; spare ones last. The recordings come in an order
    that says nothing."""
    def filmed(name, clip):
        return (folder.clips / f'{name}.mp4').exists() and complete(folder.logs / f'{name}.log', frames_of(clip))

    todo = {name: clip for name, clip in key['clips'].items()
            if (spares or not clip['spare']) and not filmed(name, clip)}
    demos = sorted({clip['demo'] for clip in key['clips'].values()})
    random.Random(f'{key["seed"]} film').shuffle(demos)
    order = {demo: at for at, demo in enumerate(demos)}
    return dict(sorted(todo.items(), key=lambda item: (item[1]['spare'], order[item[1]['demo']], item[1]['start'])))


def refuse_other_recordings(clips):
    """The recordings have to be there, playable, and the very files that the pairs were drawn from."""
    files = {clip['demo']: clip['demo_file'] for clip in clips}
    there = [demo for demo in files if os.path.isfile(demo) and rows.protocol_of(demo) == rows.PROTOCOL]
    if len(there) < len(files):
        raise SettingsError(f'{len(files) - len(there)} recordings are not there or not of protocol {rows.PROTOCOL}')
    if other := sum(stamp(demo)[1:] != files[demo] for demo in there):
        raise SettingsError(f'{other} recordings were changed since the pairs were drawn; "pick --again" draws new '
                            'ones')


def film(folder, dry=False, spares=True):
    key = folder.read_key()
    todo = to_film(folder, key, spares)
    refuse_other_recordings(todo.values())
    demos = {clip['demo'] for clip in todo.values()}
    print(f'{len(todo)} of {len(key["clips"])} clips to film, from {len(demos)} recordings')
    if dry or not todo:
        return True
    if any(sign.isspace() for sign in str(folder.root)):
        raise SettingsError(f'{folder.root}: the client takes no path with a blank')
    programs.program('clip')
    if not programs.CLIENT.exists():
        raise SettingsError('the client that films is not built: python3 tools/botbrain_blind.py build client')
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    folder.work.mkdir(parents=True, exist_ok=True)
    # Not on Windows, where the other steps load this file too.
    import fcntl
    client, failed = Client(folder), []
    # Two at once, even of two tests, would stop each other's client.
    with open(programs.OUT / 'film.lock', 'w') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise SettingsError('clips are being filmed already') from error
        try:
            for number, (name, clip) in enumerate(todo.items(), 1):
                began = time.time()
                if film_one(client, name, clip, number):
                    say(f'{number} of {len(todo)}: {time.time() - began:.1f} s')
                else:
                    failed.append(name)
        finally:
            if own_pid() and running():
                stop()
    say(f'{len(todo) - len(failed)} of {len(todo)} filmed'
        + (f', FAILED: {" ".join(sorted(failed))}' if failed else ''))
    return not failed


def film_one(client, name, clip, number):
    for attempt in range(TRIES):
        wait_until_free()
        try:
            client.film(name, clip)
            return True
        except (Trouble, subprocess.TimeoutExpired) as error:
            say(f'{number}, attempt {attempt + 1}: {error}')
            if own_pid():
                stop()
            client.demo = None
    return False
