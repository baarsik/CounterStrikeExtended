#!/usr/bin/env python3
"""Write what recordings say of a map's places, where people look and where enemies come into sight, as the
.bbplaces file that src/botbrain/places.cpp reads. docs/bot-brain.md describes the file and what bots make of it.

The trainers keep the tables of all their maps in one file of 32-bit floats, without the maps' checksums. So the
folder must hold the very .bsp files that the tables were made with:

    python3 tools/botbrain_places.py places.bin --maps maps/ --output maps/
"""
import argparse
from collections import namedtuple
from pathlib import Path
import struct
import sys

import botbrain_angles as angles
import botbrain_train as bt

np = bt.np
MAGIC, TABLES_VERSION, FILE_VERSION, HEADER_BYTES = b'BBPLACES', 1, 2, 64
CELL, TALL, BINS, GAITS, TEAMS = 100, 90, 36, 9, 2
# From a player's origin to the top of its head, standing: cells go by that height.
HEAD_ABOVE = 36
# How many cells a grid may reach past the map's box on each side.
SPARE_CELLS = 2
# The looks of each gait, then the sights.
ROWS = GAITS + 1
MAX_GRID, MAX_CELLS = 1024, 1 << 20
SECTOR_EDGES = -180, -120, -80, -50, -30, -15, -5, 5, 15, 30, 50, 80, 120, 180
SECTORS = len(SECTOR_EDGES) - 1
PLACE_INPUTS = 1 + 2 * SECTORS + 3
BY_TABLE, BY_SHAPE = 1.0, 0.5
SHAPE_INPUTS, DIRECTIONS, MAX_SHAPE_WIDTH = 20, 16, 64
# Features by their number, as in src/botbrain/features.h.
FORWARD, LEFT, SPEED, TERRORIST, YAW_SINE, YAW_COSINE, MAP_PLACE = 0, 1, 3, 10, 46, 47, 50
EYE_RAYS, WAIST_RAYS, ROUTE_KNOWN, ROUTE_DISTANCE, ROUTE_WAY, GOAL_WAY = 73, 89, 149, 150, 151, 154

# center and half are the map's box, low and size the grid's first cell and its steps each way, cells where in it each
# cell lies (x first, then y and z) and shares its rows, (cells, teams, ROWS, BINS), each row adding up to 1.
Table = namedtuple('Table', 'center half low size cells shares')


def map_box(path):
    """The middle and the half size of a map's world, as the features have them."""
    data = Path(path).read_bytes()
    offset, _ = struct.unpack_from('<2i', data, 4 + 8 * angles.MODELS)
    low, high = np.frombuffer(data, '<f4', 6, offset).reshape(2, 3)
    return (low + high) * np.float32(0.5), (high - low) * np.float32(0.5)


def reaches_outside(center, half, low, size):
    """Whether the grid reaches farther past the map's box than any of its players can."""
    units, raised = np.array([CELL, CELL, TALL]), np.array([0, 0, HEAD_ABOVE])
    below, above = center - half + raised - SPARE_CELLS * units, center + half + raised + SPARE_CELLS * units
    return bool((low * units < below).any() or ((low + size) * units > above).any())


def read_tables(path):
    """The Table of each map in the trainers' file, by its name."""
    data = Path(path).read_bytes()
    if len(data) < 16 or data[:8] != MAGIC:
        raise ValueError(f'{path}: not a file of tables')
    version, count = struct.unpack_from('<2i', data, 8)
    if version != TABLES_VERSION or count <= 0:
        raise ValueError(f'{path}: version {version} with {count} maps is unknown')
    tables, offset = {}, 16
    for _ in range(count):
        if len(data) < offset + 84:
            raise ValueError(f'{path}: truncated')
        name = data[offset:offset + 32].split(b'\0')[0].decode('ascii', 'replace')
        # It names a file.
        if not name or not all(letter.isalnum() or letter in '_-' for letter in name) or name in tables:
            raise ValueError(f'{path}: {name!r} is no name of a map, or comes twice')
        box = np.frombuffer(data, '<f4', 6, offset + 32).reshape(2, 3)
        low, size = np.frombuffer(data, '<i4', 6, offset + 56).reshape(2, 3).astype(np.int64)
        cells = struct.unpack_from('<i', data, offset + 80)[0]
        offset += 84
        if (np.abs(low) > MAX_GRID).any() or (size <= 0).any() or (size > MAX_GRID).any() or not 0 < cells <= MAX_CELLS:
            raise ValueError(f'{path}: {name} has a grid that is too large')
        if reaches_outside(*box, low, size):
            raise ValueError(f'{path}: {name} has a grid that reaches far outside the map')
        steps, looks, sights = int(size.prod()), cells * TEAMS * GAITS * BINS, cells * TEAMS * BINS
        if len(data) - offset < 4 * (steps + looks + sights):
            raise ValueError(f'{path}: truncated')
        grid = np.frombuffer(data, '<i4', steps, offset)
        looks = np.frombuffer(data, '<f4', looks, offset + 4 * steps).reshape(cells, TEAMS, GAITS, BINS)
        sights = np.frombuffer(data, '<f4', sights, offset + 4 * steps + looks.nbytes).reshape(cells, TEAMS, 1, BINS)
        offset += 4 * steps + looks.nbytes + sights.nbytes
        used = np.flatnonzero(grid >= 0)
        if not np.array_equal(np.sort(grid[used]), np.arange(cells)):
            raise ValueError(f'{path}: {name} does not have each of its cells once in its grid')
        shares = np.concatenate([looks, sights], 2)[grid[used]].astype(np.float64)
        total = shares.sum(-1, keepdims=True)
        if not np.isfinite(box).all() or not np.isfinite(shares).all() or (shares < 0).any() or (total <= 0).any():
            raise ValueError(f'{path}: {name} holds values that are no shares')
        tables[name] = Table(box[0], box[1], low, size, used, shares / total)
    if offset != len(data):
        raise ValueError(f'{path}: has the wrong size')
    return tables


def to_bytes(shares):
    """The root of each share, 255 for its row's largest: coarser steps for shares that weigh less."""
    return np.rint(255 * np.sqrt(shares / shares.max(-1, keepdims=True))).astype(np.uint8)


def from_bytes(values):
    squares = values.astype(np.int64) ** 2
    return (squares.astype(np.float32) / squares.sum(-1, keepdims=True).astype(np.float32)).astype(np.float64)


def serialize(table, crc):
    header = bytearray(HEADER_BYTES)
    header[:8] = MAGIC
    struct.pack_into('<7I3i3I', header, 8, FILE_VERSION, crc, len(table.cells), TEAMS * ROWS, BINS, CELL, TALL,
                     *map(int, table.low), *map(int, table.size))
    return bytes(header) + table.cells.astype('<u4').tobytes() + to_bytes(table.shares).tobytes()


def read_places(path, crc, box):
    """The Table of a .bbplaces file, for a map of this checksum and box."""
    data = Path(path).read_bytes()
    if len(data) < HEADER_BYTES or data[:8] != MAGIC:
        raise ValueError(f'{path}: not a file of places')
    version, made_for, count, *layout = struct.unpack_from('<7I', data, 8)
    if version != FILE_VERSION or layout != [TEAMS * ROWS, BINS, CELL, TALL] or any(data[60:HEADER_BYTES]):
        raise ValueError(f'{path}: version {version} is unknown')
    if made_for != crc:
        raise ValueError(f'{path}: made for another version of the map, {made_for:08x}, the .bsp is {crc:08x}')
    low, size = np.array(struct.unpack_from('<3i', data, 36)), np.array(struct.unpack_from('<3I', data, 48), np.int64)
    if (np.abs(low) > MAX_GRID).any() or (size < 1).any() or (size > MAX_GRID).any():
        raise ValueError(f'{path}: its grid is too large')
    if reaches_outside(*box, low, size):
        raise ValueError(f'{path}: its grid reaches far outside the map')
    if count == 0 or len(data) != HEADER_BYTES + count * (4 + TEAMS * ROWS * BINS):
        raise ValueError(f'{path}: has the wrong size')
    cells = np.frombuffer(data, '<u4', count, HEADER_BYTES).astype(np.int64)
    values = np.frombuffer(data, np.uint8, -1, HEADER_BYTES + 4 * count).reshape(count, TEAMS, ROWS, BINS)
    if (np.diff(cells) <= 0).any() or cells[-1] >= size.prod() or not values.any(-1).all():
        raise ValueError(f'{path}: its cells are not in order, or one is empty')
    return Table(*box, low, size, cells, from_bytes(values))


def between(shares, first, start, end):
    """The share of each row's circle between two directions in degrees, the first bin beginning at first."""
    count = shares.shape[1]
    before = np.concatenate([np.zeros((len(shares), 1)), np.cumsum(shares, 1)], 1)
    rows = np.arange(len(shares))

    def up_to(degrees):
        place = degrees * count / 360.0 - first
        whole = np.floor(place).astype(np.int64)
        rounds, inside = np.divmod(whole, count)
        return before[rows, inside] + (place - whole) * shares[rows, inside] + rounds * before[:, count]

    return up_to(end) - up_to(start)


def put_circle(out, kind, shares, first, crosshair):
    for sector, (start, end) in enumerate(zip(SECTOR_EDGES, SECTOR_EDGES[1:])):
        share = between(shares, first, crosshair + start, crosshair + end)
        out[:, 1 + kind * SECTORS + sector] = np.log(share / ((end - start) / 360) + 0.1) / 2
    out[:, 1 + 2 * SECTORS + kind] = 2 * between(shares, first, crosshair - 30.0, crosshair + 30.0)


def level(shares, here, width):
    return 2 * (np.clip((here[:, None] - shares) / width + 0.5, 0, 1) * shares).sum(1)


def by_table(table, features):
    """The numbers of rows of features on a table's map; all 0 where nobody of the recordings was."""
    values = np.asarray(features, np.float64)
    place = values[:, MAP_PLACE:MAP_PLACE + 3] * table.half + table.center
    yaw = np.degrees(np.arctan2(values[:, YAW_SINE], values[:, YAW_COSINE]))
    forward, left = values[:, FORWARD], values[:, LEFT]
    running = np.clip((np.hypot(forward, left) * 250 - 40) / 60, 0, 1)[:, None]
    way = (np.degrees(np.arctan2(left, forward)) + yaw) / 45
    first = np.floor(way).astype(np.int64)
    part = (way - first)[:, None]
    team, rows = (values[:, TERRORIST] < 0.5).astype(np.int64), np.arange(len(values))
    across = place[:, :2] / CELL - 0.5
    corner = np.floor(across)
    part_of = across - corner
    height = np.floor((place[:, 2] + HEAD_ABOVE) / TALL) - table.low[2]
    looks, sights, weights = np.zeros((len(rows), BINS)), np.zeros((len(rows), BINS)), np.zeros(len(rows))
    for east in range(2):
        for north in range(2):
            x, y = corner[:, 0] + east - table.low[0], corner[:, 1] + north - table.low[1]
            inside = ((x >= 0) & (y >= 0) & (height >= 0) & (x < table.size[0]) & (y < table.size[1])
                      & (height < table.size[2]))
            index = np.where(inside, (height * table.size[1] + y) * table.size[0] + x, -1).astype(np.int64)
            cell = np.minimum(np.searchsorted(table.cells, index), len(table.cells) - 1)
            weight = (np.abs(1 - east - part_of[:, 0]) * np.abs(1 - north - part_of[:, 1])
                      * (inside & (table.cells[cell] == index)))
            found = table.shares[cell, team]
            run = (1 - part) * found[rows, 1 + first % 8] + part * found[rows, 1 + (first + 1) % 8]
            looks += weight[:, None] * ((1 - running) * found[:, 0] + running * run)
            sights += weight[:, None] * found[:, GAITS]
            weights += weight
    known = weights > 0.05
    out = np.zeros((len(rows), PLACE_INPUTS))
    out[:, 0] = BY_TABLE
    divided = np.where(known, weights, 1)[:, None]
    looks, sights = looks / divided, sights / divided
    put_circle(out, 0, looks, 0.0, yaw)
    put_circle(out, 1, sights, 0.0, yaw)
    middle = yaw * BINS / 360 - 0.5
    below = np.floor(middle).astype(np.int64)
    here = looks[rows, below % BINS] * (1 - middle + below) + looks[rows, (below + 1) % BINS] * (middle - below)
    out[:, -1] = level(looks, here, 0.004)
    out[~known] = 0
    return out.astype(np.float32)


def read_shape(path):
    """The two small networks that stand in for a table, as the trainers keep them: weights by input row, bias."""
    data = Path(path).read_bytes()
    known, width = struct.unpack_from('<2i', data) if len(data) >= 8 else (0, 0)
    sizes = known * width, width, width * width, width, width
    if known != SHAPE_INPUTS or not 0 < width <= MAX_SHAPE_WIDTH or len(data) != 8 + 2 * 4 * sum(sizes):
        raise ValueError(f'{path}: not the networks of a place\'s shape')
    values = np.frombuffer(data, '<f4', -1, 8)
    if not np.isfinite(values).all():
        raise ValueError(f'{path}: holds values that are not finite')
    networks = []
    for part in values.reshape(2, -1):
        first, first_bias, second, second_bias, last = np.split(part, np.cumsum(sizes)[:-1])
        networks.append([(first.reshape(known, width).T, first_bias), (second.reshape(width, width).T, second_bias),
                         (last[None], np.zeros(1, np.float32))])
    return networks


def by_shape(networks, features):
    """The numbers of rows of features on a map without a table."""
    values = np.asarray(features, np.float32)
    eye = np.log1p(20 * np.clip(values[:, EYE_RAYS:EYE_RAYS + DIRECTIONS], 0, 2))
    waist = np.log1p(20 * np.clip(values[:, WAIST_RAYS:WAIST_RAYS + DIRECTIONS], 0, 2))
    running = np.clip((values[:, SPEED] * 250 - 40) / 60, 0, 1)

    def points(way):
        return np.hypot(values[:, way], values[:, way + 1]) > 0.05

    routed = ((values[:, ROUTE_KNOWN] > 0.5) & points(ROUTE_WAY)).astype(np.float32)
    lead = np.log1p(20 * np.clip(values[:, ROUTE_DISTANCE], 0, 1))
    turned = np.arange(DIRECTIONS, dtype=np.float32) * np.float32(np.pi / 8)
    seen = [np.roll(eye, -step, 1) for step in range(-2, 3)]
    seen += [waist, eye - eye.max(1, keepdims=True), eye - eye.mean(1, keepdims=True)]
    for way, counts in ((FORWARD, running), (ROUTE_WAY, routed), (GOAL_WAY, points(GOAL_WAY))):
        off = turned - np.arctan2(values[:, way + 1], values[:, way])[:, None]
        seen += [np.cos(times * off) * counts[:, None] for times in (1, 2, 4)]
    seen += [np.repeat(value[:, None], DIRECTIONS, 1) for value in (running, routed, lead)]
    seen = np.stack(seen, 2).astype(np.float32)
    out = np.zeros((len(values), PLACE_INPUTS))
    out[:, 0] = BY_SHAPE
    for kind, layers in enumerate(networks):
        now = seen
        for index, (weights, bias) in enumerate(layers):
            now = now @ weights.T + bias
            now = np.maximum(now, 0) if index + 1 < len(layers) else now
        scores = now[:, :, 0].astype(np.float64)
        shares = np.exp(scores - scores.max(1, keepdims=True))
        shares /= shares.sum(1, keepdims=True)
        put_circle(out, kind, shares, -0.5, np.zeros(len(values)))
        if kind == 0:
            out[:, -1] = level(shares, shares[:, 0], 0.009)
    return out.astype(np.float32)


def write(path, data):
    """Written beside the target and renamed, so a crash never leaves half a file."""
    partial = path.with_name(path.name + '.partial')
    partial.write_bytes(data)
    partial.replace(path)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('tables', help='the trainers\' file of the tables of their maps')
    parser.add_argument('--maps', type=Path, required=True, help='folder with the .bsp files they were made with')
    parser.add_argument('--output', type=Path, required=True, help='folder for a .bbplaces file for each map')
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    try:
        files = {}
        for name, table in read_tables(args.tables).items():
            bsp = args.maps / f'{name}.bsp'
            sight = angles.Sight(bsp)
            center, half = map_box(bsp)
            # The features tell a place as its share of the box.
            if not np.allclose(center, table.center, atol=0.01) or not np.allclose(half, table.half, atol=0.01):
                raise ValueError(f'{bsp}: not the version of the map that the table was made with')
            files[name] = serialize(table, sight.crc), sight.crc, len(table.cells)
        for name, (data, crc, cells) in files.items():
            write(args.output / f'{name}.bbplaces', data)
            print(f'{name} {crc:08x}: {cells} cells, {len(data)} bytes')
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
