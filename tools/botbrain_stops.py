#!/usr/bin/env python3
"""Learn from recordings where people stop, for the .bbopen and .bbstops files that src/botbrain/stops.cpp reads.

`open` tells for each place of a map how many of the places enemies usually are at see a man who stands there. It
needs HLTV or spectator recordings (.bbsnap) of the map, and writes <map>.bbopen:

    python3 tools/botbrain_stops.py open --maps maps/ --output maps/ hltv/*.bbsnap

`count` finds how often people, or bots in play records (.bbplay), begin to stand and go on again, by how open the
place is and how old the round is. `factors` sets the odds of a bot's stops so that they differ between places as
people's do, while he stops as often as before:

    python3 tools/botbrain_stops.py count --maps maps/ --output people.json hltv/*.bbsnap
    python3 tools/botbrain_stops.py count --maps maps/ --output bots.json games/*.bbplay
    python3 tools/botbrain_stops.py factors people.json bots.json stops.bbstops

The odds are those of keys and the target is how long bots stand, so it takes some rounds of play with the file and
`--played round.json --from stops.bbstops`. docs/bot-brain.md describes the files and what bots make of them.
"""
import argparse
from collections import defaultdict, namedtuple
import json
from multiprocessing import Pool
from pathlib import Path
import struct
import sys

# The tools beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_angles as angles  # noqa: E402
import botbrain_detect as detect  # noqa: E402
import botbrain_places as places  # noqa: E402
import botbrain_spectator as spectator  # noqa: E402

np = detect.np

# As in src/botbrain/stops.h.
OPEN_MAGIC, OPEN_VERSION, OPEN_HEADER_BYTES = b'BBOPENPL', 1, 64
CELL, TALL, TEAMS, MAX_GRID, MAX_CELLS = 100, 90, 2, 1024, 1 << 20
UNKNOWN, MOST_SEEN = 255, 254
STOPS_MAGIC, STOPS_VERSION, STOPS_HEADER_BYTES = b'BBSTOPS\0', 1, 32
CLASSES, AGES = 3, 2
LEAST_FACTOR, MOST_FACTOR = 0.25, 4.0

# How many usual enemy places there are for each team, and from how many of them a place of each class is seen: a class
# holds this share of the places people walk at, the covered ones first.
ENEMY_PLACES = 300
COVERED_SHARE, OPEN_SHARE = 0.4, 0.8
# Enemies are drawn from people under way in this part of the round, in seconds, faster than so many units a second.
FROM_AGE, TO_AGE, WALKING = 8.0, 100.0, 100.0
# Drawn from each recording and team, and the places of people looked at in each cell, from each recording and in all.
DRAWN, CELL_PLACES_EACH, CELL_PLACES = 400, 2, 6
# A map with fewer recordings than this gets no file: the enemies of a few games say little of the next one.
LEAST_RECORDINGS = 20

# Seconds from one looked-at moment to the next, and how far from it the frame may be that stands for it.
MOMENT, PRESENT = 0.1, 0.2
# Who is slower than this, in units a second, for at least so many moments stands.
STANDING, STANDING_MOMENTS = 20.0, 10
# Lines of sight between enemies are looked at every so many moments. An enemy counts so long after and before.
SIGHT_MOMENTS, SEEN_BEFORE, SEEN_AFTER = 3, 30, 10
# The first second of a round has no stands: players begin at different times.
FIRST_AGE = 1.0
# When each age of the round begins, in seconds. Bots stop as they did in the first of them.
AGE_STARTS = (FIRST_AGE, 10.0, 30.0)
ROUND_AGES = len(AGE_STARTS)
# The round timer goes up by more than this when a round starts, for recordings that tell no freeze time.
TIMER_JUMP = 30.0
# A round of a play record starts where this share of the players begin an episode within so many seconds, and is over
# so long before the next.
ROUND_PLAYERS, START_SPREAD, LEAST_ROUND, ROUND_BREAK = 0.7, 6.0, 12.0, 3.0
# A play record begins an episode a few units from the spawn, which tells the team.
SPAWN_REACH = 400.0
# From a player's origin to its feet, and from its feet to the eyes of one who stands.
FEET, DUCKED_FEET, STANDING_EYES = 36.0, 18.0, 53.0
KINDS = 'begins', 'moving', 'leaves', 'standing'

# Moments have a row, players a column. place is where each one's origin is, no number while he is not there; team is 0
# for terrorists, 1 for the others, -1 for nobody; age is how old the round is in seconds, no number outside one.
Game = namedtuple('Game', 'map place ducked team age')
# low and size are the grid's first cell and its steps each way, seen how many of the enemy places see each cell, teams
# first, then z, y and x. Up to cuts[0] a place is covered, over cuts[1] open.
OpenTable = namedtuple('OpenTable', 'low size cuts recordings seen')


def moments_of(times, begin, count):
    """The row of times that stands for each moment, and whether it is near enough."""
    grid = begin + np.arange(count) * MOMENT
    after = np.clip(np.searchsorted(times, grid), 1, len(times) - 1)
    nearest = np.where(np.abs(times[after - 1] - grid) < np.abs(times[after] - grid), after - 1, after)
    return nearest, np.abs(times[nearest] - grid) < PRESENT


def ages_from(starts, ends, count):
    age = np.full(count, np.nan)
    for start, end in zip(starts, ends):
        age[start:end] = np.arange(end - start) * MOMENT
    return age


def snapshot_game(path):
    """The longest stretch of a spectator's recording whose clock goes on."""
    data = Path(path).read_bytes()
    map_name = spectator_header(path, data)
    player, frame = np.dtype(spectator.PLAYER_FIELDS), struct.Struct('<f4If')
    frames, position = [], spectator.SNAPSHOT_HEADER_BYTES
    while position + spectator.FRAME_BYTES <= len(data):
        time, _, count, _, flags, remaining = frame.unpack_from(data, position)
        position += spectator.FRAME_BYTES
        if position + count * player.itemsize > len(data):
            raise ValueError(f'{path}: cut off')
        frames.append((time, position, count, flags, remaining))
        position += count * player.itemsize
    if len(frames) < 2:
        raise ValueError(f'{path}: holds no play')
    times = np.array([each[0] for each in frames], np.float64)
    if not np.isfinite(times).all():
        raise ValueError(f'{path}: damaged, holds values that are no numbers')
    cuts = np.concatenate([[0], np.flatnonzero(np.diff(times) < 0.0) + 1, [len(times)]])
    longest = np.argmax(np.diff(cuts))
    first, last = cuts[longest], cuts[longest + 1]
    if last - first < 2:
        raise ValueError(f'{path}: holds no play')
    frames, times = frames[first:last], times[first:last]
    count = int((times[-1] - times[0]) / MOMENT) + 1
    nearest, near = moments_of(times, times[0], count)
    columns = 1 + 32
    place = np.full((count, columns, 3), np.nan, np.float32)
    ducked, team = np.zeros((count, columns), bool), np.full((count, columns), -1, np.int8)
    for moment in np.flatnonzero(near):
        _, position, players, _, _ = frames[nearest[moment]]
        found = np.frombuffer(data, player, players, position)
        found = found[((found['flags'] & spectator.ALIVE) != 0) & np.isin(found['team'], spectator.TEAMS)
                      & (found['entity'] > 0) & (found['entity'] < columns)]
        entity = found['entity']
        place[moment, entity] = found['origin']
        ducked[moment, entity] = (found['flags'] & spectator.DUCKING) != 0
        team[moment, entity] = found['team'] - 1
    frozen = np.array([each[3] & 1 for each in frames], bool)[nearest]
    remaining = np.array([each[4] for each in frames])[nearest]
    starts = 1 + np.flatnonzero(~frozen[1:] & (frozen[:-1] | (remaining[1:] > remaining[:-1] + TIMER_JUMP)))
    ends = []
    for start, end in zip(starts, np.append(starts[1:], count)):
        freeze = np.flatnonzero(frozen[start:end])
        ends.append(start + freeze[0] if len(freeze) else end)
    used = np.flatnonzero((team >= 0).any(axis=0))
    return Game(map_name, place[:, used], ducked[:, used], team[:, used], ages_from(starts, ends, count))


def spectator_header(path, data):
    """The map of a spectator's recording."""
    if len(data) < spectator.SNAPSHOT_HEADER_BYTES or data[:len(spectator.SNAPSHOT_MAGIC)] != spectator.SNAPSHOT_MAGIC:
        raise ValueError(f'{path}: not a snapshot file')
    if struct.unpack_from('<I', data, len(spectator.SNAPSHOT_MAGIC))[0] != spectator.SNAPSHOT_VERSION:
        raise ValueError(f'{path}: a snapshot file of another version than {spectator.SNAPSHOT_VERSION}')
    if not struct.unpack_from('<I', data, spectator.SNAPSHOT_FLAGS_OFFSET)[0] & spectator.FROM_SPECTATOR:
        raise ValueError(f'{path}: recorded by a player, not by HLTV or a spectator')
    return data[spectator.SNAPSHOT_MAP_NAME].split(b'\0', 1)[0].decode('utf-8', 'replace').lower()


def play_game(path, sight_of):
    """A game of bots. sight_of gives a map's angles.Sight."""
    map_name, rows = detect.read_play(path)
    runs = [run for run in (detect.runs(rows) if len(rows) else ()) if len(run) > 1]
    if not runs:
        raise ValueError(f'{path}: holds no play')
    spawns = sight_of(map_name).spawns
    begin = min(float(run['time'][0]) for run in runs)
    count = int((max(float(run['time'][-1]) for run in runs) - begin) / MOMENT) + 1
    entities = sorted({float(run['entity'][0]) for run in runs})
    place = np.full((count, len(entities), 3), np.nan, np.float32)
    ducked, team = np.zeros((count, len(entities)), bool), np.full((count, len(entities)), -1, np.int8)
    begins = []
    for run in sorted(runs, key=lambda each: float(each['time'][0])):
        times, column = run['time'].astype(np.float64), entities.index(float(run['entity'][0]))
        where = np.stack([run[axis] for axis in 'xyz'], 1)
        ways = [np.linalg.norm(points - where[0], axis=1).min() for points in spawns]
        begins.append((times[0], column))
        moments = np.arange(int(np.ceil((times[0] - begin) / MOMENT)), int((times[-1] - begin) / MOMENT) + 1)
        nearest, near = moments_of(times, begin + moments[0] * MOMENT, len(moments)) if len(moments) else ([], [])
        kept = moments[near] if len(moments) else moments
        rows_kept = nearest[near] if len(moments) else np.zeros(0, np.int64)
        # An episode that begins elsewhere goes on with a life.
        known = team[:kept[0], column] if len(kept) else np.zeros(0, np.int8)
        known = known[known >= 0]
        side = int(np.argmin(ways)) if min(ways) <= SPAWN_REACH else int(known[-1]) if len(known) else -1
        place[kept, column], ducked[kept, column] = where[rows_kept], run['ducking'][rows_kept] > 0.5
        team[kept, column] = side
    place[team < 0] = np.nan
    starts = []
    for index, (time, _) in enumerate(begins):
        if starts and time - starts[-1] < LEAST_ROUND:
            continue
        joined = {column for other, column in begins[index:] if other - time < START_SPREAD}
        if len(joined) >= ROUND_PLAYERS * len(entities):
            starts.append(time)
    ends = [min(int((after - ROUND_BREAK - begin) / MOMENT), count) for after in starts[1:]] + [count]
    return Game(map_name, place, ducked, team, ages_from([int((start - begin) / MOMENT) for start in starts], ends,
                                                         count))


def feet_of(game):
    feet = game.place.astype(np.float64)
    feet[..., 2] -= np.where(game.ducked, DUCKED_FEET, FEET)
    return feet


def speeds(place):
    """How fast each one goes over the ground, over the two moments around each, one at the ends of a life."""
    ways = np.linalg.norm(np.diff(place[..., :2], axis=0), axis=-1) / MOMENT
    before, after = np.full(place.shape[:2], np.nan), np.full(place.shape[:2], np.nan)
    before[1:], after[:-1] = ways, ways
    speed = np.where(np.isfinite(before), before, after)
    if len(place) > 2:
        around = np.linalg.norm(place[2:, :, :2] - place[:-2, :, :2], axis=-1) / (2.0 * MOMENT)
        speed[1:-1] = np.where(np.isfinite(around) & np.isfinite(place[1:-1, :, 0]), around, speed[1:-1])
    return np.where(np.isfinite(place[..., 0]), speed, np.nan)


def spells(flags):
    """Begin and end of each stretch of True."""
    edges = np.flatnonzero(np.diff(np.concatenate([[False], flags, [False]]).astype(np.int8)))
    return edges[::2], edges[1::2]


def cells_of(points):
    return np.floor(np.asarray(points, np.float64) / (CELL, CELL, TALL)).astype(np.int64)


def walkers(game, feet, speed):
    """The moment and the player of everybody under way where enemies are drawn from."""
    age = np.nan_to_num(game.age, nan=-1.0)[:, None]
    return np.nonzero((game.team >= 0) & (age > FROM_AGE) & (age < TO_AGE) & (np.nan_to_num(speed) > WALKING))


def draw_places(path, seed=0):
    """Of one recording: eyes and feet of people under way, (team, eyes, feet), and feet of people in each cell."""
    game = snapshot_game(path)
    feet, speed = feet_of(game), speeds(game.place)
    rng = np.random.default_rng([seed, *Path(path).stem.encode()])
    under_way = []
    moments, players = walkers(game, feet, speed)
    for team in range(TEAMS):
        own = np.flatnonzero(game.team[moments, players] == team)
        own = rng.choice(own, min(DRAWN, len(own)), replace=False)
        row, column = moments[own], players[own]
        eyes = game.place[row, column].astype(np.float64)
        eyes[:, 2] += np.where(game.ducked[row, column], angles.CROUCHED_EYES, angles.EYES)
        under_way.append((eyes, feet[row, column]))
    row, column = np.nonzero((game.team >= 0) & np.isfinite(game.age)[:, None])
    kept = rng.permutation(len(row))
    there = feet[row[kept], column[kept]]
    cells = cells_of(there)
    _, group = np.unique(cells, axis=0, return_inverse=True)
    order = np.argsort(group.reshape(-1), kind='stable')
    ranks = np.empty(len(order), np.int64)
    sorted_group = group.reshape(-1)[order]
    first = np.concatenate([[True], np.diff(sorted_group) != 0]) if len(order) else np.zeros(0, bool)
    begin = np.maximum.accumulate(np.where(first, np.arange(len(order)), 0)) if len(order) else order
    ranks[order] = np.arange(len(order)) - begin
    return game.map, under_way, there[ranks < CELL_PLACES_EACH]


def seen_from(sight, eyes, enemies):
    """How many of the enemies' eyes see each of eyes."""
    seen = np.zeros(len(eyes), np.int64)
    step = max(1, (1 << 20) // max(len(enemies), 1))
    for begin in range(0, len(eyes), step):
        own = eyes[begin:begin + step]
        clear = sight.clear(np.repeat(own, len(enemies), axis=0), np.tile(enemies, (len(own), 1)))
        seen[begin:begin + step] = clear.reshape(len(own), len(enemies)).sum(axis=1)
    return seen


def nearest_cut(values, share):
    """The whole number up to which the share of values comes nearest to this one."""
    shares = np.cumsum(np.bincount(values, minlength=UNKNOWN)) / len(values)
    return int(np.argmin(np.abs(shares - share)))


def make_table(sight, drawn, seed=0):
    """The OpenTable of a map from what draw_places() gave of each of its recordings, and how the walkers' places are
    shared out over its classes."""
    rng = np.random.default_rng(seed)
    enemies = []
    for team in range(TEAMS):
        pool = np.concatenate([under_way[team][0] for under_way, _ in drawn])
        if len(pool) < ENEMY_PLACES:
            raise ValueError(f'{len(pool)} places of one team are too few to draw {ENEMY_PLACES} from')
        enemies.append(pool[rng.choice(len(pool), ENEMY_PLACES, replace=False)])
    there = np.concatenate([feet for _, feet in drawn])
    there = there[rng.permutation(len(there))]
    cells, group = np.unique(cells_of(there), axis=0, return_inverse=True)
    order = np.argsort(group.reshape(-1), kind='stable')
    begins = np.flatnonzero(np.diff(group.reshape(-1)[order], prepend=-1))
    rank = np.arange(len(order)) - np.repeat(begins, np.diff(np.append(begins, len(order))))
    order = order[rank < CELL_PLACES]
    owner = group.reshape(-1)[order]
    low = cells.min(axis=0)
    size = cells.max(axis=0) - low + 1
    if (size > MAX_GRID).any() or size.prod() > MAX_CELLS:
        raise ValueError(f'players were spread over {size.tolist()} cells, more than a map has')
    seen = np.full((TEAMS, *size[::-1]), UNKNOWN, np.uint8)
    x, y, z = (cells - low).T
    for team in range(TEAMS):
        count = seen_from(sight, there[order] + (0.0, 0.0, STANDING_EYES), enemies[1 - team])
        mean = np.bincount(owner, count, len(cells)) / np.bincount(owner, minlength=len(cells))
        seen[team, z, y, x] = np.minimum(np.rint(mean), MOST_SEEN)
    table = OpenTable(low, size, (0, MOST_SEEN), len(drawn), seen)
    walked = np.concatenate([looked_up(table, feet, np.full(len(feet), team)) for under_way, _ in drawn
                             for team, (_, feet) in enumerate(under_way)])
    walked = walked[walked != UNKNOWN]
    cuts = nearest_cut(walked, COVERED_SHARE), nearest_cut(walked, OPEN_SHARE)
    if cuts[0] >= cuts[1]:
        raise ValueError(f'the places people walk at are all alike: cuts {cuts}')
    table = table._replace(cuts=cuts)
    return table, np.bincount(classes_of(table, walked), minlength=CLASSES) / len(walked)


def looked_up(table, feet, team):
    """How many enemy places see each of these places, UNKNOWN where nobody was."""
    cell = cells_of(np.nan_to_num(feet, nan=-1e6)) - table.low
    inside = ((cell >= 0) & (cell < table.size)).all(axis=-1) & (team >= 0)
    x, y, z = np.where(inside[..., None], cell, 0).transpose(-1, *range(cell.ndim - 1))
    return np.where(inside, table.seen[np.maximum(team, 0), z, y, x], UNKNOWN).astype(np.int64)


def classes_of(table, seen):
    """0 covered, 1 between, 2 open, -1 where nobody was."""
    return np.where(seen == UNKNOWN, -1, np.searchsorted(table.cuts, seen))


def serialize_open(table, crc):
    head = struct.pack('<8s5I3i6I', OPEN_MAGIC, OPEN_VERSION, crc, ENEMY_PLACES, CELL, TALL, *map(int, table.low),
                       *map(int, table.size), *table.cuts, table.recordings)
    return head.ljust(OPEN_HEADER_BYTES, b'\0') + table.seen.tobytes()


def read_open(path, crc):
    data = Path(path).read_bytes()
    if len(data) < OPEN_HEADER_BYTES or data[:len(OPEN_MAGIC)] != OPEN_MAGIC:
        raise ValueError(f'{path}: not a file of open places')
    version, made_for, enemies, cell, tall, *rest = struct.unpack_from('<5I3i6I', data, len(OPEN_MAGIC))
    low, size, cuts = np.array(rest[:3]), np.array(rest[3:6]), tuple(rest[6:8])
    if (version, enemies, cell, tall) != (OPEN_VERSION, ENEMY_PLACES, CELL, TALL):
        raise ValueError(f'{path}: a version this tool does not read')
    if made_for != crc:
        raise ValueError(f'{path}: made for another version of the map, {made_for:08x}, the .bsp is {crc:08x}')
    if (size < 1).any() or (size > MAX_GRID).any() or size.prod() > MAX_CELLS or not cuts[0] < cuts[1] <= MOST_SEEN:
        raise ValueError(f'{path}: damaged')
    if len(data) != OPEN_HEADER_BYTES + TEAMS * size.prod():
        raise ValueError(f'{path}: has the wrong size')
    seen = np.frombuffer(data, np.uint8, -1, OPEN_HEADER_BYTES).reshape(TEAMS, *size[::-1])
    return OpenTable(low, size, cuts, rest[8], seen)


def serialize_stops(factors):
    """factors are those of beginning, then of leaving, by the age of the round, then by class."""
    factors = np.asarray(factors, '<f4')
    if factors.shape != (2, AGES, CLASSES) or not ((factors >= LEAST_FACTOR) & (factors <= MOST_FACTOR)).all():
        raise ValueError(f'factors lie from {LEAST_FACTOR:g} to {MOST_FACTOR:g}')
    return struct.pack('<8s3I', STOPS_MAGIC, STOPS_VERSION, AGES, CLASSES).ljust(STOPS_HEADER_BYTES, b'\0') + (
        factors.tobytes())


def read_stops(path):
    data = Path(path).read_bytes()
    if len(data) < STOPS_HEADER_BYTES or struct.unpack_from('<8s3I', data) != (STOPS_MAGIC, STOPS_VERSION, AGES,
                                                                              CLASSES):
        raise ValueError(f'{path}: not a file of stops that this tool reads')
    if len(data) != STOPS_HEADER_BYTES + 4 * 2 * AGES * CLASSES:
        raise ValueError(f'{path}: has the wrong size')
    factors = np.frombuffer(data, '<f4', -1, STOPS_HEADER_BYTES).reshape(2, AGES, CLASSES).astype(np.float64)
    if not ((factors >= LEAST_FACTOR) & (factors <= MOST_FACTOR)).all():
        raise ValueError(f'{path}: holds factors that cannot be')
    return factors


def standing_spells(speed, live):
    """Whether each player stands at each moment, for long enough."""
    stands = np.zeros(speed.shape, bool)
    slow = live & (np.nan_to_num(speed, nan=np.inf) < STANDING)
    for player in range(speed.shape[1]):
        for begin, end in zip(*spells(slow[:, player])):
            stands[begin:end, player] = end - begin >= STANDING_MOMENTS
    return stands


def in_sight(sight, game, live):
    """Whether a living enemy had a clear line to each player in the last moments or will have in the next."""
    lines = []
    for moment in range(0, len(live), SIGHT_MOMENTS):
        own, others = (np.flatnonzero(live[moment] & (game.team[moment] == team)) for team in range(TEAMS))
        pairs = np.stack(np.meshgrid(own, others, indexing='ij'), -1).reshape(-1, 2)
        lines.append(np.column_stack([np.full(len(pairs), moment), pairs]))
    lines = np.concatenate(lines) if lines else np.zeros((0, 3), np.int64)
    eyes = game.place.astype(np.float64)
    eyes[..., 2] += np.where(game.ducked, angles.CROUCHED_EYES, angles.EYES)
    seen = np.zeros(live.shape, np.int64)
    step = 1 << 20
    for begin in range(0, len(lines), step):
        moment, one, other = lines[begin:begin + step].T
        clear = sight.clear(eyes[moment, one], eyes[moment, other])
        for later in range(SIGHT_MOMENTS):
            row = moment[clear] + later
            inside = row < len(live)
            seen[row[inside], one[clear][inside]] = 1
            seen[row[inside], other[clear][inside]] = 1
    total = np.concatenate([np.zeros((1, live.shape[1]), np.int64), np.cumsum(seen, axis=0)])
    moment = np.arange(len(live))
    return total[np.minimum(moment + SEEN_AFTER, len(live))] > total[np.maximum(moment - SEEN_BEFORE, 0)]


def count_game(game, sight, table):
    """How many stands begin and end and how many moments people move and stand, by the round's age and the class of the
    place, while no enemy is about."""
    age = np.nan_to_num(game.age, nan=-1.0)
    live = (game.team >= 0) & np.isfinite(game.age)[:, None]
    speed = speeds(game.place)
    stands = standing_spells(speed, live)
    quiet = live & ~in_sight(sight, game, live) & (age >= FIRST_AGE)[:, None]
    kind = classes_of(table, looked_up(table, feet_of(game), game.team.astype(np.int64)))
    when = np.searchsorted(AGE_STARTS, age, side='right')[:, None] - 1
    standing, moving = quiet & stands, quiet & ~stands
    begins, leaves = np.zeros(live.shape, bool), np.zeros(live.shape, bool)
    begins[:-1] = moving[:-1] & stands[1:]
    leaves[:-1] = standing[:-1] & ~stands[1:] & live[1:]

    def table_of(flags):
        return np.array([[int((flags & (when == one) & (kind == other)).sum()) for other in range(CLASSES)]
                         for one in range(ROUND_AGES)]).tolist()

    return {name: table_of(flags) for name, flags in zip(KINDS, (begins, moving, leaves, standing))}


_maps = {}


def sight_in(folder):
    def sight_of(name):
        if (folder, name) not in _maps:
            _maps[folder, name] = angles.Sight(Path(folder) / f'{name}.bsp')
        return _maps[folder, name]
    return sight_of


def count_file(work):
    path, folder, tables = work
    sight_of = sight_in(folder)
    game = play_game(path, sight_of) if Path(path).suffix == '.bbplay' else snapshot_game(path)
    sight = sight_of(game.map)
    table = read_open(Path(tables) / f'{game.map}.bbopen', sight.crc)
    return {'file': str(path), 'map': game.map, **count_game(game, sight, table)}


def added(games):
    return {name: np.sum([game[name] for game in games], axis=0).astype(np.float64) for name in KINDS}


def rates(games):
    """Stands begun a second of moving and ended a second of standing, by age and class: (2, ROUND_AGES, CLASSES)."""
    total = added(games)
    if not all(total[name].all() for name in ('moving', 'standing')):
        raise ValueError('some places have no time to count stops in')
    return np.stack([total['begins'] / total['moving'], total['leaves'] / total['standing']]) / MOMENT


def targets(people, bots):
    """People's rates from the second age on, scaled so that the bot begins and ends as many stands as before."""
    total, wanted = added(bots), rates(people)[:, 1:]
    for index, (events, time) in enumerate((('begins', 'moving'), ('leaves', 'standing'))):
        expected = (wanted[index] * total[time][1:]).sum() * MOMENT
        wanted[index] *= total[events][1:].sum() / expected
    return wanted


def corrected(factors, wanted, measured):
    """The factors that would bring the rates measured with these to the wanted ones, if a rate went as its factor."""
    measured = np.maximum(measured[:, 1:], 1e-9)
    return np.clip(factors * wanted / measured, LEAST_FACTOR, MOST_FACTOR)


def table_text(title, values):
    names = 'covered', 'between', 'open'
    lines = [f'{title:26}' + ''.join(f'{name:>9}' for name in names)]
    ages = [f'from {start:g} s' for start in AGE_STARTS[-values.shape[1]:]]
    for index, what in enumerate(('begin', 'leave')):
        lines += [f'  {what} {age:18}' + ''.join(f'{value:9.3f}' for value in row)
                  for age, row in zip(ages, values[index])]
    return '\n'.join(lines)


def run_pool(function, work, jobs):
    if jobs == 1:
        return list(map(function, work))
    with Pool(jobs) as pool:
        return pool.map(function, work, chunksize=1)


def open_main(args):
    found = defaultdict(list)
    for name, *drawn in run_pool(draw_places, args.recordings, args.jobs):
        found[name].append(drawn)
    for name, drawn in sorted(found.items()):
        if len(drawn) < args.least:
            raise ValueError(f'{name}: {len(drawn)} recordings, it needs at least {args.least}')
    work = [(str(args.maps / f'{name}.bsp'), drawn) for name, drawn in sorted(found.items())]
    for name, (data, crc, table, shares) in zip(sorted(found), run_pool(make_open, work, args.jobs)):
        places.write(args.output / f'{name}.bbopen', data)
        cells = int((table.seen[0] != UNKNOWN).sum())
        print(f'{name} {crc:08x}: {table.recordings} recordings, {cells} cells, '
              f'covered up to {table.cuts[0]} and open from {table.cuts[1] + 1} of {ENEMY_PLACES} enemy places, '
              f'{" ".join(f"{100 * share:.0f}" for share in shares)} % of walking, {len(data)} bytes')


def make_open(work):
    path, drawn = work
    sight = angles.Sight(path)
    try:
        table, shares = make_table(sight, drawn)
    except ValueError as error:
        raise ValueError(f'{path}: {error}') from None
    return serialize_open(table, sight.crc), sight.crc, table, shares


def count_main(args):
    folder = args.maps if args.open is None else args.open
    games = run_pool(count_file, [(path, str(args.maps), str(folder)) for path in args.games], args.jobs)
    places.write(args.output, (json.dumps(games, indent=1) + '\n').encode())
    print(f'{len(games)} games')
    print(table_text('stands a second', rates(games)))


def factors_main(args):
    people, bots = (json.loads(path.read_text(encoding='utf-8')) for path in (args.people, args.bots))
    wanted = targets(people, bots)
    if (args.played is None) != (args.before is None):
        raise ValueError('--played and --from go together')
    before, played = np.ones((2, AGES, CLASSES)), bots
    if args.played is not None:
        before, played = read_stops(args.before), json.loads(args.played.read_text(encoding='utf-8'))
    measured = rates(played)
    factors = corrected(before, wanted, measured)
    places.write(args.output, serialize_stops(factors))
    print(table_text('wanted, a second', wanted))
    print(table_text('measured', measured[:, 1:]))
    print(f'mean |log(measured / wanted)| {np.abs(np.log(measured[:, 1:] / wanted)).mean():.3f}')
    print(table_text('factors', factors))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    made = commands.add_parser('open', help='write <map>.bbopen for the maps of these recordings')
    made.add_argument('recordings', nargs='+', help='.bbsnap files of HLTV or a spectator')
    made.add_argument('--output', type=Path, required=True, help='folder for the files')
    made.add_argument('--least', type=int, default=LEAST_RECORDINGS,
                      help='recordings a map needs (default %(default)s)')
    counted = commands.add_parser('count', help='count stands in recordings or play records')
    counted.add_argument('games', nargs='+', help='.bbsnap or .bbplay files')
    counted.add_argument('--open', type=Path, help='folder with their .bbopen files, if not that of --maps')
    counted.add_argument('--output', type=Path, required=True, help='the .json file to write')
    for command in (made, counted):
        command.add_argument('--maps', type=Path, required=True, help='folder with the .bsp files')
        command.add_argument('--jobs', type=int, default=1, help='games at a time (default %(default)s)')
    fitted = commands.add_parser('factors', help='set the factors of a .bbstops file')
    fitted.add_argument('people', type=Path, help='what people do, from count')
    fitted.add_argument('bots', type=Path, help='what bots do without the file')
    fitted.add_argument('output', type=Path, help='the .bbstops file to write')
    fitted.add_argument('--played', type=Path, help='what bots do with the file of --from')
    fitted.add_argument('--from', type=Path, dest='before', help='the file they played with')
    args = parser.parse_args(argv)
    try:
        {'open': open_main, 'count': count_main, 'factors': factors_main}[args.command](args)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
