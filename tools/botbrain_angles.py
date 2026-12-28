"""Count whether a player's view checks the places enemies are likely at, for botbrain_tells.py.

People who come round a corner have their crosshair where an enemy would stand. The threat map of a map
(<map>.bbthreat) names, for each navigation area and team, up to three places enemies are first seen at, and how
often. This follows a play record (.bbplay) through the map, finds when such a place comes into the open, and whether
the view goes by it. It needs the map's .bsp, .nav and .bbthreat, and weighs places by <map>.bbpresence, how often an
enemy is near at that time of the round, where there is one. Needs only numpy.

docs/bot-brain.md describes the measures and what they came to.
"""
import math
from pathlib import Path
import re
import struct
import zlib

import numpy as np

import botbrain_detect as detect
import botbrain_spectator as spectator

# Name, unit and what is counted: more rows for the scorecard.
TELLS = {
    'likely places checked': '% of the places enemies are likely at that come into the open, the likelier the more, '
                             'the view goes by within 15 deg from 0.5 s before to 1 s after, no enemy known',
    'likely place, off as it opens': 'median deg from the crosshair to such a place as it comes into the open',
    'backing into unchecked places': '% of the time moving, no enemy known, toward such a place in the open that '
                                     'lies over 90 deg from the view and was not looked at for 3 s',
}

# Every so many rows of a record count: 0.129 s.
STEP = 3
SECOND = round(1 / (STEP * detect.PLAY_SPACING))
# The view checks a place that it passes this near, in degrees, from so many steps before it opens to so many after.
CHECK_DEGREES = 15.0
BEFORE, AFTER = SECOND // 2, SECOND
# A place opens that was out of sight for this long. It has to stay in the open for so long to count.
HIDDEN, OPEN = SECOND, SECOND // 2
# No enemy may be known from the second before until so long after.
QUIET = 2 * SECOND
# How long a place stays checked.
CHECKED = 3 * SECOND
# Moving toward a place: within this many degrees of the way, faster than so many units a second.
TOWARD_DEGREES, BEHIND_DEGREES, MOVING = 60.0, 90.0, 100.0
# A place matters from this share of its area's first sights and so many of them a minute on, and from farther away
# than this: nearer ones are off to all sides within a step.
LEAST_SHARE, LEAST_RATE, LEAST_DISTANCE = 0.1, 0.5, 200.0
# Areas next to each other name nearly the same place: these are one, in units over the ground and up.
SAME_PLACE, SAME_HEIGHT = 160.0, 90.0
# Eyes above a player's origin, standing and crouched, and above the ground.
EYES, CROUCHED_EYES, EYES_OVER_GROUND = 17.0, 12.0, 53.0
# A life that begins farther than this from every spawn point has no known team.
SPAWN_REACH = 400.0
SHORTEST_LIFE = 5 * SECOND
# With fewer opened places, or less time moving in seconds, a recording says nothing.
LEAST_PLACES = 30
LEAST_SECONDS = 20.0

# Brush entities that block the way, and the view where drawn opaque, as SolidBrushClasses in src/botbrain/map/bsp.cpp.
OPAQUE = ('func_wall', 'func_wall_toggle', 'func_breakable', 'func_pushable', 'func_door', 'func_door_rotating',
          'func_conveyor')
SOLID_CONTENTS = -2
# The game takes no map with a deeper tree, and nothing in a map lies farther out along an axis.
MAX_DEPTH, MAX_COORDINATE = 1024, 32768.0
BSP_VERSION, LUMPS = 30, 15
ENTITIES, PLANES, NODES, LEAVES, MODELS = 0, 1, 5, 10, 14
NAV_MAGIC, NAV_VERSION = 0xFEEDFACE, 5
MAX_PLACE_NAME, MAX_APPROACHES = 256, 16
# An area lies under a point at most this far below it, as in src/botbrain/map/nav.cpp.
BENEATH = 120.0
# Areas are looked up for points this far apart.
AREA_GRID = 8.0
TABLE_HEADER = 64
PLACES = 3
PRESENCE_BINS, PRESENCE_SECONDS = 21, 5.0
TEAMS = 2


def turned(degrees):
    return (degrees + 180.0) % 360.0 - 180.0


def standing(rows):
    """Where the player is in each row."""
    return np.stack([rows[axis] for axis in 'xyz'], axis=1).astype(np.float64)


def whole_number(text):
    """The whole number a value begins with, as the game reads it, 0 without one."""
    found = re.match(r'\s*[+-]?\d+', text)
    return int(found.group()) if found else 0


def origin_of(keys):
    """Where an entity stands: at 0, 0, 0 if its origin is no place in the world, as in the game."""
    try:
        origin = np.array([float(value) for value in keys.get('origin', '').split()[:3]])
    except ValueError:
        return np.zeros(3)
    return origin if len(origin) == 3 and (np.abs(origin) <= MAX_COORDINATE).all() else np.zeros(3)


def entities_of(text):
    """The keys of each entity in a map's text. Of a repeated key the first counts."""
    entities, keys, end = [], None, 0
    for token in re.finditer(r'\s*(?:([{}])|"([^"]*)"\s*"([^"]*)")', text):
        brace, key, value = token.groups()
        if token.start() != end or (keys is None) != (brace == '{'):
            break
        end = token.end()
        if brace == '{':
            keys = {}
        elif brace == '}':
            entities.append(keys)
            keys = None
        else:
            keys.setdefault(key, value)
    if keys is not None or text[end:].strip():
        raise ValueError('malformed entities')
    return entities


def is_tree(children):
    """Whether every way down a tree of nodes, (nodes, 2), comes to a leaf within MAX_DEPTH of them."""
    height = np.zeros(len(children), np.int64)
    for _ in range(MAX_DEPTH + 1):
        higher = np.where(children >= 0, height[children], 0).max(axis=1) + 1
        if (higher == height).all():
            return True
        height = higher
    return False


class Sight:
    """The opaque parts of a .bsp file, as src/botbrain/map/bsp.h sees them: the world and brushes as they spawn; with
    glass also brushes that are seen through but not walked through. Refuses what the game refuses there."""

    def __init__(self, path, glass=False):
        data = Path(path).read_bytes()
        if len(data) < 4 + LUMPS * 8 or struct.unpack_from('<i', data)[0] != BSP_VERSION:
            raise ValueError(f'{path}: not a map')
        lumps = []
        for index in range(LUMPS):
            offset, size = struct.unpack_from('<2i', data, 4 + 8 * index)
            if offset < 0 or size < 0 or offset + size > len(data):
                raise ValueError(f'{path}: truncated')
            lumps.append(data[offset:offset + size])
        # As the engine has it: over all but the entities, and without the last step of zlib's.
        self.crc = 0
        for index, lump in enumerate(lumps):
            if index != ENTITIES:
                self.crc = zlib.crc32(lump, self.crc)
        self.crc ^= 0xFFFFFFFF

        def records(index, fields):
            kind = np.dtype(fields)
            if not lumps[index] or len(lumps[index]) % kind.itemsize:
                raise ValueError(f'{path}: damaged, lump {index} has the wrong size')
            return np.frombuffer(lumps[index], kind)

        planes = records(PLANES, [('normal', '<f4', 3), ('distance', '<f4'), ('type', '<i4')])
        self.normals = planes['normal'].astype(np.float64)
        self.distances = planes['distance'].astype(np.float64)
        nodes = records(NODES, [('plane', '<i4'), ('children', '<i2', 2), ('bounds', '<i2', 6), ('faces', '<u2', 2)])
        self.planes, self.children = nodes['plane'].astype(np.int64), nodes['children'].astype(np.int64)
        contents = records(LEAVES, [('contents', '<i4'), ('rest', 'u1', 24)])['contents']
        self.solid = contents == SOLID_CONTENTS
        models = records(MODELS, [('low', '<f4', 3), ('high', '<f4', 3), ('origin', '<f4', 3), ('heads', '<i4', 4),
                                  ('rest', '<i4', 3)])
        world = int(models['heads'][0][0])
        if (not np.isfinite(planes['normal']).all() or not np.isfinite(planes['distance']).all()
                or (self.planes < 0).any() or (self.planes >= len(planes)).any() or (contents >= 0).any()
                or (self.children >= len(nodes)).any() or (-1 - self.children >= len(contents)).any()
                or not 0 <= world < len(nodes) or not is_tree(self.children)):
            raise ValueError(f'{path}: damaged, its tree does not hold together')
        # The tree, how far it is moved, and its bounds, none for the world.
        self.brushes = [(world, np.zeros(3), None, None)]
        spawns = {'info_player_deathmatch': [], 'info_player_start': []}
        try:
            entities = entities_of(lumps[ENTITIES].split(b'\0', 1)[0].decode('latin-1'))
        except ValueError as problem:
            raise ValueError(f'{path}: {problem}') from None
        for keys in entities:
            name, origin = keys.get('classname'), origin_of(keys)
            if name in spawns:
                spawns[name].append(origin)
            model = re.fullmatch(r'\*(\d+)', keys.get('model', ''))
            model = int(model.group(1)) if model else 0
            opaque = glass or whole_number(keys.get('rendermode', '')) == 0
            if name in OPAQUE and 0 < model < len(models) and opaque:
                drawn = models[model]
                # One whose tree begins at the last node or past it is empty, as in the engine.
                if 0 <= drawn['heads'][0] < len(nodes) - 1:
                    self.brushes.append((int(drawn['heads'][0]), origin, drawn['low'] + origin,
                                         drawn['high'] + origin))
        # Of terrorists, then of counter-terrorists.
        self.spawns = [np.array(spawns[name]).reshape(-1, 3) for name in ('info_player_deathmatch',
                                                                          'info_player_start')]
        if not all(len(points) for points in self.spawns):
            raise ValueError(f'{path}: a team without spawn points')

    def _hits(self, head, starts, ends):
        """Whether each line passes a solid leaf of a tree. Lines go down it together and split at its planes."""
        hit = np.zeros(len(starts), bool)
        line, node = np.arange(len(starts)), np.full(len(starts), head, np.int64)
        begin, end = np.zeros(len(starts)), np.ones(len(starts))
        while len(line):
            in_leaf = node < 0
            hit[line[in_leaf][self.solid[-1 - node[in_leaf]]]] = True
            going = ~in_leaf & ~hit[line]
            line, node, begin, end = line[going], node[going], begin[going], end[going]
            plane = self.planes[node]
            normal, distance = self.normals[plane], self.distances[plane]
            first = np.einsum('ij,ij->i', normal, starts[line]) - distance
            last = np.einsum('ij,ij->i', normal, ends[line]) - distance
            here, there = first + (last - first) * begin, first + (last - first) * end
            side = (here < 0.0).astype(np.int64)
            split = np.flatnonzero((here < 0.0) != (there < 0.0))
            middle = np.clip(first[split] / (first[split] - last[split]), begin[split], end[split])
            node, beyond = self.children[node, side], self.children[node[split], 1 - side[split]]
            line, node = np.concatenate([line, line[split]]), np.concatenate([node, beyond])
            begin, stop = np.concatenate([begin, middle]), end[split]
            end[split] = middle
            end = np.concatenate([end, stop])
        return hit

    def clear(self, starts, ends):
        """Whether nothing opaque stands between the points of each pair."""
        clear = np.ones(len(starts), bool)
        for head, origin, low, high in self.brushes:
            lines = np.flatnonzero(clear)
            if low is not None:
                way = ends[lines] - starts[lines]
                way = np.where(np.abs(way) < 1e-9, 1e-9, way)
                sides = np.stack([(low - starts[lines]) / way, (high - starts[lines]) / way])
                enters, leaves = sides.min(axis=0).max(axis=1), sides.max(axis=0).min(axis=1)
                lines = lines[(enters <= leaves) & (leaves >= 0.0) & (enters <= 1.0)]
            clear[lines[self._hits(head, starts[lines] - origin, ends[lines] - origin)]] = False
        return clear


class Mesh:
    """The areas of a .nav file."""

    def __init__(self, path):
        data = Path(path).read_bytes()
        position = 0

        def take(kinds):
            nonlocal position
            values = struct.unpack_from('<' + kinds, data, position)
            position += struct.calcsize('<' + kinds)
            return values

        corners, ids, sound = [], set(), True
        try:
            magic, version = take('2I')
            if magic != NAV_MAGIC or version != NAV_VERSION:
                raise ValueError(f'{path}: not a navigation file of version {NAV_VERSION}')
            _, names = take('IH')
            for _ in range(names):
                (length,) = take('H')
                sound &= 0 < length <= MAX_PLACE_NAME
                position += length
            (count,) = take('I')
            for _ in range(count):
                number, _, *corner = take('IB8f')
                ids.add(number)
                corners.append(corner)
                for _ in range(4):
                    (links,) = take('I')
                    position += 4 * links
                (spots,) = take('B')
                for _ in range(spots):
                    sound &= all(map(math.isfinite, take('I3fB')[1:4]))
                (approaches,) = take('B')
                sound &= approaches <= MAX_APPROACHES
                position += 14 * approaches
                (encounters,) = take('I')
                for _ in range(encounters):
                    position += 10
                    (spots,) = take('B')
                    position += 5 * spots
                take('H')
        except struct.error:
            raise ValueError(f'{path}: truncated navigation file') from None
        if not sound or not corners or len(ids) != len(corners) or not np.isfinite(corners).all():
            raise ValueError(f'{path}: damaged navigation file')
        # The north-west and south-east corners with their heights, then the heights of the other two.
        corners = np.array(corners).reshape(-1, 8)
        self.low, self.high, self.others = corners[:, :3], corners[:, 3:6], corners[:, 6:]
        # The area of every point of the grid that was asked for: games on a map go over the same ones.
        self.known = {}

    def __len__(self):
        return len(self.low)

    def _ground(self, x, y, areas):
        """The height of areas under points beside or over them."""
        low, high, others = self.low[areas], self.high[areas], self.others[areas]
        size = np.maximum(high - low, 1e-6)
        east = np.clip((x - low[:, 0]) / size[:, 0], 0.0, 1.0)
        south = np.clip((y - low[:, 1]) / size[:, 1], 0.0, 1.0)
        north_side = low[:, 2] + east * (others[:, 0] - low[:, 2])
        south_side = others[:, 1] + east * (high[:, 2] - others[:, 1])
        return north_side + south * (south_side - north_side)

    def areas(self, points):
        """The area each point stands on, or the nearest one, as World::AreaFor, on a grid of AREA_GRID units."""
        points = np.clip(np.asarray(points, np.float64), -MAX_COORDINATE, MAX_COORDINATE)
        cells, which = np.unique(np.round(points / AREA_GRID).astype(np.int64), axis=0, return_inverse=True)
        names = list(map(tuple, cells.tolist()))
        new = [name for name in names if name not in self.known]
        at_once = 2000
        for start in range(0, len(new), at_once):
            some = new[start:start + at_once]
            self.known.update(zip(some, self._look_up(np.array(some) * AREA_GRID).tolist()))
        return np.array([self.known[name] for name in names], np.int64)[which.reshape(-1)]

    def _look_up(self, points):
        found = np.full(len(points), -1)
        x, y, z = points[:, :1], points[:, 1:2], points[:, 2:]
        over = (x >= self.low[:, 0]) & (x <= self.high[:, 0]) & (y >= self.low[:, 1]) & (y <= self.high[:, 1])
        point, area = np.nonzero(over)
        ground = self._ground(points[point, 0], points[point, 1], area)
        under = (ground <= points[point, 2]) & (ground >= points[point, 2] - BENEATH)
        point, area, ground = point[under], area[under], ground[under]
        # The highest of those under each point, of equal ones the first.
        order = np.lexsort((area, -ground, point))
        point, first = np.unique(point[order], return_index=True)
        found[point] = area[order][first]
        lost = found < 0
        if lost.any():
            x, y, z = x[lost], y[lost], z[lost]
            east = np.clip(x, self.low[:, 0], self.high[:, 0]) - x
            south = np.clip(y, self.low[:, 1], self.high[:, 1]) - y
            up = self._ground(x, y, slice(None)) - z
            found[lost] = (east * east + south * south + up * up).argmin(axis=1)
        return found


def read_table(path, magic, kind, crc, areas, slots, values):
    """The cells of a .bbthreat or .bbpresence file, (teams, areas, values)."""
    data = Path(path).read_bytes()
    if len(data) < TABLE_HEADER or data[:8] != magic:
        raise ValueError(f'{path}: not a {magic[2:].decode().lower()} file')
    version, made_for, count, columns = struct.unpack_from('<4I', data, 8)
    if version != 1 or columns != slots:
        raise ValueError(f'{path}: version {version} with {columns} columns is unknown')
    if made_for != crc:
        raise ValueError(f'{path}: made for another version of the map, {made_for:08x}, the .bsp is {crc:08x}')
    if count != areas:
        raise ValueError(f'{path}: made for {count} areas, the navigation file has {areas}')
    if len(data) != TABLE_HEADER + TEAMS * areas * values * np.dtype(kind).itemsize:
        raise ValueError(f'{path}: has the wrong size')
    return np.frombuffer(data, kind, -1, TABLE_HEADER).reshape(TEAMS, areas, values).astype(np.float64)


def any_near(flags, before, after):
    """Whether any of flags, (rows, columns), is set from so many rows before to so many after each."""
    count = np.concatenate([np.zeros((1, flags.shape[1]), np.int64), np.cumsum(flags, axis=0)])
    rows = np.arange(len(flags))
    return count[np.minimum(rows + after + 1, len(flags))] > count[np.maximum(rows - before, 0)]


def merged(points, weights):
    """Which of a few places each point belongs to, -1 for those without weight, and the places, the weightiest first
    in each neighbourhood."""
    index, places = np.full(len(points), -1), []
    for start in np.argsort(-weights, kind='stable'):
        if weights[start] <= 0.0 or index[start] >= 0:
            continue
        way = points - points[start]
        same = ((index < 0) & (weights > 0.0) & (np.hypot(way[:, 0], way[:, 1]) < SAME_PLACE)
                & (np.abs(way[:, 2]) < SAME_HEIGHT))
        index[same] = len(places)
        places.append(points[start])
    return index, np.array(places).reshape(-1, 3)


class Map:
    """Where enemies are first seen from each area of a map, and what of it a player has in the open."""

    def __init__(self, folder, name, presence=None):
        self.sight = Sight(folder / f'{name}.bsp')
        self.mesh = Mesh(folder / f'{name}.nav')
        areas = len(self.mesh)
        file = folder / f'{name}.bbthreat'
        threats = read_table(file, b'BBTHREAT', '<f4', self.sight.crc, areas, PLACES, 1 + 4 * PLACES)
        cells = threats[:, :, 1:].reshape(TEAMS, areas, PLACES, 4)
        if not np.isfinite(threats).all() or (threats[:, :, 0] < 0.0).any() or (cells[..., 0] < 0.0).any() or (
                cells[..., 0] > 1.0).any():
            raise ValueError(f'{file}: damaged, holds values that cannot be')
        shares = np.where(cells[..., 0] >= LEAST_SHARE, cells[..., 0], 0.0)
        # First sights a minute at each place.
        self.weights = threats[:, :, :1] * shares
        self.weights[self.weights < LEAST_RATE] = 0.0
        self.index, self.places, self.presence = [], [], []
        file = (presence or folder) / f'{name}.bbpresence'
        self.timed = file.exists()
        if self.timed:
            table = read_table(file, b'BBPRESEN', 'u1', self.sight.crc, areas, PRESENCE_BINS, PRESENCE_BINS)
        for team in range(TEAMS):
            index, places = merged(cells[team, :, :, 1:].reshape(-1, 3), self.weights[team].reshape(-1))
            self.index.append(index.reshape(areas, PLACES))
            self.places.append(places)
            if self.timed and len(places):
                self.presence.append(table[team, self.mesh.areas(places - (0.0, 0.0, EYES_OVER_GROUND))] / 255.0)
            else:
                self.presence.append(np.ones((len(places), PRESENCE_BINS)))

    def team(self, row):
        """0 for a life that begins at the terrorists' spawn, 1 at the others', None elsewhere."""
        start = np.array([row['x'], row['y'], row['z']], np.float64)
        ways = [np.linalg.norm(points - start, axis=1).min() for points in self.sight.spawns]
        return int(np.argmin(ways)) if min(ways) <= SPAWN_REACH else None

    def _life(self, run, team):
        """What a life has to do with places: None without any, else its rows, its view, how much each place weighs in
        each, (rows, places), the ways to them, and the lines of sight to look along, (row, place), from and to."""
        rows = run[::STEP]
        count = len(rows)
        yaw, pitch = spectator.play_yaw(run)[::STEP], rows['pitch'].astype(np.float64)
        origin = standing(rows)
        eyes = origin.copy()
        eyes[:, 2] += np.where(rows['ducking'] > 0.5, CROUCHED_EYES, EYES)
        area = self.mesh.areas(origin)
        near, weights = self.index[team][area], self.weights[team][area]
        named = np.unique(near[near >= 0])
        if not len(named):
            return None

        # How often enemies are first seen at each place from here. What an area names holds half a second around it,
        # as one walks over the corners of others.
        weight = np.zeros((count + 2 * BEFORE, len(named)))
        for slot in range(PLACES):
            row = np.flatnonzero(near[:, slot] >= 0)
            np.maximum.at(weight, (row + BEFORE, np.searchsorted(named, near[row, slot])), weights[row, slot])
        weight = np.lib.stride_tricks.sliding_window_view(weight, 2 * BEFORE + 1, axis=0).max(axis=-1)
        places = self.places[team][named]
        way = places[None] - eyes[:, None]
        weight = np.where(np.linalg.norm(way, axis=-1) > LEAST_DISTANCE, weight, 0.0)
        # Whether it is in sight matters only so long before and after it weighs something.
        lines = np.nonzero(any_near(weight > 0.0, OPEN, HIDDEN))
        likely = self.presence[team][named]
        return rows, yaw, pitch, weight, likely, way, lines, eyes[lines[0]], places[lines[1]]

    def _outcome(self, life, clear):
        """The places opened in a life, (weight, whether checked, degrees off), and its steps moving and backing. clear
        tells of each of its lines of sight whether nothing is in the way."""
        rows, yaw, pitch, weight, likely, way, lines, _, _ = life
        count = len(rows)
        over_ground = np.hypot(way[..., 0], way[..., 1])
        in_sight = np.zeros(weight.shape, bool)
        in_sight[lines] = clear
        in_open = in_sight & (weight > 0.0)

        direction = np.degrees(np.arctan2(way[..., 1], way[..., 0]))
        aside = turned(direction - yaw[:, None])
        off = np.hypot(aside, -np.degrees(np.arctan2(way[..., 2], over_ground)) - pitch[:, None])
        known = (rows['enemyDistance'] > 0.0)[:, None]
        # The clock starts as he leaves the spawn: a record has no rows before.
        clock = rows['time'].astype(np.float64) - float(rows['time'][0])
        hour = np.minimum(clock / PRESENCE_SECONDS, PRESENCE_BINS - 1).astype(np.int64)
        likely = weight * likely[:, hour].T

        opens = in_open[HIDDEN:] & ~any_near(in_sight, HIDDEN, -1)[HIDDEN:]
        quiet = ~any_near(known, SECOND, QUIET)[HIDDEN:]
        opened = []
        for step, place in zip(*np.nonzero(opens & quiet)):
            step += HIDDEN
            if step + QUIET < count and in_sight[step:step + OPEN, place].all():
                checked = (off[step - BEFORE:step + AFTER + 1, place] < CHECK_DEGREES).any()
                opened.append((likely[step, place], checked, off[step, place]))

        speed = rows['speed'].astype(np.float64)
        moving = ~known[:, 0] & (speed > MOVING) & (rows['onGround'] > 0.5)
        moving[:SECOND] = False
        heading = yaw + np.degrees(np.arctan2(rows['velLeft'].astype(np.float64), rows['velForward']))
        checked = any_near(in_open & (off < CHECK_DEGREES), CHECKED, 0)
        backing = (in_open & ~checked & (np.abs(turned(direction - heading[:, None])) < TOWARD_DEGREES)
                   & (np.abs(aside) > BEHIND_DEGREES)).any(axis=1)
        return np.array(opened, np.float64).reshape(-1, 3), int(moving.sum()), int((moving & backing).sum())

    def count(self, rows):
        """What each of TELLS came to in one recording, None where it had too little of the situation."""
        runs = [run for run in detect.runs(detect.after_start(rows)) if len(run) >= SHORTEST_LIFE * STEP]
        runs = [(run, team) for run, team in ((run, self.team(run[0])) for run in runs) if team is not None]
        # Thousands of points or lines of sight at once take little longer than a few, so all lives go together.
        if runs:
            self.mesh.areas(np.concatenate([standing(run[::STEP]) for run, _ in runs]))
        lives = [life for life in (self._life(run, team) for run, team in runs) if life is not None]
        starts, stops = (np.concatenate([life[part] for life in lives] or [np.zeros((0, 3))]) for part in (-2, -1))
        clear = self.sight.clear(starts, stops)
        opened, moving, backing, first = [np.zeros((0, 3))], 0, 0, 0
        for life in lives:
            last = first + len(life[-1])
            places, steps, back = self._outcome(life, clear[first:last])
            first = last
            opened.append(places)
            moving += steps
            backing += back
        opened = np.concatenate(opened)
        weight, checked, off = opened.T
        enough = len(opened) >= LEAST_PLACES
        return dict(zip(TELLS, (
            float(100.0 * (weight * checked).sum() / weight.sum()) if enough and weight.sum() > 0.0 else None,
            float(np.median(off)) if enough else None,
            100.0 * backing / moving if moving * STEP * detect.PLAY_SPACING >= LEAST_SECONDS else None)))


def read_map(folder, name, presence=None):
    """The Map of a folder with its .bsp, .nav and .bbthreat, None if one is missing."""
    folder = Path(folder)
    if not all((folder / (name + ending)).exists() for ending in ('.bsp', '.nav', '.bbthreat')):
        return None
    return Map(folder, name, None if presence is None else Path(presence))
