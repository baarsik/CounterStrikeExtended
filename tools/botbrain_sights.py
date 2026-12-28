"""Where enemies come into sight on a map, and the network that says where the next one will.

People who know a map look where enemies come out before they do, most of all where their own next step lets them see.
For each map this learns from recordings of people and of bots' games in which directions enemies came into sight from
around a place, and the points where they stood then. For a player on its way it tells those directions and which of
the points are in sight or will be a moment on, and trains the network that is told so. Nothing here says where an
enemy is now.

src/botbrain/sights.cpp does the same on a server; `botbrain_intent.py sights` learns it and docs/bot-brain.md
describes it.
"""
import csv
from pathlib import Path
import struct
import sys
from typing import NamedTuple

# The tools beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_angles as angles  # noqa: E402
import botbrain_rl as rl  # noqa: E402
import botbrain_train as bt  # noqa: E402

np = bt.np

TEAMS, SOURCES, POINT_RINGS = 2, 2, 3
BINS = 72
BIN_DEGREES = 360.0 / BINS
RING = BINS + 1
INPUTS = (SOURCES + POINT_RINGS) * RING
MAX_POINTS, MAX_CELLS = 256, 1 << 16
MAX_COUNT = 255

# As in sights.cpp, where the reasons are.
CELL = np.array([96.0, 96.0, 80.0])
LEVEL_WEIGHTS, OTHER_WEIGHTS = (1.0, 0.5, 0.25), (0.3, 0.15, 0.07)
OWN_BIN, DOUBT = 0.5, 3.0
EYE_GRID = 16.0
SOON_SECONDS, LATER_SECONDS = 0.2, 0.5
LEAST_SPEED, NEAREST_POINT, FARTHEST_POINT = 20.0, 80.0, 4000.0
OWN_POINT_BIN = 0.6
BELOW_HEAD = 10.0
# A player's eyes over its origin, standing and ducking.
VIEW_HEIGHT, DUCKED_VIEW_HEIGHT = 17.0, 12.0

# Points within a block of this size are one.
BLOCK = np.array([96.0, 96.0, 72.0])
# A recording is told what the others know, by this many parts of them all.
FOLDS = 6


def wrap(degrees):
    return (degrees + 180.0) % 360.0 - 180.0


def key_of(cells):
    cells = np.asarray(cells, np.int64) + (1 << 19)
    return (cells[..., 0] << 40) | (cells[..., 1] << 20) | cells[..., 2]


class SightMap(NamedTuple):
    """What is known of one map; of each team the points (points, 4), with their weights, the cells (cells, 3) and
    how often enemies came into sight in each direction from them (cells, SOURCES, BINS)."""
    crc: int
    points: list
    cells: list
    counts: list


def write_map(stream, known):
    stream.write(struct.pack('<I', known.crc))
    for points, cells, counts in zip(known.points, known.cells, known.counts):
        stream.write(struct.pack('<I', len(points)) + points.astype('<f4').tobytes())
        stream.write(struct.pack('<I', len(cells)))
        records = np.zeros(len(cells), [('cell', '<i4', 3), ('counts', 'u1', (SOURCES, BINS))])
        records['cell'], records['counts'] = cells, np.minimum(counts, MAX_COUNT)
        stream.write(records.tobytes())


def read_map(take):
    """A SightMap from a function that gives the next so many values of a kind."""
    (crc,) = take(1, '<u4')
    points, cells, counts = [], [], []
    for _ in range(TEAMS):
        (count,) = take(1, '<u4')
        if count > MAX_POINTS:
            raise ValueError('too many points where enemies come into sight')
        points.append(np.asarray(take(4 * count)).reshape(-1, 4))
        if (points[-1][:, 3] < 0.0).any():
            raise ValueError('a point of a negative weight')
        (count,) = take(1, '<u4')
        if count > MAX_CELLS:
            raise ValueError('too many cells from which enemies come into sight')
        words = 3 + SOURCES * BINS // 4
        records = np.array(take(count * words, '<u4'), '<u4').reshape(-1, words)
        cells.append(records[:, :3].astype('<i4'))
        counts.append(np.frombuffer(records[:, 3:].tobytes(), np.uint8).reshape(-1, SOURCES, BINS))
    return SightMap(crc, points, cells, counts)


class Known(NamedTuple):
    """What players know of the directions around them: the network's inputs but by directions in the world, and by
    direction how much the points there weigh and their weight times the pitch to their height."""
    rings: object
    weight: object
    pitch: object


def turn_rings(rings, yaw):
    """Rings of the world as seen from views with these yaws."""
    turn = np.asarray(yaw, np.float64) / BIN_DEGREES
    whole = np.floor(turn)
    part = (turn - whole)[:, None].astype(np.float32)
    first = (whole.astype(np.int64)[:, None] + np.arange(BINS)) % BINS
    rows = np.arange(len(rings))[:, None]
    seen = np.array(rings, np.float32)
    for start in range(0, rings.shape[1], RING):
        ring = seen[:, start:start + BINS]
        seen[:, start:start + BINS] = ring[rows, first] * (1.0 - part) + ring[rows, (first + 1) % BINS] * part
    return seen


def bin_of(yaw):
    return np.floor((np.asarray(yaw) + 180.0) / BIN_DEGREES).astype(np.int64) % BINS


def smoothed(rings, own):
    return own * rings + 0.5 * (1.0 - own) * (np.roll(rings, 1, axis=-1) + np.roll(rings, -1, axis=-1))


def pitch_at(known, yaw):
    """The height at which enemies show up around directions in the world, NaN where none do."""
    around = (bin_of(yaw)[:, None] + (-1, 0, 1)) % BINS
    rows = np.arange(len(around))[:, None]
    total, pitch = known.weight[rows, around].sum(axis=1), known.pitch[rows, around].sum(axis=1)
    return np.where(total > 0.0, pitch / np.maximum(total, 1e-9), np.nan)


def tell_directions(cells, counts, origins):
    """The rings (origins, SOURCES * RING) of the sights counted around origins."""
    keys = key_of(cells)
    order = np.argsort(keys)
    keys, counts = keys[order], np.concatenate([counts[order], np.zeros((1, SOURCES, BINS), counts.dtype)])
    own = np.floor(origins / CELL).astype(np.int64)
    sums = np.zeros((len(origins), SOURCES, BINS), np.float32)
    for x in (-1, 0, 1):
        for y in (-1, 0, 1):
            for z in (-1, 0, 1):
                wanted = key_of(own + (x, y, z))
                found = np.searchsorted(keys, wanted)
                there = found < len(keys)
                there[there] = keys[found[there]] == wanted[there]
                weight = (LEVEL_WEIGHTS if z == 0 else OTHER_WEIGHTS)[abs(x) + abs(y)]
                sums += np.float32(weight) * counts[np.where(there, found, len(keys))]
    total = sums.sum(axis=2, keepdims=True)
    rings = np.sqrt(smoothed(sums, OWN_BIN) / (total + DOUBT) * 4.0)
    return np.concatenate([rings, np.log1p(total) / 4.0], axis=2).reshape(len(origins), SOURCES * RING)


class Seer:
    """Tells what is known on one map: its SightMap and its .bsp file, or the opaque parts of it already read."""

    def __init__(self, known, sight):
        self.known = known
        self.sight = sight if hasattr(sight, 'clear') else angles.Sight(sight)
        # By team, the grid points looked from and which points are seen from there.
        self.seen = [({}, []) for _ in range(TEAMS)]

    def visible(self, team, eyes):
        """Which of a team's points are in sight from the grid points nearest to the eyes, (eyes, points)."""
        points = self.known.points[team][:, :3].astype(np.float64)
        numbers, seen = self.seen[team]
        grid, which = np.unique(np.floor(eyes / EYE_GRID + 0.5).astype(np.int64), axis=0, return_inverse=True)
        names = key_of(grid).tolist()
        new = np.array([name not in numbers for name in names], bool)
        for part in np.array_split(grid[new], max(1, int(new.sum()) // 1000)):
            clear = self.sight.clear(np.repeat(part * EYE_GRID, len(points), axis=0), np.tile(points, (len(part), 1)))
            for name, row in zip(key_of(part).tolist(), clear.reshape(len(part), len(points))):
                numbers[name] = len(seen)
                seen.append(row)
        table = np.array([seen[numbers[name]] for name in names], bool).reshape(len(names), len(points))
        return table[which.reshape(-1)]

    def after(self, eyes, velocities, seconds):
        """Where the eyes will be going on as now, half as far if a wall is in the way, here if that is no use."""
        there, left = eyes.copy(), np.flatnonzero(np.hypot(*velocities[:, :2].T) > LEAST_SPEED)
        for way in (seconds, 0.5 * seconds):
            ahead = eyes[left] + np.concatenate([velocities[left, :2] * way, np.zeros((len(left), 1))], axis=1)
            free = self.sight.clear(eyes[left], ahead)
            there[left[free]] = ahead[free]
            left = left[~free]
        return there

    def tell(self, team, origins, eyes, velocities, directions=True):
        """What players of a team know there. Without directions those rings stay empty."""
        origins, eyes, velocities = (np.asarray(value, np.float64).reshape(-1, 3)
                                     for value in (origins, eyes, velocities))
        rings = np.zeros((len(eyes), INPUTS), np.float32)
        if directions:
            rings[:, :SOURCES * RING] = tell_directions(self.known.cells[team], self.known.counts[team], origins)
        weight, pitch = (np.zeros((len(eyes), BINS), np.float32) for _ in range(2))
        points = self.known.points[team].astype(np.float64)
        froms = [self.after(eyes, velocities, SOON_SECONDS), self.after(eyes, velocities, LATER_SECONDS), eyes]
        free = np.ones((len(eyes), len(points)), bool)
        away = np.hypot(points[:, 0] - eyes[:, :1], points[:, 1] - eyes[:, 1:2])
        free &= (away >= NEAREST_POINT) & (away <= FARTHEST_POINT)
        for ring in (2, 0, 1):
            row, point = np.nonzero(free & self.visible(team, froms[ring]))
            free[row, point] = False
            way = points[point, :3] - froms[ring][row]
            bins, weights = bin_of(np.degrees(np.arctan2(way[:, 1], way[:, 0]))), points[point, 3]
            place = row * BINS + bins
            ring_weight = np.bincount(place, weights, len(eyes) * BINS).reshape(-1, BINS)
            weight += ring_weight.astype(np.float32)
            height = -np.degrees(np.arctan2(way[:, 2] - BELOW_HEAD, np.hypot(way[:, 0], way[:, 1])))
            pitch += np.bincount(place, weights * height, len(eyes) * BINS).reshape(-1, BINS).astype(np.float32)
            start = (SOURCES + ring) * RING
            rings[:, start:start + BINS] = np.sqrt(smoothed(ring_weight, OWN_POINT_BIN)) / 2.0
            rings[:, start + BINS] = np.sqrt(ring_weight.sum(axis=1)) / 4.0
        return Known(rings, weight, pitch)


class Frame(NamedTuple):
    """A map's middle and half its size, by which features tell places."""
    middle: object
    half: object


def read_frame(path):
    data = Path(path).read_bytes()
    offset, _ = struct.unpack_from('<2i', data, 4 + 8 * angles.MODELS)
    low, high = np.frombuffer(data, '<f4', 6, offset).astype(np.float64).reshape(2, 3)
    return Frame((low + high) / 2.0, (high - low) / 2.0)


SPEED_UNITS = 250.0
DUCKING, IN_CT, SINE, COSINE, PLACE = 5, 11, 46, 47, 50


def places(features, frame):
    """Team, origin, eye and velocity of the players that these features were seen by."""
    features = np.asarray(features[:, :PLACE + 3], np.float64)
    origins = frame.middle + features[:, PLACE:PLACE + 3] * frame.half
    eyes = origins.copy()
    eyes[:, 2] += np.where(features[:, DUCKING] > 0.0, DUCKED_VIEW_HEIGHT, VIEW_HEIGHT)
    forward, left = features[:, 0] * SPEED_UNITS, features[:, 1] * SPEED_UNITS
    sine, cosine = features[:, SINE], features[:, COSINE]
    velocities = np.stack([forward * cosine - left * sine, forward * sine + left * cosine, np.zeros(len(eyes))], axis=1)
    return (features[:, IN_CT] > 0.0).astype(np.int64), origins, eyes, velocities


# How far away the walls around an eye are, as shares of so many units.
EYE_RAYS, RAY_COUNT, RAY_UNITS = 73, 16, 1024.0
# A recording is of a map if this share of the rays of some of its rows end within so many units of a wall there. Of
# 2,135 recordings of ten maps' own checksums each has 0.96 or more, of 222 of other versions 0.65 or less, but for nine
# of de_cbble whose version has the same walls almost everywhere (0.97 to 0.99).
SAME_WALLS, WALL_UNITS, WALL_ROWS = 0.9, 4.0, 64


def walls_there(samples, frame, walls):
    """The share of a recording's rays that end where a map, an angles.Sight with glass, has a wall. The names of maps
    do not tell their versions apart, and places are told by a map's size: of another version they are elsewhere."""
    rows = np.unique(np.linspace(0, len(samples) - 1, WALL_ROWS).astype(np.int64))
    features = np.asarray(samples['features'][rows], np.float64)
    _, _, eyes, _ = places(features, frame)
    across = (np.arctan2(features[:, SINE], features[:, COSINE])[:, None]
              + 2.0 * np.pi / RAY_COUNT * np.arange(RAY_COUNT)).ravel()
    ways = np.stack([np.cos(across), np.sin(across), np.zeros(len(across))], axis=1)
    reach = features[:, EYE_RAYS:EYE_RAYS + RAY_COUNT].ravel() * RAY_UNITS
    eyes = np.repeat(eyes, RAY_COUNT, axis=0)
    until = walls.clear(eyes, eyes + ways * np.maximum(reach - WALL_UNITS, 0.0)[:, None])
    beyond = walls.clear(eyes, eyes + ways * (reach + WALL_UNITS)[:, None])
    return (until & (~beyond | (reach >= RAY_UNITS))).mean()


def read_checksums(tables):
    """The checksums of the maps that recordings were made on, by the names of the recordings, from tables with the
    columns sha1 and crc such as the split.tsv of a library."""
    found = {}
    for table in tables:
        with open(table, encoding='utf-8', newline='') as stream:
            lines = csv.DictReader(stream, delimiter='\t')
            if not {'sha1', 'crc'} <= set(lines.fieldnames or ()):
                raise ValueError(f'{table}: no columns sha1 and crc')
            found.update((line['sha1'].lower(), int(line['crc'], 16)) for line in lines if line['crc'])
    return found


def choose_points(places, sources, most=MAX_POINTS):
    """The points where enemies stood most often as they came into sight, people's and bots' games counting alike: of
    each block the place nearest to the middle of those in it, so that none stands in a wall."""
    if not len(places):
        return np.zeros((0, 4), np.float32)
    counts = np.bincount(sources, minlength=SOURCES)
    weights = 100.0 / counts[sources]
    _, block = np.unique(np.floor(places / BLOCK).astype(np.int64), axis=0, return_inverse=True)
    block = block.reshape(-1)
    total = np.bincount(block, weights)
    middle = np.stack([np.bincount(block, weights * places[:, axis]) for axis in range(3)], axis=1) / total[:, None]
    away = ((places - middle[block]) ** 2).sum(axis=1)
    order = np.lexsort((away, block))
    first = order[np.unique(block[order], return_index=True)[1]]
    kept = np.argsort(-total, kind='stable')[:most]
    return np.concatenate([places[first[kept]], total[kept, None]], axis=1).astype(np.float32)


class FirstSights(NamedTuple):
    """First sights of enemies on one map: the team of the player, where it stood just before, the direction it saw
    the enemy in, whether in a bots' game, and the number of the recording."""
    team: object
    origin: object
    yaw: object
    source: object
    recording: object


def count_directions(sights, team, cells):
    """How often enemies came into sight in each direction from the cells, (FOLDS + 1, cells, SOURCES, BINS): by the
    others than each part of the recordings, then by all."""
    chosen = sights.team == team
    keys = key_of(cells)
    order = np.argsort(keys)
    own = order[np.searchsorted(keys[order], key_of(np.floor(sights.origin[chosen] / CELL).astype(np.int64)))]
    counts = np.zeros((FOLDS + 1, len(cells), SOURCES, BINS), np.uint16)
    np.add.at(counts, (sights.recording[chosen] % FOLDS, own, sights.source[chosen], bin_of(sights.yaw[chosen])), 1)
    counts[FOLDS] = counts[:FOLDS].sum(axis=0)
    counts[:FOLDS] = counts[FOLDS] - counts[:FOLDS]
    return np.minimum(counts, MAX_COUNT).astype(np.uint8)


def learn_map(crc, sights, enemies):
    """A map's SightMap, and by team the counts of count_directions. enemies are the team that saw them, where they
    stood and the source."""
    points, cells, folds = [], [], []
    for team in range(TEAMS):
        seen = enemies[0] == team
        points.append(choose_points(enemies[1][seen], enemies[2][seen]))
        own = np.floor(sights.origin[sights.team == team] / CELL).astype(np.int64)
        cells.append(np.unique(own, axis=0).astype(np.int32).reshape(-1, 3))
        folds.append(count_directions(sights, team, cells[-1]))
    return SightMap(crc, points, cells, [counts[FOLDS] for counts in folds]), folds


class WatchTraining(NamedTuple):
    hidden: tuple = (384, 256)
    steps: int = 9000
    batch: int = 512
    learning_rate: float = 1e-3
    dropout: float = 0.15


def bin_loss(logits, yaw):
    """The mean loss of answers in BINS directions and its gradient; an answer between the middles of two bins is some
    of both."""
    shares = np.exp(logits - logits.max(axis=1, keepdims=True))
    shares /= shares.sum(axis=1, keepdims=True)
    at = (wrap(yaw) + 180.0) / BIN_DEGREES - 0.5
    first = np.floor(at).astype(np.int64)
    part = at - first
    rows, gradient, loss = np.arange(len(yaw)), shares.copy(), 0.0
    for bins, share in ((first % BINS, 1.0 - part), ((first + 1) % BINS, part)):
        gradient[rows, bins] -= share
        loss -= (share * np.log(shares[rows, bins] + 1e-9)).sum()
    return loss / len(yaw), (gradient / len(yaw)).astype(np.float32)


def fit_watcher(pick, silent, training, rng, log=print):
    """The network, and what it is standardized by, that says in which direction from the view an enemy comes into
    sight. pick gives so many inputs with their answers; silent inputs count for nothing."""
    inputs, _ = pick(30000)
    spread = inputs.std(axis=0)
    scale = np.where(spread < 1e-6, 0.0, 1.0 / np.maximum(spread, 0.1))
    scale[silent] = 0.0
    standardize = bt.Standardizer(inputs.mean(axis=0).astype(np.float32), scale.astype(np.float32))
    network = bt.Network([inputs.shape[1], *training.hidden, BINS], rng)
    optimizer = rl.Adam(network.parameters(), training.learning_rate)
    recent, warm_up = 0.0, 200
    for step in range(1, training.steps + 1):
        cooling = 0.5 * (1.0 + np.cos(np.pi * step / training.steps)) + 0.02
        optimizer.rate = training.learning_rate * min(1.0, step / warm_up) * cooling
        inputs, yaw = pick(training.batch)
        inputs = standardize(inputs)
        inputs = inputs * (rng.random(inputs.shape, np.float32) >= training.dropout)
        activations = network.forward(inputs)
        loss, gradient = bin_loss(activations[-1], yaw)
        recent += (loss - recent) * max(0.01, 1.0 / step)
        optimizer.update(network.backward(activations, gradient), 1.0)
    log(f'where enemies come into sight: loss {recent:.3f} after {training.steps} steps')
    return network, standardize
