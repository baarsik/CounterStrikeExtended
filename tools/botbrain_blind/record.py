"""Plays the bots' games of a test at the game's own speed, each recorded by an HLTV proxy beside its server.

Every source plays with the same numbers of bots. A game goes to sealed/games/<source>-<n>.dem, .log, .hltv.log and
.bbplay, and .json last; a finished game is not played again. While somebody plays the game on this Mac, or memory runs
short, the servers stop, and the games are played anew later. Games that were played with other settings or files than
the settings name now are not mixed with new ones.
"""
import contextlib
import shutil
import signal
import subprocess
import threading
import time

import botbrain_measure as measure

from botbrain_blind import programs
from botbrain_blind.settings import BOT, SettingsError, read_json, write_json

MAX_PLAYERS = 32
LEAST_FREE = 30             # percent of memory
SPARE_MINUTES = 60
SETTLE_SECONDS = 12         # bots join one after another
EXTRA_SECONDS = 15
COMMAND_SECONDS = 3         # the proxy closes its recording
TRIES = 4
# Freeze and round time are those of the measured games, and of many public servers.
COMMON = {**measure.SETTINGS, 'bot_difficulty': '3', 'sv_maxupdaterate': '100', 'sv_maxrate': '0', 'sv_minrate': '0'}
MODELS = {'policy': 'policy.bbmodel', 'looks': 'looks.bbintent'}
# What says how a source was recorded, beside the files that its bots go by.
RECORDED_BY = ('hltv', 'cstrike/delta.lst')
# In the recipes that name every file; those of before named a few, and None for one that was not there.
EVERY_FILE = 'every_file'
CHECKSUM_DIGITS = 12
# Which of these files of the server folder a source replaces by its own.
REPLACED = {'policy': ('cstrike/botbrain/policy.bbmodel',), 'looks': ('cstrike/botbrain/looks.bbintent',),
            'library': ('cstrike/dlls/mp.dylib', 'cstrike/dlls/real.dylib')}


def proxy_options(fps):
    """A proxy that gets a frame every 0.031 s, whatever fps is, and looks 19.5 times a second at the newest one records
    as the proxies of many public servers did: 19 frames a second, 0.034 or 0.067 s apart."""
    return ['-maxfps', f'{fps:g}', '+nomaster', '1', '+delay', '0', '+rate', '100000', '+updaterate', '35']


def text(*command):
    return subprocess.run(command, capture_output=True, text=True).stdout


def free_memory():
    """Percent of the Mac's memory that is free."""
    return int(text('memory_pressure').rsplit(':', 1)[1].strip(' %\n'))


def played_by_somebody(but=()):
    """Whether hl runs, not hlds or hltv, apart from the processes that are ours or run hidden for a tool."""
    for line in text('ps', '-Ao', 'pid=,command=').splitlines():
        pid, _, command = line.strip().partition(' ')
        if command.split(' -')[0].split(' +')[0].endswith('/hl') and int(pid) not in but and 'playtest' not in command:
            return True
    return False


def in_the_way(but=()):
    """Why nothing may run now, or None."""
    if played_by_somebody(but):
        return 'another game runs'
    free = free_memory()
    return f'only {free} % of memory free' if free < LEAST_FREE else None


class Interrupted(Exception):
    pass


class Recorder:
    def __init__(self, folder, settings):
        self.folder, self.settings = folder, settings
        self.stopping = threading.Event()
        self.lock = threading.Lock()
        self.next_start = 0.0
        self.failed = []

    def say(self, line):
        with self.lock:
            line = time.strftime('%H:%M:%S ') + line
            print(line, flush=True)
            with open(self.folder.games / 'journal.txt', 'a', encoding='utf-8') as file:
                file.write(line + '\n')

    def pause(self, seconds):
        if self.stopping.wait(seconds):
            raise KeyboardInterrupt

    def wait_for_start(self):
        """Steam's start-up races with servers that start together."""
        with self.lock:
            start = max(time.monotonic(), self.next_start)
            self.next_start = start + measure.START_GAP_SECONDS
        self.pause(max(start - time.monotonic(), 0.0))

    def games(self):
        """The games still to play, by number first, so that a run cut short has as many of each source."""
        return [(source, number) for number in range(self.settings.games) for source in self.settings.sources
                if source.kind == BOT and not (self.folder.games / f'{source.name}-{number}.json').exists()]

    def recipe(self, source):
        """What a source's server copy is made of. What cannot be known any more, as the server folder or a file that
        the settings name is gone, is left out."""
        made = {'spectator_view': self.settings.spectator_view}
        own = {name: getattr(source, name) for name in REPLACED}
        replaced = replaced_files(own)
        if source.server.is_dir():
            made[EVERY_FILE] = True
            made.update({name: made_of for name, made_of in files_of(source.server, self.settings.map).items()
                         if name not in replaced})
        for name, path in own.items():
            if path is None or path.is_file():
                made[name] = checksum(path)
        return made

    def missing(self):
        """What the games still to play lack, in words."""
        sources = {source.name: source for source, _ in self.games()}.values()
        wrong = []
        for source in sources:
            if not (source.server / 'hlds').is_file():
                wrong.append(f'{source.name}: no server folder at {source.server}')
            elif not (source.server / 'hltv').is_file():
                wrong.append(f'{source.name}: no hltv in {source.server}')
            named = [getattr(source, name) for name in REPLACED]
            wrong += [f'{source.name}: {path} is not there' for path in named if path and not path.is_file()]
        if sources and (self.settings.bsp is None or not self.settings.bsp.is_file()):
            wrong.append(f'bsp: no map file at {self.settings.bsp}; "pick" needs it')
        if sources and self.settings.spectator_view and shutil.which('clang++') is None:
            wrong.append('no clang++, which "spectator_view" needs: install the command line tools of Xcode')
        return wrong

    def played_otherwise(self):
        """The games that are there but were not played as the settings have it now, in words. A game without a .json of
        "record" was put there by hand and is taken as it is."""
        wrong, proxy = [], proxy_options(self.settings.recorder_fps)
        for source in self.settings.sources:
            if source.kind != BOT:
                continue
            recipe = self.recipe(source)
            for number in range(self.settings.games):
                path = self.folder.games / f'{source.name}-{number}.json'
                if not path.exists():
                    continue
                played = read_json(path)
                other = ['map'] if played.get('map', self.settings.map) != self.settings.map else []
                if played.get('proxy', proxy) != proxy:
                    other.append('recorder_fps')
                now, then = self.console_settings(source, number), played.get('settings')
                if then is not None:
                    other += [name for name in {**then, **now} if then.get(name) != now.get(name)]
                other += other_files(played.get('recipe', {}), recipe)
                if other:
                    wrong.append(f'{source.name}-{number}: played with other {", ".join(other)}')
        return wrong

    def prepare(self, source):
        """The source's own copy of its server folder, with its models and the view that spectators get of bots. A copy
        that was made of other files or settings is made anew."""
        ready = self.folder.servers / source.name
        made_of, recipe = ready.with_name(source.name + '.json'), self.recipe(source)
        if ready.exists():
            if made_of.exists() and read_json(made_of) == recipe:
                return ready
            shutil.rmtree(ready)
        draft = ready.with_name(source.name + '.part')
        shutil.rmtree(draft, ignore_errors=True)
        draft.parent.mkdir(parents=True, exist_ok=True)
        # A clone, which takes no room on the Mac's own disk.
        programs.run(['cp', '-Rc', source.server, draft])
        for key, name in MODELS.items():
            path = getattr(source, key)
            if path is not None:
                put(path, draft / 'cstrike/botbrain' / name, source.name)
        if source.library is not None:
            (draft / 'cstrike/dlls/real.dylib').unlink(missing_ok=True)
            put(source.library, draft / 'cstrike/dlls/mp.dylib', source.name)
        if self.settings.spectator_view:
            programs.install_spectator_view(draft)
        write_json(made_of, recipe)
        draft.rename(ready)
        return ready

    def console_settings(self, source, number):
        bots = self.settings.bots[number % len(self.settings.bots)]
        return {**COMMON, 'bot_quota': str(bots), **self.settings.game_settings, **source.settings}

    def play(self, source, number, ports):
        name, folder = f'{source.name}-{number}', self.folder.servers / source.name
        port, proxy_port = ports
        minutes, games = self.settings.minutes, self.folder.games
        part = games / f'{name}.part'
        shutil.rmtree(part, ignore_errors=True)
        part.mkdir()
        settings = self.console_settings(source, number)
        own = {'log': 'on', 'mp_logecho': '1', 'mp_timelimit': str(minutes + SPARE_MINUTES), 'bot_brain_nav_log': '1',
               'bot_brain_play': f'{part}/'}
        config = folder / 'cstrike' / f'blind-{port}.cfg'
        config.write_text(''.join(f'{key} "{value}"\n' for key, value in {**settings, **own}.items()), encoding='utf-8')
        for one in ports:
            if not measure.port_is_free(one):
                raise RuntimeError(f'port {one} is taken')
        self.wait_for_start()
        measure.MAX_PLAYERS = MAX_PLAYERS
        server = measure.Server(folder, port, config.name, self.settings.map, 1, part / 'log')
        proxy = None
        try:
            self.wait_for_round(server, port)
            self.pause(SETTLE_SECONDS)
            self.wait_for_start()
            before = set(demos_in(folder))
            record = f'g{port}'
            options = proxy_options(self.settings.recorder_fps)
            with open(part / 'hltv.log', 'wb') as output:
                proxy = subprocess.Popen(['./hltv', '-port', str(proxy_port), *options, '+connect', f'127.0.0.1:{port}',
                                          '+record', record], cwd=folder, stdin=subprocess.PIPE, stdout=output,
                                         stderr=subprocess.STDOUT)
            self.watch(server, proxy, minutes * 60 + EXTRA_SECONDS)
            for command in (b'stoprecording\n', b'quit\n'):
                proxy.stdin.write(command)
                proxy.stdin.flush()
                time.sleep(COMMAND_SECONDS)
            proxy.wait(timeout=20)
            made = [path for path in demos_in(folder) if path not in before and path.name.startswith(record)]
            if len(made) != 1:
                raise RuntimeError(f'{len(made)} recordings')
            made[0].replace(games / f'{name}.dem')
        finally:
            end_proxy(proxy)
            server.stop()
        for made, suffix in ((part / 'log', '.log'), (part / 'hltv.log', '.hltv.log')):
            made.replace(games / (name + suffix))
        for made in part.glob('*.bbplay'):
            made.replace(games / f'{name}.bbplay')
        shutil.rmtree(part)
        write_json(games / f'{name}.json', {'source': source.name, 'map': self.settings.map, 'minutes': minutes,
                                            'timescale': 1, 'max_players': MAX_PLAYERS, 'settings': settings,
                                            'proxy': options, 'files': files_of(folder, self.settings.map),
                                            'recipe': read_json(folder.with_name(source.name + '.json'))})

    def wait_for_round(self, server, port):
        deadline = time.monotonic() + measure.START_SECONDS
        begun = False
        while not begun:
            for line in server.lines():
                begun = begun or bool(measure.ROUND_START.fullmatch(line))
                address = measure.SERVER_ADDRESS.match(line)
                if address and int(address[1]) != port:
                    raise RuntimeError(f'took port {address[1]}')
            if not server.running() or time.monotonic() > deadline:
                raise RuntimeError('no round began')
            self.pause(1)

    def watch(self, server, proxy, seconds):
        end = time.monotonic() + seconds
        tick = 0
        while time.monotonic() < end:
            self.pause(1)
            tick += 1
            if not server.running() or proxy.poll() is not None:
                raise RuntimeError('the server or its proxy ended early')
            if tick % 5 == 0 and (why := in_the_way()):
                raise Interrupted(why)

    def work(self, ports, games, tries):
        while not self.stopping.is_set():
            while why := in_the_way():
                self.say(f'waiting: {why}')
                if self.stopping.wait(20):
                    return
            with self.lock:
                if not games:
                    return
                source, number = games.pop(0)
            name = f'{source.name}-{number}'
            self.say(f'{name}: starts on {ports[0]}')
            try:
                self.play(source, number, ports)
                self.say(f'{name}: done')
                continue
            except KeyboardInterrupt:
                return
            except Interrupted as error:
                self.say(f'{name}: stopped, {error}')
            except (RuntimeError, OSError, subprocess.TimeoutExpired) as error:
                self.say(f'{name}: {error}')
                tries[name] = tries.get(name, 0) + 1
                if tries[name] >= TRIES:
                    self.failed.append(name)
                    continue
                if self.stopping.wait(5):
                    return
            with self.lock:
                games.insert(0, (source, number))

    def run(self, at_once):
        self.folder.games.mkdir(parents=True, exist_ok=True)
        games, tries = self.games(), {}
        for source in {source.name: source for source, _ in games}.values():
            self.prepare(source)
        for number in (signal.SIGTERM, signal.SIGINT):
            signal.signal(number, lambda *_: self.stopping.set())
        threads = [threading.Thread(target=self.work, args=(ports, games, tries))
                   for ports in self.settings.game_ports[:at_once]]
        for thread in threads:
            thread.start()
        for thread in threads:
            while thread.is_alive():
                thread.join(0.5)
        failed = f'given up: {" ".join(self.failed)}' if self.failed else 'all done'
        self.say('stopped' if self.stopping.is_set() else failed)
        return not self.stopping.is_set() and not self.failed


def checksum(path):
    return measure.checksum_of(path)[:CHECKSUM_DIGITS] if path is not None and path.is_file() else None


def files_of(server, map_name):
    """{name in a server's folder: checksum} of what says how its bots play there and how they are recorded."""
    made = {}
    for name, whole in measure.played_files(server / 'cstrike', map_name).items():
        of_game = name in measure.LATER_FILES or name.startswith(('dlls/', 'botbrain/', 'maps/'))
        made[f'cstrike/{name}' if of_game else name] = whole[:CHECKSUM_DIGITS]
    made.update({name: found for name in RECORDED_BY if (found := checksum(server / name))})
    return made


def replaced_files(recipe):
    return {file for name, files in REPLACED.items() if recipe.get(name) is not None for file in files}


def other_files(then, now):
    """What differs between the recipe of a game and that of a game played now, by name. Only what is known of both: a
    recipe with EVERY_FILE tells also which files were not there."""
    replaced = replaced_files(then) | replaced_files(now)
    known = [name for name in {**then, **now}
             if name != EVERY_FILE and name not in replaced and (name in then or EVERY_FILE in then)
             and (name in now or EVERY_FILE in now)]
    # A model of the source's own that is gone is not known any more.
    return [name for name in known if then.get(name) != now.get(name)
            and (name in now or name not in ('spectator_view', *REPLACED))]


def put(path, target, name):
    if not path.is_file():
        raise SettingsError(f'{name}: {path} is not there')
    target.parent.mkdir(parents=True, exist_ok=True)
    # Removed first: what is loaded elsewhere keeps the file it had.
    target.unlink(missing_ok=True)
    shutil.copyfile(path, target)
    shutil.copymode(path, target)


def demos_in(folder):
    return [path for place in (folder, folder / 'cstrike') for path in place.glob('*.dem')]


def end_proxy(proxy):
    if proxy is None:
        return
    if proxy.poll() is None:
        proxy.terminate()
        try:
            proxy.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proxy.kill()
            proxy.wait()
    with contextlib.suppress(OSError):
        proxy.stdin.close()


def record(folder, settings, at_once, dry):
    recorder = Recorder(folder, settings)
    games = recorder.games()
    if otherwise := recorder.played_otherwise():
        raise SettingsError('\n'.join([*otherwise, 'These games do not fit the settings. Move their files out of '
                                       f'{folder.games} to play them anew, or give the source another name.']))
    missing = recorder.missing()
    if dry:
        for source, number in games:
            print(f'{source.name}-{number}: {settings.minutes} min, '
                  + ' '.join(f'{key} {value}' for key, value in recorder.console_settings(source, number).items()))
        print(f'{len(games)} games to play, {len(settings.game_ports[:at_once])} at a time')
        for line in missing:
            print(line)
        return not missing
    if not games:
        print('Every game is there.')
        return True
    folder.refuse_with_answers('record')
    if missing:
        raise SettingsError('\n'.join(missing))
    return recorder.run(at_once)
