#!/usr/bin/env python3
"""Measure how well a classifier tells learned bots from people.

Bots and people are compared by their play records (.bbplay): the server
writes those of bots (bot_brain_play), demo2snap --play those of people. A
small network learns to tell windows of 64 rows, about 2.75 seconds, of one
game's bots from windows of people on the same map, and is scored on windows
it has not seen. A score is the area under the ROC curve: 0.5 when the two
cannot be told apart, 1 when they always can. There are three: by movement
alone, by turning alone, and by everything a spectator sees. Where and when
something was done is never told. Needs only numpy.

    python3 tools/botbrain_detect.py --people people.json game.bbplay... [--json out.json]
    python3 tools/botbrain_detect.py people --pro dir --public dir --used dir... --out people.json

The second form makes people.json, which names the people of each map, professional and public players:

    {"version": 1, "digest": "<sha256>", "maps": {"de_dust2": {
        "pro": [{"sha1": "<of the recording>", "bbplay": "<path>", "source": "..."}, ...],
        "public": [...]}}}

A map may have a third kind, "watched": recordings of spectators, which
botbrain_spectator.py adds and compares with, and which do not count here.
Paths are relative to the list's folder. Every other recording of each kind trains
the network and the rest are scored. The folders of --pro and --public hold
<SHA-1 of the recording>.bbplay files and a sources.tsv, whose lines give a
recording's SHA-1, a tab and where it comes from. Those of --used hold files
named by the SHA-1 of recordings that a policy was trained on, which are left
out.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import sys

try:
    import numpy as np
except ModuleNotFoundError:  # The tools test suite runs without numpy.
    np = None

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as policy  # noqa: E402  (the policy's rate bins and buttons)

# Mirrored from src/botbrain/play_record.h: the header, and the columns.
PLAY_MAGIC = b'BBPLAY\0\0'
PLAY_VERSION = 2
PLAY_HEADER_BYTES = 128
PLAY_SPACING = 0.043
PLAY_MAP_NAME = slice(24, 88)
MOVEMENT = ['velForward', 'velLeft', 'velUp', 'speed', 'onGround', 'ducking', 'forward', 'side', 'walk']
TURNING = ['yawRate', 'pitchRate', 'pitch']
PLAY_COLUMNS = ['time', 'entity', 'episode', 'x', 'y', 'z', 'velForward', 'velLeft', 'velUp', 'speed', 'onGround',
                'ducking', 'pitch', 'yawRate', 'pitchRate', 'forward', 'side', 'walk', 'buttons', 'enemyVisible',
                'enemyInView', 'enemyYaw', 'enemyPitch', 'enemyFineYaw', 'enemyFinePitch', 'enemyDistance',
                'wallNearest']
# The last column of version 2, which version 1 lacks: read_play gives it only when asked.
WEAPON_COLUMN = 'weapon'
# How many columns each version has.
PLAY_VERSIONS = {1: len(PLAY_COLUMNS), PLAY_VERSION: len(PLAY_COLUMNS) + 1}
# The weapon in rows of a file that does not name it.
UNKNOWN_WEAPON = -1.0
# What each score is told.
GROUPS = {
    'movement': MOVEMENT,
    'turning': TURNING,
    'everything': MOVEMENT + TURNING + PLAY_COLUMNS[PLAY_COLUMNS.index('buttons'):],
}

# The columns that a mirror, left for right, gives the other sign.
SIDEWAYS = ('velLeft', 'yawRate', 'side', 'enemyYaw', 'enemyFineYaw')

PEOPLE_VERSION = 1
KINDS = ('pro', 'public')
# People as spectators saw them, a kind that a map may have beside the others: see botbrain_spectator.py.
WATCHED = 'watched'
# Recordings of each kind that a map needs: one to train the network with and one to score.
MIN_RECORDINGS = 2
SOURCES_FILE = 'sources.tsv'
SHA1 = re.compile('[0-9a-f]{40}')

# Rows of a window, and from one window's beginning to the next one's.
WINDOW = 64
STRIDE = 8
# Rows further apart than this, in seconds, do not follow one another.
MAX_GAP = 0.1
# Seconds at the beginning of a game that are left out: the restart when it
# commences can leave a bot's freeze period in its record.
GAME_START_SECONDS = 10.0
# The share of each run of a game's rows that trains.
TRAIN_SHARE = 0.7

HIDDEN = (128, 64)
STEPS = 3000
# Windows of people, and as many of bots, in each step.
BATCH = 256
LEARNING_RATE = 1e-3
WEIGHT_DECAY = 1e-4
MOMENTUM = 0.9
SQUARE_MOMENTUM = 0.999
STD_FLOOR = 1e-3
LOGIT_LIMIT = 80.0


def read_play(path, weapons=False):
    """The map, in lower case, and the rows of a .bbplay file. A last row cut off by a killed server is left out.

    The rows have PLAY_COLUMNS, whatever the file's version. With weapons they have WEAPON_COLUMN too, the WEAPON_*
    number of what the player held, 0 for nothing; it is UNKNOWN_WEAPON throughout for a file of version 1.
    """
    data = Path(path).read_bytes()
    if len(data) < PLAY_HEADER_BYTES or data[:len(PLAY_MAGIC)] != PLAY_MAGIC:
        raise ValueError(f'{path}: not a play record')
    version, header_bytes, columns, spacing = struct.unpack_from('<3If', data, len(PLAY_MAGIC))
    if version not in PLAY_VERSIONS:
        known = ' and '.join(str(each) for each in PLAY_VERSIONS)
        raise ValueError(f'{path}: a play record with version {version}, this tool reads {known}')
    for field, value, known in (('header bytes', header_bytes, PLAY_HEADER_BYTES),
                                ('columns', columns, PLAY_VERSIONS[version]), ('spacing', spacing, PLAY_SPACING)):
        if np.float32(value) != np.float32(known):
            raise ValueError(f'{path}: a play record with {field} {value:.6g}, this tool reads {known}')
    count = (len(data) - PLAY_HEADER_BYTES) // (4 * columns)
    values = np.frombuffer(data, '<f4', count * columns, PLAY_HEADER_BYTES).reshape(count, columns)
    if not np.isfinite(values).all():
        raise ValueError(f'{path}: damaged, holds values that are no numbers')
    names = PLAY_COLUMNS + [WEAPON_COLUMN] if weapons else PLAY_COLUMNS
    rows = np.empty(count, [(name, '<f4') for name in names])
    if weapons:
        rows[WEAPON_COLUMN] = UNKNOWN_WEAPON
    for index, name in enumerate(names[:columns]):
        rows[name] = values[:, index]
    return data[PLAY_MAP_NAME].split(b'\0', 1)[0].decode('utf-8', 'replace').lower(), rows


def runs(rows):
    """The rows of each run: one player's in one episode, none more than MAX_GAP after the last."""
    # A file holds every player's rows in the order they were played.
    rows = rows[np.lexsort((rows['episode'], rows['entity']))]
    breaks = ((np.diff(rows['entity']) != 0) | (np.diff(rows['episode']) != 0)
              | (np.diff(rows['time'].astype(np.float64)) > MAX_GAP))
    return np.split(rows, np.flatnonzero(breaks) + 1)


def binned(rate):
    """A turn rate as the policy acts, in bins: bots and people are compared at that resolution."""
    edges = np.array(policy.RATE_EDGES, np.float32)
    centres = np.concatenate([[0.0], np.sqrt(edges[:-1] * edges[1:]), edges[-1:]])
    return np.sign(rate) * np.log1p(centres[np.searchsorted(edges, np.abs(rate))]) / np.log1p(edges[-1])


def channels(rows, columns):
    """The network's inputs for each row: its columns, with rates binned and every button on its own.

    A rate's size stands beside it: from turns to both sides the network hardly learns how fast they are.
    """
    values = []
    for name in columns:
        if name in ('yawRate', 'pitchRate'):
            rate = binned(rows[name])
            values += [rate, np.abs(rate)]
        elif name == 'buttons':
            buttons = rows[name].astype(np.int64)
            values += [(buttons >> bit) & 1 for bit in range(policy.BUTTON_COUNT)]
        else:
            values.append(rows[name])
    return np.stack(values, 1).astype(np.float32)


def mirror(columns):
    """What each of the channels of these columns is multiplied by in a mirror: -1 or 1."""
    sides = []
    for name in columns:
        side = -1.0 if name in SIDEWAYS else 1.0
        if name in ('yawRate', 'pitchRate'):
            sides += [side, 1.0]
        elif name == 'buttons':
            sides += [1.0] * policy.BUTTON_COUNT
        else:
            sides.append(side)
    return np.array(sides, np.float32)


def windows(rows, columns):
    """Windows of WINDOW rows, a new one every STRIDE rows, each within one run: (windows, rows, channels)."""
    cut = []
    for run in runs(rows):
        if len(run) >= WINDOW:
            values = channels(run, columns)
            starts = np.arange(0, len(run) - WINDOW + 1, STRIDE)
            cut.append(values[starts[:, None] + np.arange(WINDOW)])
    if not cut:
        return np.zeros((0, WINDOW, channels(rows[:0], columns).shape[1]), np.float32)
    return np.concatenate(cut)


def split_game(rows):
    """A game's rows to train with and to score: the first part of every run and the rest."""
    train, score = [], []
    for run in runs(rows):
        cut = int(len(run) * TRAIN_SHARE)
        train.append(run[:cut])
        score.append(run[cut:])
    return np.concatenate(train), np.concatenate(score)


def after_start(rows):
    """A game's rows without its first GAME_START_SECONDS."""
    return rows[rows['time'] >= rows['time'].min() + GAME_START_SECONDS] if len(rows) else rows


def game_halves(rows):
    """The rows of split_game() without the game's start; ValueError if either has no window."""
    halves = split_game(after_start(rows))
    if not all(any(len(run) >= WINDOW for run in runs(half)) for half in halves):
        raise ValueError('too short a game to score')
    return halves


class People:
    """The people of one map: the rows of each recording of professional and of public players."""

    def __init__(self, pro, public):
        self.kinds = dict(zip(KINDS, (pro, public)))

    def windows(self, columns, half):
        """The windows of each kind in one half of its files, 0 to train with or 1 to score."""
        cut = []
        for kind, files in self.kinds.items():
            files = [windows(rows, columns) for rows in files[half::2]]
            if not sum(map(len, files)):
                raise ValueError(f'too few recordings of {kind} players')
            cut.append(np.concatenate(files))
        return cut


def draw(rng, kinds, count):
    """count windows, equally many of each kind, drawn with replacement."""
    share = count // len(kinds)
    return np.concatenate([kind[rng.integers(0, len(kind), share)] for kind in kinds])


def area(people, game):
    """The area under the ROC curve: how often a game's window scores above a person's, equal scores counting half."""
    values, places, counts = np.unique(np.concatenate([people, game]), return_inverse=True, return_counts=True)
    ranks = (np.cumsum(counts) - (counts - 1) / 2.0)[places]
    pairs = len(people) * len(game)
    return float((ranks[len(people):].sum() - len(game) * (len(game) + 1) / 2.0) / pairs)


def fit_and_score(people_train, game_train, people_score, game_score, sides, seed, steps):
    """Train a network to tell a game's windows from people's, given by kind; its scores of people's and the game's.

    It trains on the windows and, as often, on their mirror images, by sides (see mirror). What differs between
    players is mostly not which side they turn to, and it learns fewer windows by heart.
    """
    rng = np.random.default_rng(seed)
    people_train = [kind.reshape(len(kind), -1) for kind in people_train]
    game_train = game_train.reshape(len(game_train), -1)
    sides = np.tile(sides, WINDOW)
    known = np.concatenate(people_train + [game_train])
    # Of the windows together with their mirror images.
    mean = np.where(sides < 0.0, 0.0, known.mean(0))
    std = np.sqrt(known.var(0) + (known.mean(0) - mean) ** 2) + STD_FLOOR
    del known
    sizes = [game_train.shape[1], *HIDDEN, 1]
    # Weights and biases of each layer in turn.
    parameters = []
    for inputs, outputs in zip(sizes[:-1], sizes[1:]):
        parameters += [rng.normal(0.0, math.sqrt(2.0 / inputs), (inputs, outputs)).astype(np.float32),
                       np.zeros(outputs, np.float32)]
    first = [np.zeros_like(value) for value in parameters]
    second = [np.zeros_like(value) for value in parameters]

    def forward(batch):
        activations = [(batch - mean) / std]
        for layer in range(0, len(parameters), 2):
            value = activations[-1] @ parameters[layer] + parameters[layer + 1]
            activations.append(np.maximum(value, 0.0) if layer + 2 < len(parameters) else value)
        return activations

    labels = np.concatenate([np.zeros((BATCH, 1), np.float32), np.ones((BATCH, 1), np.float32)])
    for step in range(1, steps + 1):
        batch = np.concatenate([draw(rng, people_train, BATCH), draw(rng, [game_train], BATCH)])
        batch[rng.random(len(batch)) < 0.5] *= sides
        activations = forward(batch)
        # Kept in the range of exp: beyond it a window is as good as certain.
        odds = np.exp(np.clip(-activations[-1], -LOGIT_LIMIT, LOGIT_LIMIT))
        gradient = (1.0 / (1.0 + odds) - labels) / len(labels)
        for layer in range(len(parameters) - 2, -1, -2):
            inputs = activations[layer // 2]
            changes = (inputs.T @ gradient + WEIGHT_DECAY * parameters[layer], gradient.sum(0))
            if layer > 0:
                gradient = (gradient @ parameters[layer].T) * (inputs > 0.0)
            # Adam.
            for index, change in zip((layer, layer + 1), changes):
                first[index] = MOMENTUM * first[index] + (1.0 - MOMENTUM) * change
                second[index] = SQUARE_MOMENTUM * second[index] + (1.0 - SQUARE_MOMENTUM) * change * change
                rate = first[index] / (1.0 - MOMENTUM ** step)
                scale = np.sqrt(second[index] / (1.0 - SQUARE_MOMENTUM ** step)) + 1e-8
                parameters[index] -= LEARNING_RATE * rate / scale

    def scores(part):
        return forward(part.reshape(len(part), -1))[-1][:, 0]

    return np.concatenate([scores(kind) for kind in people_score]), scores(game_score)


def score_game(people, game_rows, seed=0, steps=None, groups=None):
    """How well the bots of one game are told from the People of its map, by each of GROUPS or of others."""
    train, score = game_halves(game_rows)
    result = {}
    for name, columns in (groups or GROUPS).items():
        game_train, game_score = windows(train, columns), windows(score, columns)
        people_score = people.windows(columns, 1)
        # As many of each kind, chosen from the one with more.
        count = min(map(len, people_score))
        rng = np.random.default_rng(seed)
        people_score = [kind[np.sort(rng.permutation(len(kind))[:count])] for kind in people_score]
        result[name] = area(*fit_and_score(people.windows(columns, 0), game_train, people_score, game_score,
                                           mirror(columns), seed, STEPS if steps is None else steps))
    return result


def refuse_repeats(recordings):
    """Raise ValueError if two of these (SHA-1, path of the play record) are the same recording.

    It would weigh double, or train the network in one half and be scored in the other.
    """
    seen = set()
    for sha1, path in recordings:
        for name in (sha1.lower(), Path(path).resolve()):
            if name in seen:
                raise ValueError(f'{path}: recording {sha1} is given twice')
            seen.add(name)


def used_recordings(folders):
    """The SHA-1 of every recording that names a file in these folders."""
    used = set()
    for folder in folders:
        named = {path.stem.lower() for path in Path(folder).iterdir() if SHA1.fullmatch(path.stem.lower())}
        if not named:
            raise ValueError(f'{folder}: no file is named by the SHA-1 of a recording')
        used |= named
    return used


def recordings_in(folder, suffix='.bbplay'):
    """SHA-1, path and source of each play record, or other kind of file, in a folder of the people command."""
    folder = Path(folder)
    sources = {}
    # A line without its play record is a lost file, which would shrink the set unnoticed.
    for number, line in enumerate((folder / SOURCES_FILE).read_text(encoding='utf-8').splitlines(), 1):
        where = f'{folder / SOURCES_FILE}:{number}'
        sha1, tab, source = line.partition('\t')
        if not tab:
            raise ValueError(f'{where}: no tab between a SHA-1 and a source')
        if not (folder / f'{sha1}{suffix}').is_file():
            raise ValueError(f'{where}: no {sha1}{suffix}')
        sources[sha1] = source
    found = []
    for path in sorted(folder.glob(f'*{suffix}')):
        sha1 = path.stem
        if not SHA1.fullmatch(sha1):
            raise ValueError(f'{path}: not named by the SHA-1 of its recording')
        if sha1 not in sources:
            raise ValueError(f'{path}: {folder / SOURCES_FILE} does not say where it comes from')
        found.append((sha1, path, sources[sha1]))
    return found


def make_people(folders, used_folders, out, log):
    """Write a people.json of the recordings in each kind's folder but those that a policy was trained on."""
    used = used_recordings(used_folders)
    given = [(kind, *recording) for kind in KINDS for recording in recordings_in(folders[kind])]
    refuse_repeats([(sha1, path) for _, sha1, path, _ in given])
    maps = {}
    for kind, sha1, path, source in given:
        map_name, rows = read_play(path)
        # Before the check, so that a map which loses every recording is missed.
        files = maps.setdefault(map_name, {name: [] for name in KINDS})[kind]
        if sha1 in used:
            log(f'{path}: left out, a policy was trained on it')
        else:
            files.append((len(rows), sha1, path, source))
    if not maps:
        raise ValueError('no recordings')
    missing = [f'{map_name}: {len(maps[map_name][kind])} recordings of {kind} players, it needs {MIN_RECORDINGS}'
               for map_name in sorted(maps) for kind in KINDS if len(maps[map_name][kind]) < MIN_RECORDINGS]
    if missing:
        raise ValueError('; '.join(missing))

    folder = os.path.abspath(Path(out).parent)
    # What is compared with: which files, in which order, and what they hold.
    digest = hashlib.sha256()
    document = {}
    for map_name in sorted(maps):
        document[map_name] = {}
        for kind in KINDS:
            # Longest first: every other one trains, so that both halves hold about as much.
            files = sorted(maps[map_name][kind], key=lambda file: (-file[0], file[1]))
            for _, sha1, path, _ in files:
                content = hashlib.sha256(path.read_bytes()).hexdigest()
                digest.update(f'{map_name}\t{kind}\t{sha1}\t{content}\n'.encode())
            document[map_name][kind] = [
                {'sha1': sha1, 'bbplay': Path(os.path.relpath(path, folder)).as_posix(), 'source': source}
                for _, sha1, path, source in files]
            minutes = sum(file[0] for file in files) * PLAY_SPACING / 60.0
            log(f'{map_name}: {len(files)} recordings of {kind} players, {minutes:.0f} minutes alive')
    people = {'version': PEOPLE_VERSION, 'digest': digest.hexdigest(), 'maps': document}
    Path(out).write_text(json.dumps(people, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    log(f'digest {people["digest"]}')


def read_people(path):
    """A people.json file, checked."""
    path = Path(path)
    try:
        document = json.loads(path.read_text(encoding='utf-8'))
        if document['version'] != PEOPLE_VERSION:
            raise ValueError(f'version {document["version"]}, this tool reads {PEOPLE_VERSION}')
        recordings = []
        maps = {}
        for map_name, kinds in document['maps'].items():
            files = maps[map_name.lower()] = {}
            for kind in (*KINDS, WATCHED) if WATCHED in kinds else KINDS:
                files[kind] = [path.parent / entry['bbsnap' if kind == WATCHED else 'bbplay'] for entry in kinds[kind]]
                recordings += zip([entry['sha1'] for entry in kinds[kind]], files[kind])
        refuse_repeats(recordings)
        return {'digest': document['digest'], 'maps': maps}
    except (ValueError, KeyError, TypeError, AttributeError) as error:
        raise ValueError(f'{path}: not a list of people: {error!r}') from error


def load_people(people, map_name):
    """The People of one map of a read_people() list."""
    if map_name not in people['maps']:
        raise ValueError(f'no people to compare with on {map_name}')
    kinds = []
    for kind in KINDS:
        files = []
        for path in people['maps'][map_name][kind]:
            recorded, rows = read_play(path)
            if recorded != map_name:
                raise ValueError(f'{path}: recorded on {recorded}, not on {map_name}')
            files.append(rows)
        kinds.append(files)
    return People(*kinds)


def summary(values):
    """The mean of single games' scores and two standard errors of it, None for the error of one game."""
    count = len(values)
    error = 2.0 * float(np.std(values, ddof=1)) / math.sqrt(count) if count > 1 else None
    return {'mean': float(np.mean(values)), 'error': error}


def score_games(people, paths, log=None, warn=None, read=None, load=None, score=None):
    """Score play files against a read_people() list: every game, and mean and two standard errors by map and overall.

    Overall every map counts alike, and the error is that of the maps' means: how maps differ is no part of it.
    A game that cannot be scored is left out, with the reason. All are checked before the first is scored: log is
    called with a line for each score and warn with one for each game left out. A game's seed is its place in paths.
    read, load and score take the places of read_play(), load_people() and score_game().
    """
    read, load, score = read or read_play, load or load_people, score or score_game
    left_out = []

    def leave_out(path, error):
        left_out.append({'play': str(path), 'why': str(error)})
        if warn is not None:
            warn(f'{path}: left out: {error}')

    ready = []
    loaded = {}
    for seed, path in enumerate(paths):
        try:
            map_name, rows = read(path)
            if map_name not in loaded:
                loaded[map_name] = load(people, map_name)
            game_halves(rows)
        except (OSError, ValueError) as error:
            leave_out(path, error)
        else:
            ready.append((seed, path))
    games = []
    for seed, path in ready:
        try:
            map_name, rows = read(path)
            scores = score(loaded[map_name], rows, seed=seed)
        except (OSError, ValueError) as error:
            leave_out(path, error)
            continue
        games.append({'play': str(path), 'map': map_name, **scores})
        if log is not None:
            log(f'{path}: ' + ', '.join(f'{name} {scores[name]:.3f}' for name in GROUPS))
    maps = {}
    for map_name in sorted({game['map'] for game in games}):
        played = [game for game in games if game['map'] == map_name]
        maps[map_name] = {'games': len(played),
                          **{name: summary([game[name] for game in played]) for name in GROUPS}}
    overall = {'games': len(games)}
    for name in GROUPS if games else ():
        errors = [scores[name]['error'] for scores in maps.values()]
        overall[name] = {
            'mean': float(np.mean([scores[name]['mean'] for scores in maps.values()])),
            'error': None if None in errors else math.sqrt(sum(error ** 2 for error in errors)) / len(errors),
        }
    return {'games': games, 'maps': maps, 'overall': overall, 'left_out': left_out}


def print_table(result):
    print(f'{"":16}{"games":>5}' + ''.join(f'{name:>18}' for name in GROUPS))
    for map_name, scores in [*result['maps'].items(), ('overall', result['overall'])]:
        line = f'{map_name:16}{scores["games"]:5}'
        for name in GROUPS:
            error = scores[name]['error']
            cell = f'{scores[name]["mean"]:.3f} +- ' + ('?' if error is None else f'{error:.3f}')
            line += f'{cell:>18}'
        print(line)
    print('0.5: not told from people, 1: always told. +-: two standard errors, from the spread between games')


def people_main(argv):
    parser = argparse.ArgumentParser(prog='botbrain_detect.py people', description='Make a people.json.')
    parser.add_argument('--pro', required=True, help='folder of professional players\' play records')
    parser.add_argument('--public', required=True, help='folder of public players\' play records')
    parser.add_argument('--used', required=True, nargs='+',
                        help='folders of files named by the SHA-1 of recordings that a policy was trained on')
    parser.add_argument('--out', required=True, help='the list to write')
    arguments = parser.parse_args(argv)
    if np is None:
        print('error: numpy is not installed', file=sys.stderr)
        return 1
    try:
        make_people({kind: getattr(arguments, kind) for kind in KINDS}, arguments.used, arguments.out, log=print)
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    return 0


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ['people']:
        return people_main(argv[1:])
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--people', required=True, help='the people of each map (people.json)')
    parser.add_argument('--json', help='also write the scores to this file')
    parser.add_argument('games', nargs='+', help='play records of bots, a game each')
    arguments = parser.parse_args(argv)
    if np is None:
        print('error: numpy is not installed', file=sys.stderr)
        return 1
    try:
        people = read_people(arguments.people)
        result = score_games(people, arguments.games, log=lambda line: print(line, flush=True),
                             warn=lambda line: print(line, file=sys.stderr, flush=True))
        if arguments.json:
            Path(arguments.json).write_text(json.dumps({'people': people['digest'], **result}, indent=2) + '\n',
                                            encoding='utf-8')
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    if not result['games']:
        print('error: no game to score', file=sys.stderr)
        return 1
    print_table(result)
    return 0


if __name__ == '__main__':
    sys.exit(main())
