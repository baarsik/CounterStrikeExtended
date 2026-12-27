#!/usr/bin/env python3
"""Count how much players hold each other up in doors, over whole games.

A door, a corridor or any other way under 100 units wide is an opening here. The
tool finds a map's openings from its .bsp and .nav, and counts in play records
(.bbplay) of whole games, which hold every bot's place, how long two or more of a
team are slow at one together and how long players take to pass through one.
Nothing of it comes from the cost that self-play charges for being in a
teammate's way (bot_brain_place_costs), so it can judge that cost. Needs only
numpy.

    python3 tools/botbrain_doors.py --maps ~/BotBrainData/maps ~/BotBrainData/measure/new [folder or file...]
        [--json out.json]

Every folder is a table of its own, with a column for each map. A folder may hold
.bbsnap files of demo2snap instead, for people: of HLTV every player counts, of a
player's own recording only that player, beside whom the server sends all others.
"""
import argparse
import json
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_detect as detect  # noqa: E402
import botbrain_spectator as spectator  # noqa: E402

np = detect.np

# A version 30 .bsp file: its lumps, and the records of those used here.
BSP_VERSION = 30
BSP_LUMPS = 15
ENTITIES, PLANES, CLIP_NODES, MODELS = 0, 1, 9, 14
PLANE = [('normal', '<f4', 3), ('distance', '<f4'), ('type', '<i4')]
CLIP_NODE = [('plane', '<i4'), ('children', '<i2', 2)]
MODEL = [('mins', '<f4', 3), ('maxs', '<f4', 3), ('origin', '<f4', 3), ('heads', '<i4', 4), ('leaves', '<i4'),
         ('faces', '<i4', 2)]
SOLID = -2
# Hulls by the engine's numbers, with half their height.
STANDING, DUCKING = (1, 36.0), (3, 18.0)
HALF_BODY = 16.0
# Brush entities in players' way, as in src/botbrain/map/bsp.cpp. Doors open.
WALLS = ('func_wall', 'func_wall_toggle', 'func_breakable', 'func_pushable', 'func_conveyor')
# Where the players of each team begin a round.
SPAWNS = {'info_player_deathmatch': 1, 'info_player_start': 2}

# A .nav file: ReGameDLL writes version 5. Bytes of what is skipped.
NAV_MAGIC = 0xFEEDFACE
NAV_VERSION = 5
HIDING_SPOT_BYTES, APPROACH_BYTES, ENCOUNTER_SPOT_BYTES = 17, 14, 5

# Units from one looked-at place of the ground to the next.
CELL = 16.0
# A place is narrow when a body there has less than this from wall to wall, its own 32 included, and can go on
# ALONG units both ways across that line.
NARROW = 100.0
ALONG = 64.0
DIRECTIONS = 16
# How finely a way is looked at.
STEP = 4.0
# A body is lifted so far, as steps and thresholds do not stop it.
STEP_UP = 18.0
# So near a narrow place, over the ground, is at the opening.
AT_OPENING = 64.0
LEVEL = 48.0

# Seconds from one looked-at moment to the next, and for how long a player's last place stands.
MOMENT = 1.0 / 16.0
PRESENT = 0.2
# Speeds are what a place changed in so many seconds: HLTV's own are far off.
SPEED_SECONDS = 0.2
# A life ends where its record has a gap this long or where nobody can have walked.
LONGEST_GAP = 1.0
MOST_SPEED = 2000.0
TELEPORT_MARGIN = 64.0
# Players leave their spawn together, and wait there: a life counts once it has been so far from where it began.
LEFT_SPAWN = 300.0
# A life that begins within this distance of a team's spawn is that team's.
AT_SPAWN = 200.0

# Slower than this a player stands, creeps or walks.
SLOW = 100.0
# Distances of a slow player from the nearest slow teammate. The last band tells when players only stop a step
# farther back.
BANDS = ((0.0, 60.0), (60.0, 130.0), (130.0, 200.0))
TOGETHER = 130.0
HOLD_UP_SECONDS = 1.0
# Somebody who leaves an opening this far from where he came into it has passed through.
PASSED = 96.0
RUN = 250.0
# No pass counts as having lost more: who stays longer holds the place.
MOST_LOST = 10.0
LONG_LOSS = 2.0
# A recording that shows teammates for less than this share of its player's life tells nothing of hold-ups: in 85 of
# 144 of public servers demo2snap finds no teammate at all.
LEAST_COMPANY = 0.1

SECONDS_PER_MINUTE = 60.0
ALL = 'all'


class Bsp:
    """What stops a player's body in a map."""

    def __init__(self, data):
        header = 4 + BSP_LUMPS * 8
        if len(data) < header or struct.unpack_from('<i', data)[0] != BSP_VERSION:
            raise ValueError('not a version 30 map')
        lumps = np.frombuffer(data, '<i4', BSP_LUMPS * 2, 4).reshape(-1, 2)

        def lump(index, record):
            begin, size = lumps[index]
            if begin < 0 or size < 0 or begin + size > len(data):
                raise ValueError('a damaged map')
            record = np.dtype(record)
            return np.frombuffer(data, record, size // record.itemsize, begin)

        nodes, planes = lump(CLIP_NODES, CLIP_NODE), lump(PLANES, PLANE)
        self.models = lump(MODELS, MODEL)
        if not len(self.models) or (len(nodes) and not (0 <= nodes['plane'].min() <= nodes['plane'].max() < len(planes)
                                                        and nodes['children'].max() < len(nodes))):
            raise ValueError('a damaged map')
        self.normals = planes['normal'][nodes['plane']]
        self.distances = planes['distance'][nodes['plane']]
        self.children = nodes['children'].astype(np.int32)
        text = lump(ENTITIES, 'S1').tobytes().split(b'\0', 1)[0].decode('latin-1')
        self.entities = [dict(re.findall(r'"([^"]*)"\s*"([^"]*)"', block)) for block in re.findall(r'{([^{}]*)}', text)]
        self.walls = [(self.models[int(entity['model'][1:])], place_of(entity)) for entity in self.entities
                      if entity.get('classname') in WALLS and re.fullmatch(r'\*\d+', entity.get('model', ''))
                      and int(entity['model'][1:]) < len(self.models)]

    def inside(self, head, points):
        """Which points lie in the solid part of the tree of clip nodes that begins at head."""
        solid = np.zeros(len(points), bool)
        if not 0 <= head < len(self.children):
            return solid
        nodes, left = np.full(len(points), head, np.int32), np.arange(len(points))
        # A sound tree is never deeper than it has nodes.
        for _ in range(len(self.children) + 1):
            if not len(left):
                return solid
            behind = np.einsum('ij,ij->i', self.normals[nodes], points) < self.distances[nodes]
            nodes = self.children[nodes, behind.astype(np.int8)]
            leaves = nodes < 0
            solid[left[leaves]] = nodes[leaves] == SOLID
            nodes, left, points = nodes[~leaves], left[~leaves], points[~leaves]
        raise ValueError('a damaged map')

    def solid(self, points, hull):
        """At which of these places a player's body, its middle there, would be in a wall."""
        points = np.asarray(points, np.float32)
        number, half_height = hull
        size = np.array([HALF_BODY, HALF_BODY, half_height]) + 1.0
        solid = self.inside(self.models['heads'][0, number], points)
        for model, origin in self.walls:
            near = np.flatnonzero(~solid & (points > model['mins'] + origin - size).all(1)
                                  & (points < model['maxs'] + origin + size).all(1))
            if len(near):
                solid[near] = self.inside(model['heads'][number], points[near] - origin)
        return solid


def place_of(entity):
    """The origin of a map's entity."""
    values = [float(value) for value in entity.get('origin', '0 0 0').split()]
    return np.array(values if len(values) == 3 else [0.0] * 3, np.float32)


def read_nav(data):
    """The areas of a .nav file: x and y of both corners, and the ground's height at the corners (x0, y0), (x1, y0),
    (x0, y1) and (x1, y1)."""
    position = 0

    def take(layout):
        nonlocal position
        values = struct.unpack_from('<' + layout, data, position)
        position += struct.calcsize('<' + layout)
        return values

    def skip(size, layout):
        nonlocal position
        # Read first: it moves the position itself.
        many = take(layout)[0]
        position += size * many

    try:
        magic, version = take('2I')
        if magic != NAV_MAGIC or version != NAV_VERSION:
            raise ValueError('not a version 5 navigation file')
        take('I')
        for _ in range(take('H')[0]):
            skip(1, 'H')
        areas = []
        for _ in range(take('I')[0]):
            _, _, x0, y0, z00, x1, y1, z11, z10, z01 = take('IB8f')
            for _ in range(4):
                skip(4, 'I')
            skip(HIDING_SPOT_BYTES, 'B')
            skip(APPROACH_BYTES, 'B')
            for _ in range(take('I')[0]):
                take('IBIB')
                skip(ENCOUNTER_SPOT_BYTES, 'B')
            take('H')
            areas.append((x0, y0, x1, y1, z00, z10, z01, z11))
    except struct.error as error:
        raise ValueError('a navigation file that is cut off') from error
    return np.array(areas, np.float64).reshape(-1, 8)


def ground(areas):
    """Places CELL units apart on the ground that players can reach, as x, y and z."""
    places = []
    for x0, y0, x1, y1, z00, z10, z01, z11 in areas:
        x, y = (np.arange(np.ceil(low / CELL - 0.5), np.ceil(high / CELL - 0.5)) * CELL + CELL / 2
                for low, high in ((x0, x1), (y0, y1)))
        x, y = (values.ravel() for values in np.meshgrid(x, y))
        if len(x):
            u, v = (x - x0) / (x1 - x0), (y - y0) / (y1 - y0)
            places.append(np.stack([x, y, (z00 * (1 - u) + z10 * u) * (1 - v) + (z01 * (1 - u) + z11 * u) * v], 1))
    return np.concatenate(places) if places else np.zeros((0, 3))


def narrow(bsp, places, hull):
    """At which of these places of a body's middle the way is narrow and goes on both ways."""
    angles = np.arange(DIRECTIONS) * 2.0 * np.pi / DIRECTIONS
    ways = np.stack([np.cos(angles), np.sin(angles), np.zeros(DIRECTIONS)], 1)
    room = NARROW - 2 * HALF_BODY
    free = np.zeros((len(places), DIRECTIONS))
    goes = np.ones((len(places), DIRECTIONS), bool)
    for reach in np.arange(STEP, max(room, ALONG) + STEP / 2, STEP):
        place, way = np.nonzero(goes)
        stopped = bsp.solid(places[place] + reach * ways[way], hull)
        goes[place[stopped], way[stopped]] = False
        free[place[~stopped], way[~stopped]] = reach
    # The way on need not be square to the narrowest line across.
    onward = np.maximum(free, np.maximum(np.roll(free, 1, 1), np.roll(free, -1, 1))) >= ALONG
    half, quarter = DIRECTIONS // 2, DIRECTIONS // 4
    across = free + np.roll(free, -half, 1) < room
    return (across & np.roll(onward, -quarter, 1) & np.roll(onward, quarter, 1)).any(1)


def narrow_ground(bsp, places):
    """Those places of the ground where a player who stands, or can only crouch there, is in a narrow way."""
    found, left = [], places
    for hull in (STANDING, DUCKING):
        bodies = left + [0.0, 0.0, hull[1] + STEP_UP]
        fits = ~bsp.solid(bodies, hull) if len(left) else np.zeros(0, bool)
        found.append(left[fits][narrow(bsp, bodies[fits], hull)] if fits.any() else left[:0])
        left = left[~fits]
    return np.concatenate(found)


class Openings:
    """The openings of a map: which places are at one, and whose spawn is where."""

    def __init__(self, bsp, areas):
        reach = int(AT_OPENING // CELL)
        steps = np.arange(-reach, reach + 1)
        dx, dy, dz = (axis.ravel() for axis in np.meshgrid(steps, steps, (-LEVEL / 2, 0.0, LEVEL / 2)))
        near = np.hypot(dx, dy) * CELL <= AT_OPENING
        around = np.stack([dx * CELL, dy * CELL, dz], 1)[near]
        self.narrow = narrow_ground(bsp, ground(areas))
        self.cells = np.unique(self.cell(self.narrow[:, None] + around)) if len(self.narrow) else np.zeros(0, np.int64)
        self.spawns = [(place_of(entity), SPAWNS[entity['classname']]) for entity in bsp.entities
                       if entity.get('classname') in SPAWNS]

    @staticmethod
    def cell(feet):
        """A number for the cell that each place lies in."""
        x, y, z = (np.floor(feet[..., axis] / size).astype(np.int64) + (1 << 15)
                   for axis, size in enumerate((CELL, CELL, LEVEL)))
        return ((x << 32) | (y << 16) | z).ravel()

    def at(self, feet):
        """Which of these places, of a player's feet, are at an opening."""
        if not len(self.cells):
            return np.zeros(len(feet), bool)
        cells = self.cell(feet)
        return self.cells[np.searchsorted(self.cells, cells).clip(0, len(self.cells) - 1)] == cells

    def team_at(self, place):
        """Whose spawn this place is at, 0 for nobody's."""
        distance, team = min(((np.linalg.norm(place - spawn), team) for spawn, team in self.spawns),
                             default=(np.inf, 0))
        return team if distance <= AT_SPAWN else 0


def read_openings(folder, map_name):
    """The openings of a map whose .bsp and .nav are in a folder."""
    files = {path.name.lower(): path for path in Path(folder).iterdir()}
    parts = []
    for ending, read in (('.bsp', Bsp), ('.nav', read_nav)):
        path = files.get(map_name + ending)
        if path is None:
            raise ValueError(f'{folder}: has no {map_name}{ending}')
        try:
            parts.append(read(path.read_bytes()))
        except ValueError as error:
            raise ValueError(f'{path}: {error}') from error
    return Openings(*parts)


class Life:
    """One player from a spawn, or from where his record begins, to its end."""

    def __init__(self, entity, team, times, places, counts=True):
        self.entity, self.team, self.times, self.places, self.counts = entity, team, times, places, counts


def split_lives(times, places):
    """The places in times of each life."""
    elapsed = np.diff(times)
    steps = np.linalg.norm(np.diff(places, axis=0), axis=1)
    return spectator.pieces((elapsed < 0.0) | (elapsed > LONGEST_GAP)
                            | (steps > TELEPORT_MARGIN + MOST_SPEED * np.maximum(elapsed, 0.0)))


def play_lives(rows, openings):
    """The lives in the rows of a play record, which names no team: where a life begins tells it."""
    for entity in np.unique(rows['entity']):
        own = rows[rows['entity'] == entity]
        times = own['time'].astype(np.float64)
        places = np.stack([own[axis].astype(np.float64) for axis in 'xyz'], 1)
        team = 0
        for life in split_lives(times, places):
            team = openings.team_at(places[life[0]]) or team
            yield Life(entity, team, times[life], places[life])


def snapshot_lives(path):
    """The map of a .bbsnap file and the lives in it. In a player's own recording only his own count."""
    data = Path(path).read_bytes()
    if len(data) < spectator.SNAPSHOT_HEADER_BYTES or data[:len(spectator.SNAPSHOT_MAGIC)] != spectator.SNAPSHOT_MAGIC:
        raise ValueError(f'{path}: not a snapshot file')
    if struct.unpack_from('<I', data, len(spectator.SNAPSHOT_MAGIC))[0] != spectator.SNAPSHOT_VERSION:
        raise ValueError(f'{path}: a snapshot file of another version than {spectator.SNAPSHOT_VERSION}')
    watched = struct.unpack_from('<I', data, spectator.SNAPSHOT_FLAGS_OFFSET)[0] & spectator.FROM_SPECTATOR
    player = np.dtype(spectator.PLAYER_FIELDS)
    times, owners, players = [], [], [np.zeros(0, player)]
    position = spectator.SNAPSHOT_HEADER_BYTES
    while position + spectator.FRAME_BYTES <= len(data):
        time, _, count, self_index = struct.unpack_from('<f3I', data, position)
        position += spectator.FRAME_BYTES
        if position + count * player.itemsize > len(data):
            break
        found = np.frombuffer(data, player, count, position)
        players.append(found)
        times.append(np.full(count, time, np.float64))
        owners.append(np.full(count, found['entity'][self_index] if self_index < count else -1))
        position += count * player.itemsize
    players = np.concatenate(players)
    times, owners = (np.concatenate(parts) if parts else np.zeros(0) for parts in (times, owners))
    lives = []
    for entity in np.unique(players['entity']):
        # The dead stay in the file, so that they mark where a life ends.
        own = np.flatnonzero(players['entity'] == entity)
        side = np.where((players['flags'][own] & spectator.ALIVE) != 0, players['team'][own], 0)
        for alive in spectator.pieces(np.diff(side) != 0):
            if side[alive[0]] not in spectator.TEAMS:
                continue
            alive = own[alive]
            for life in split_lives(times[alive], players['origin'][alive].astype(np.float64)):
                rows = alive[life]
                lives.append(Life(entity, int(players['team'][rows[0]]), times[rows],
                                  players['origin'][rows].astype(np.float64),
                                  bool(watched) or bool((owners[rows] == entity).mean() > 0.5)))
    name = data[spectator.SNAPSHOT_MAP_NAME].split(b'\0', 1)[0].decode('utf-8', 'replace').lower()
    return name, lives


class Moments:
    """Every life of a game at the same moments, MOMENT seconds apart: a row for each moment, a column for each
    player."""

    def __init__(self, lives, openings):
        entities = {entity: index for index, entity in enumerate(sorted({life.entity for life in lives}))}
        begin = min(life.times[0] for life in lives)
        clock = begin + np.arange(int((max(life.times[-1] for life in lives) - begin) / MOMENT) + 1) * MOMENT
        shape = (len(clock), len(entities))
        self.place = np.zeros((*shape, 3))
        self.speed = np.zeros(shape)
        # 0 while a player is not there.
        self.team = np.zeros(shape, np.int8)
        self.life = np.full(shape, -1)
        self.counts = np.zeros(shape, bool)
        self.at = np.zeros(shape, bool)
        half = SPEED_SECONDS / 2
        for number, life in enumerate(lives):
            if len(life.times) < 2:
                continue
            first, last = np.searchsorted(clock, (life.times[0], life.times[-1]))
            when = clock[first:last]
            seen = np.searchsorted(life.times, when, side='right') - 1
            rows, column = slice(first, last), entities[life.entity]

            def places(times):
                return np.stack([np.interp(times, life.times, axis) for axis in life.places.T], 1)

            here = places(when)
            before, after = np.maximum(when - half, life.times[0]), np.minimum(when + half, life.times[-1])
            way = places(after) - places(before)
            there = when - life.times[seen] <= PRESENT
            left = np.maximum.accumulate(np.linalg.norm(here - life.places[0], axis=1) > LEFT_SPAWN)
            self.place[rows, column] = here
            self.speed[rows, column] = np.hypot(way[:, 0], way[:, 1]) / (after - before)
            self.team[rows, column] = np.where(there, life.team, 0)
            self.life[rows, column] = np.where(there, number, -1)
            self.counts[rows, column] = there & left & life.counts
        there = self.life >= 0
        # A player's feet are half its height below its middle; one that crouches is told apart by nothing here.
        self.at[there] = openings.at(self.place[there] - [0.0, 0.0, STANDING[1]])


def nearest(moments, slow_only):
    """How far each player's nearest teammate is, or nearest slow one, at each moment."""
    players = moments.team.shape[1]
    found = np.full(moments.team.shape, np.inf)
    slow = moments.speed < SLOW
    for one in range(players):
        for other in range(one + 1, players):
            rows = np.flatnonzero((moments.team[:, one] != 0) & (moments.team[:, one] == moments.team[:, other]))
            apart = np.linalg.norm(moments.place[rows, one] - moments.place[rows, other], axis=1)
            for own, mate in ((one, other), (other, one)):
                kept = slow[rows, mate] if slow_only else np.ones(len(rows), bool)
                found[rows[kept], own] = np.minimum(found[rows[kept], own], apart[kept])
    return found


def stretches(flags):
    """Begin and end of each stretch of True."""
    edges = np.flatnonzero(np.diff(np.concatenate([[False], flags, [False]]).astype(np.int8)))
    return edges[::2], edges[1::2]


def count(lives, openings):
    """What one game came to, in numbers that add up over games."""
    totals = dict.fromkeys(('seconds', 'company', *(f'together {low:g}' for low, _ in BANDS), 'hold-ups', 'passes',
                            'long', 'alone', 'alone lost', 'near', 'near lost'), 0.0)
    lives = [life for life in lives if len(life.times) > 1]
    if not lives:
        return totals
    moments = Moments(lives, openings)
    slow_mate, mate = nearest(moments, True), nearest(moments, False)
    totals['seconds'] = moments.counts.sum() * MOMENT
    totals['company'] = (moments.counts & np.isfinite(mate)).sum() * MOMENT
    waits = moments.counts & moments.at & (moments.speed < SLOW)
    for low, high in BANDS:
        totals[f'together {low:g}'] = (waits & (slow_mate >= low) & (slow_mate < high)).sum() * MOMENT
    for player in range(moments.team.shape[1]):
        for begin, end in zip(*stretches((waits & (slow_mate < TOGETHER))[:, player])):
            totals['hold-ups'] += (end - begin) * MOMENT >= HOLD_UP_SECONDS
        life = moments.life[:, player]
        for begin, end in zip(*stretches((moments.counts & moments.at)[:, player])):
            # Only who comes in and goes out again alive, and in sight, has passed.
            if (begin == 0 or end == len(life) or not moments.counts[begin - 1, player]
                    or not life[begin - 1] == life[begin] == life[end - 1] == life[end]):
                continue
            way = np.linalg.norm(moments.place[end, player] - moments.place[begin - 1, player])
            if way < PASSED:
                continue
            lost = min((end - begin + 1) * MOMENT - way / RUN, MOST_LOST)
            company = 'near' if mate[begin:end, player].min() < TOGETHER else 'alone'
            totals['passes'] += 1
            totals['long'] += lost > LONG_LOSS
            totals[company] += 1
            totals[company + ' lost'] += lost
    return totals


# Name, unit, what is divided by what, and times how much.
ROWS = {
    'slow together, under 60': ('% of life', ('together 0',), 'seconds', 100.0),
    'slow together, 60 to 130': ('% of life', ('together 60',), 'seconds', 100.0),
    'slow together, under 130': ('% of life', ('together 0', 'together 60'), 'seconds', 100.0),
    'slow together, 130 to 200': ('% of life', ('together 130',), 'seconds', 100.0),
    'hold-ups of a second': ('a player in 10 min', ('hold-ups',), 'seconds', 10 * SECONDS_PER_MINUTE),
    'passes': ('a player a min', ('passes',), 'seconds', SECONDS_PER_MINUTE),
    'lost in a pass, alone': ('s', ('alone lost',), 'alone', 1.0),
    'lost in a pass, with company': ('s', ('near lost',), 'near', 1.0),
    'passes with 2 s lost': ('% of passes', ('long',), 'passes', 100.0),
}


def ratio(games, parts, whole, scale):
    """A ratio of sums over games and its standard error, by leaving out one game at a time; None where there is
    nothing to divide by."""
    above = np.array([sum(game[part] for part in parts) for game in games], np.float64)
    below = np.array([game[whole] for game in games], np.float64)
    if below.sum() <= 0:
        return None
    value = scale * above.sum() / below.sum()
    rest = below.sum() - below
    if len(games) < 2 or (rest <= 0).any():
        return value, None
    without = scale * (above.sum() - above) / rest
    return value, float(np.sqrt((len(games) - 1) / len(games) * ((without - without.mean()) ** 2).sum()))


def files_of(path):
    path = Path(path).expanduser()
    if not path.is_dir():
        return [path]
    return sorted(file for file in path.iterdir() if file.suffix in ('.bbplay', '.bbsnap'))


def read_games(path, maps, known, log=print):
    """The numbers of every game of a folder, by map. known keeps the openings of the maps read so far."""
    games, alone = {}, 0
    for file in files_of(path):
        if file.suffix == '.bbplay':
            map_name, rows = detect.read_play(file)
        else:
            map_name, lives = snapshot_lives(file)
        if map_name not in known:
            try:
                known[map_name] = read_openings(maps, map_name)
            except ValueError as error:
                known[map_name] = None
                log(f'{error}: its games are left out')
        if known[map_name] is not None:
            if file.suffix == '.bbplay':
                lives = list(play_lives(rows, known[map_name]))
            totals = count(lives, known[map_name])
            if totals['company'] <= LEAST_COMPANY * totals['seconds']:
                alone += 1
            else:
                games.setdefault(map_name, []).append(totals)
    if alone:
        log(f'{path}: {alone} of its files are left out, which show no life with teammates')
    return games


def summary(games):
    """Each row's value and error for each map, and for all of them together."""
    columns = {**games, ALL: [game for of_map in games.values() for game in of_map]} if len(games) > 1 else games
    return {name: {column: ratio(of_column, parts, whole, scale) for column, of_column in columns.items()}
            for name, (_, parts, whole, scale) in ROWS.items()}


def shown(value):
    if value is None:
        return '-'
    return f'{value[0]:.2f}' if value[1] is None else f'{value[0]:.2f} +- {value[1]:.2f}'


def table_text(title, games):
    """One folder's table."""
    rows = summary(games)
    columns = list(next(iter(rows.values())))
    minutes = {column: sum(game['seconds'] for of_map, of in games.items() if column in (of_map, ALL) for game in of)
               / SECONDS_PER_MINUTE for column in columns}
    number = {column: sum(len(of) for of_map, of in games.items() if column in (of_map, ALL)) for column in columns}
    lines = [[title, *columns], ['games, minutes of life', *(f'{number[c]}, {minutes[c]:.0f}' for c in columns)]]
    lines += [[f'{name}, {ROWS[name][0]}', *(shown(values[column]) for column in columns)]
              for name, values in rows.items()]
    widths = [max(len(line[index]) for line in lines) for index in range(len(columns) + 1)]
    return '\n'.join('  '.join(cell.ljust(width) for cell, width in zip(line, widths)).rstrip() for line in lines)


def main(argv=None, log=print):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('games', nargs='+', help='folder of .bbplay or .bbsnap files, or one such file')
    parser.add_argument('--maps', required=True, help='folder with the .bsp and .nav of each map')
    parser.add_argument('--json', help='also write the numbers here')
    arguments = parser.parse_args(argv)
    known, written = {}, {}
    try:
        for path in arguments.games:
            games = read_games(path, Path(arguments.maps).expanduser(), known, log)
            if not games:
                raise ValueError(f'{path}: holds no games that can be counted')
            title = Path(path).expanduser().resolve().name
            log(table_text(title, games) + '\n')
            written[str(path)] = summary(games)
        if arguments.json:
            Path(arguments.json).write_text(json.dumps(written, indent=2) + '\n', encoding='utf-8')
    except (OSError, ValueError) as error:
        print(f'botbrain_doors: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
