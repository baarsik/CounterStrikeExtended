"""The settings of one test and the places of its files."""
import json
import re
from pathlib import Path
from typing import NamedTuple

BOT, PERSON = 'bot', 'person'
SETTINGS_FILE = 'test.json'
SOURCE_NAME = re.compile(r'[a-z][a-z0-9]{0,11}')
MAP_NAME = re.compile(r'[a-z0-9_]{1,32}')
SETTING_NAME = re.compile(r'\w+')
# Calm and fight, terrorists and counter-terrorists: every block holds each of the four equally often.
CELLS = 4
MOST_SOURCES = 6
CLIP_SECONDS = (8, 60)
# Pairs between a pair and its repeat, unless the blocks are smaller.
REPEAT_GAP = 8

DEFAULTS = {
    'map': 'de_dust2',
    'server': None,
    'bsp': None,
    # 24 pairs in blocks of 8 and 4 repeats are 28 to look at, about an hour. The first person to take such a test
    # took two minutes a pair and stopped after 30 of 54, when only 2 of 6 repeats had come.
    'pairs': 24,
    'block': 8,
    'repeats': 4,
    'repeat_gap': None,
    'clip_seconds': 20,
    'measures': [],
    'sources': [],
    'games': {},
    'ports': {},
}
GAMES = {'count': 4, 'minutes': 12, 'bots': [10, 12, 14, 16], 'settings': {}, 'recorder_fps': 19.5,
         'spectator_view': True}
PORTS = {'page': 8765, 'games': [27304, 27305], 'recorders': [27306, 27307]}
BOT_KEYS = {'name', 'kind', 'settings', 'policy', 'looks', 'library', 'server'}
PERSON_KEYS = {'name', 'kind', 'recordings', 'update_ms'}
# The proxies get about 32 frames a second, see record.py; one that looks more often has nothing new to record.
RECORDER_FPS = (5, 30)

TEMPLATE = {
    'map': 'de_dust2',
    'server': 'path of a server folder, see "Measuring bots" in docs/bot-brain.md',
    'pairs': DEFAULTS['pairs'],
    'block': DEFAULTS['block'],
    'repeats': DEFAULTS['repeats'],
    'measures': ['view_twitch_bursts', 'view_off_way', 'go_stop_go'],
    'sources': [
        {'name': 'old', 'kind': BOT, 'policy': 'path of a .bbmodel', 'settings': {'bot_type': 'bbot'}},
        {'name': 'new', 'kind': BOT, 'policy': 'path of a .bbmodel', 'looks': 'path of a .bbintent',
         'settings': {'bot_type': 'bbot', 'bot_brain_looks': '2'}},
        {'name': 'people', 'kind': PERSON, 'recordings': ['path of a folder of HLTV recordings']},
    ],
}


class SettingsError(ValueError):
    """What is wrong with a settings file, in words for the one who wrote it."""


class Source(NamedTuple):
    name: str
    kind: str
    settings: dict
    policy: Path = None
    looks: Path = None
    library: Path = None
    server: Path = None
    recordings: tuple = ()
    update_ms: tuple = None


class Folder:
    """Where a test keeps what. All that tells sources lies in sealed/, so that the rest can be looked at."""

    def __init__(self, root):
        self.root = Path(root).expanduser().resolve()
        self.settings = self.root / SETTINGS_FILE
        self.pairs = self.root / 'pairs.json'
        self.clips = self.root / 'clips'
        self.answers = self.root / 'answers'
        self.elsewhere = self.root / 'answers-elsewhere.json'
        self.sealed = self.root / 'sealed'
        self.key = self.sealed / 'key.json'
        self.measures = self.sealed / 'measures.json'
        self.controls = self.sealed / 'controls.json'
        self.checks = self.sealed / 'checks.json'
        self.games = self.sealed / 'games'
        self.servers = self.sealed / 'servers'
        self.rows = self.sealed / 'rows'
        self.moments = self.sealed / 'moments'
        self.logs = self.sealed / 'logs'
        self.moved = self.sealed / 'moved'
        self.work = self.sealed / 'work'
        self.replaced = self.sealed / 'replaced'

    def read_key(self):
        if not self.key.exists():
            raise SettingsError(f'{self.root}: no pairs yet; run "pick" first')
        return read_json(self.key)

    def answer_folders(self):
        """The usual one, and those that "serve --answers" was told."""
        others = read_json(self.elsewhere) if self.elsewhere.exists() else []
        return [self.answers, *map(Path, others)]

    def note_answers(self, path):
        """Remembers another folder where answers to this test go."""
        path = Path(path).expanduser().resolve()
        folders = self.answer_folders()
        if path not in folders:
            write_json(self.elsewhere, [str(one) for one in (*folders[1:], path)])

    def refuse_with_answers(self, what):
        for answers in self.answer_folders():
            if any(path.stat().st_size for path in answers.glob('*.jsonl')):
                raise SettingsError(f'{answers} holds answers: to {what} would change the test under them. '
                                    'Make a new test.')


class Settings:
    """A checked settings file. Paths in it may begin with ~ and are taken from its folder."""

    def __init__(self, data, folder):
        if not isinstance(data, dict):
            raise SettingsError('the settings are not an object')
        refuse_unknown(data, DEFAULTS, 'the settings')
        values = {**DEFAULTS, **data}
        self.folder = Path(folder)
        self.map = values['map']
        if not isinstance(self.map, str) or not MAP_NAME.fullmatch(self.map):
            raise SettingsError('map: not a map name')
        self.server = self.path(values['server'], 'server')
        self.bsp = self.path(values['bsp'], 'bsp')
        if self.bsp is None and self.server is not None:
            self.bsp = self.server / 'cstrike/maps' / f'{self.map}.bsp'
        self.pairs = whole(values['pairs'], 'pairs', CELLS)
        self.block = whole(values['block'], 'block', CELLS)
        self.repeats = whole(values['repeats'], 'repeats', 0)
        self.repeat_gap = min(REPEAT_GAP, self.block) if values['repeat_gap'] is None \
            else whole(values['repeat_gap'], 'repeat_gap', 1)
        self.clip_seconds = whole(values['clip_seconds'], 'clip_seconds', *CLIP_SECONDS)
        if self.block % CELLS:
            raise SettingsError(f'block: {self.block} pairs cannot hold calm and fight, T and CT equally often; '
                                f'take a multiple of {CELLS}')
        if self.pairs % CELLS or self.pairs < self.block:
            raise SettingsError(f'pairs: {self.pairs} is no multiple of {CELLS} or less than the block of {self.block}')
        if self.repeats and self.pairs == self.block:
            raise SettingsError('repeats: they come in the blocks after the first, and there is only one')
        if self.repeats > self.pairs - self.block:
            raise SettingsError('repeats: more than pairs in the blocks after the first')
        if self.repeats and self.repeat_gap > self.block:
            raise SettingsError(f'repeat_gap: more than the block of {self.block}')

        self.sources = self.read_sources(values['sources'])
        pairings = len(self.sources) * (len(self.sources) - 1) // 2
        if self.pairs < pairings:
            raise SettingsError(f'pairs: {self.pairs} are fewer than the {pairings} pairings of the sources')
        self.measures = self.read_measures(values['measures'])
        self.read_games(values['games'])
        self.read_ports(values['ports'])

    def path(self, text, where):
        if text is None:
            return None
        if not isinstance(text, str) or not text:
            raise SettingsError(f'{where}: not a path')
        return (self.folder / Path(text).expanduser()).resolve()

    def read_sources(self, rows):
        if not isinstance(rows, list) or not 2 <= len(rows) <= MOST_SOURCES:
            raise SettingsError(f'sources: a list of 2 to {MOST_SOURCES}')
        sources = []
        for number, row in enumerate(rows, 1):
            where = f'sources, entry {number}'
            if not isinstance(row, dict):
                raise SettingsError(f'{where}: not an object')
            source = self.read_source(row, where)
            if any(source.name == other.name for other in sources):
                raise SettingsError(f'{where}: the name {source.name!r} stands twice')
            sources.append(source)
        return sources

    def read_source(self, row, where):
        name, kind = row.get('name'), row.get('kind')
        if not isinstance(name, str) or not SOURCE_NAME.fullmatch(name):
            raise SettingsError(f'{where}: a name has 1 to 12 small letters and digits and begins with a letter')
        if kind not in (BOT, PERSON):
            raise SettingsError(f'{where}: kind is "{BOT}" or "{PERSON}"')
        refuse_unknown(row, BOT_KEYS if kind == BOT else PERSON_KEYS, where)
        if kind == PERSON:
            recordings = row.get('recordings')
            if not isinstance(recordings, list) or not recordings:
                raise SettingsError(f'{where}: people need "recordings", a list of files and folders')
            return Source(name, kind, {}, recordings=tuple(self.path(one, where) for one in recordings),
                          update_ms=limits_of(row.get('update_ms'), where))
        server = self.path(row.get('server'), where) or self.server
        if server is None:
            raise SettingsError(f'{where}: bots need a "server", here or for the whole test')
        return Source(name, kind, console(row.get('settings', {}), where), server=server,
                      **{key: self.path(row.get(key), where) for key in ('policy', 'looks', 'library')})

    @staticmethod
    def read_measures(names):
        from botbrain_blind.names import MEASURES
        if not isinstance(names, list) or not all(isinstance(name, str) for name in names) \
                or len(set(names)) != len(names):
            raise SettingsError('measures: a list of different names')
        for name in names:
            if name not in MEASURES:
                raise SettingsError(f'measures: no measure {name!r}; "pick --measures" lists them')
        return names

    def read_games(self, given):
        if not isinstance(given, dict):
            raise SettingsError('games: not an object')
        refuse_unknown(given, GAMES, 'games')
        values = {**GAMES, **given}
        self.games = whole(values['count'], 'games, count', 1)
        self.minutes = whole(values['minutes'], 'games, minutes', 1)
        self.bots = values['bots']
        if not isinstance(self.bots, list) or not self.bots:
            raise SettingsError('games, bots: a list of how many play in each game')
        for number in self.bots:
            whole(number, 'games, bots', 2, 32)
        self.game_settings = console(values['settings'], 'games')
        self.recorder_fps = values['recorder_fps']
        least, most = RECORDER_FPS
        if not is_number(self.recorder_fps) or not least <= self.recorder_fps <= most:
            raise SettingsError(f'games, recorder_fps: a number from {least} to {most}')
        self.spectator_view = values['spectator_view']
        if not isinstance(self.spectator_view, bool):
            raise SettingsError('games, spectator_view: true or false')

    def read_ports(self, given):
        if not isinstance(given, dict):
            raise SettingsError('ports: not an object')
        refuse_unknown(given, PORTS, 'ports')
        values = {**PORTS, **given}
        self.page_port = whole(values['page'], 'ports, page', 1024, 65535)
        for name in ('games', 'recorders'):
            if not isinstance(values[name], list) or not values[name]:
                raise SettingsError(f'ports, {name}: a list')
            for port in values[name]:
                whole(port, f'ports, {name}', 1024, 65535)
        if len(values['games']) != len(values['recorders']):
            raise SettingsError('ports: as many recorders as games')
        every = [self.page_port, *values['games'], *values['recorders']]
        if len(set(every)) != len(every):
            raise SettingsError('ports: one stands twice')
        self.game_ports = list(zip(values['games'], values['recorders']))

    def kinds(self):
        return {source.name: source.kind for source in self.sources}


def refuse_unknown(given, known, where):
    unknown = sorted(set(given) - set(known))
    if unknown:
        raise SettingsError(f'{where}: unknown {", ".join(unknown)}')


def whole(value, where, least, most=None):
    if isinstance(value, bool) or not isinstance(value, int) or value < least or most is not None and value > most:
        raise SettingsError(f'{where}: a whole number '
                            + (f'of at least {least}' if most is None else f'from {least} to {most}'))
    return value


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def limits_of(given, where):
    """The least and the most time between two updates of a recording in milliseconds, or None for any."""
    if given is None:
        return None
    if not isinstance(given, list) or len(given) != 2 or not all(map(is_number, given)) or not 0 <= given[0] < given[1]:
        raise SettingsError(f'{where}: update_ms is the least and the most, for example [50, 75]')
    return tuple(given)


def console(given, where):
    """Settings for the server's console as text. A quote or a new line would begin another command."""
    if not isinstance(given, dict):
        raise SettingsError(f'{where}: settings are not an object')
    for name, value in given.items():
        if not SETTING_NAME.fullmatch(name) or isinstance(value, (dict, list, bool)) or value is None \
                or any(sign in str(value) for sign in '"\n\r;'):
            raise SettingsError(f'{where}: the setting {name!r} cannot be used')
    return {name: str(value) for name, value in given.items()}


def load(folder):
    """The settings of the test in a Folder."""
    try:
        data = read_json(folder.settings)
    except OSError as error:
        raise SettingsError(f'{folder.settings}: {error.strerror}') from error
    return Settings(data, folder.root)


def create(folder):
    """Makes the folder of a new test with a settings file to fill in."""
    if folder.root.exists() and any(folder.root.iterdir()):
        raise SettingsError(f'{folder.root} is not empty')
    folder.root.mkdir(parents=True, exist_ok=True)
    folder.settings.write_text(json.dumps(TEMPLATE, indent=2) + '\n', encoding='utf-8')


def write_json(path, value):
    """Written whole or not at all."""
    path.parent.mkdir(parents=True, exist_ok=True)
    draft = path.with_name(path.name + '.part')
    draft.write_text(json.dumps(value, indent=1) + '\n', encoding='utf-8')
    draft.replace(path)


def read_json(path):
    try:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    except ValueError as error:
        raise SettingsError(f'{path}: not JSON, {error}') from error


def stamp(path):
    """Which file this is, as far as its place, size and date tell. Reading all recordings would take too long."""
    about = Path(path).stat()
    return [str(path), about.st_size, about.st_mtime_ns]
