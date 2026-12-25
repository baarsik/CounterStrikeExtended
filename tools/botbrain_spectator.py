#!/usr/bin/env python3
"""Bring bots' play records and spectators' recordings to one form: what a spectator sees.

HLTV holds where each player was, how it looked and whether it crouched, some
19 times a second; a play record (.bbplay) holds far more. To compare bots with
the players of a public server, both become rows of one kind, 0.05 s apart, made
from places and angles alone: speeds, turn rates, pitch and crouching. They go
through the detector of botbrain_detect.py like play records.

    python3 tools/botbrain_spectator.py game.bbplay game.bbsnap

compares one game recorded both ways at once: how well the detector tells the
two apart, which should be no more than by chance, 0.5, and how far the rows of
the same player at the same time differ. Needs only numpy.
"""
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_detect as detect  # noqa: E402

np = detect.np

# Mirrored from src/botbrain/demo/snapshot_file.h and include/botbrain/botbrain.h.
SNAPSHOT_MAGIC = b'BBSNAP\0\0'
SNAPSHOT_VERSION = 4
SNAPSHOT_HEADER_BYTES = 132
SNAPSHOT_MAP_NAME = slice(16, 80)
SNAPSHOT_FLAGS_OFFSET = 124
FROM_SPECTATOR = 1 << 0
# The time, the client frame and the number of players, which begin a frame.
FRAME_START = struct.Struct('<fII')
FRAME_BYTES = 100
PLAYER_FIELDS = [('entity', '<i4'), ('team', '<i4'), ('flags', '<u4'), ('origin', '<f4', 3), ('velocity', '<f4', 3),
                 ('view', '<f4', 3), ('punch', '<f4', 3), ('health', '<f4'), ('armor', '<f4'), ('weapon', '<i4'),
                 ('clip', '<i4')]
ALIVE = 1 << 0
DUCKING = 1 << 2
TEAMS = (1, 2)

# Seconds from one row to the next.
SPACING = 0.05
# A row's speeds and turn rates are what changed in so many seconds around it.
# People's commands reach the server early or late, so that in HLTV a steady run
# looks uneven from frame to frame; bots' commands run with the server's frames.
# Over one row that alone told recordings of the same play apart with 0.83, over
# this with 0.47.
SPAN = 0.2
# A step this long, in units, is a new round or life and no movement.
MAX_STEP = 70.0
# A life has rows once the player has gone MOVING_DISTANCE units at one go,
# faster than MOVING_SPEED, as in src/botbrain/play_record.cpp: a play record
# leaves out how bots wait for the round.
MOVING_SPEED = 10.0
MOVING_DISTANCE = 16.0
# Seconds for which a direction of movement helps to tell a play record's yaw.
YAW_MEMORY = 0.5

MOVEMENT = ['velForward', 'velLeft', 'velUp', 'speed', 'ducking']
TURNING = ['yawRate', 'pitchRate', 'pitch']
COLUMNS = ['time', 'entity', 'episode', *MOVEMENT, *TURNING]
# What each score is told, as detect.GROUPS.
GROUPS = {'movement': MOVEMENT, 'turning': TURNING, 'everything': MOVEMENT + TURNING}


def empty_rows(count=0):
    return np.zeros(count, [(name, '<f4') for name in COLUMNS])


def lives(times, positions):
    """The places in times of each stretch without a gap or a step that nobody can walk."""
    elapsed = np.diff(times)
    steps = np.linalg.norm(np.diff(positions, axis=0), axis=1)
    breaks = (elapsed <= 0.0) | (elapsed > detect.MAX_GAP) | (steps > MAX_STEP)
    return np.split(np.arange(len(times)), np.flatnonzero(breaks) + 1)


def spectator_rows(times, positions, yaw, pitch, ducking):
    """The rows of one life (see lives), at whole multiples of SPACING, with entity and episode left 0.

    positions holds x, y and z of each time, angles are in degrees and yaw may jump by full turns. Between the
    samples everything runs straight. The first and the last half SPAN have no rows.
    """
    half = SPAN / 2.0
    begin = int(np.ceil((times[0] + half) / SPACING))
    end = int(np.floor((times[-1] - half) / SPACING))
    if end < begin:
        return empty_rows()
    at = np.arange(begin, end + 1) * SPACING
    yaw = np.unwrap(np.asarray(yaw, np.float64), period=360.0)

    def change(values):
        return (np.interp(at + half, times, values) - np.interp(at - half, times, values)) / SPAN

    rows = empty_rows(len(at))
    east, north, up = (change(axis) for axis in np.asarray(positions, np.float64).T)
    view = np.radians(np.interp(at, times, yaw))
    rows['time'] = at
    rows['velForward'] = east * np.cos(view) + north * np.sin(view)
    rows['velLeft'] = north * np.cos(view) - east * np.sin(view)
    rows['velUp'] = up
    rows['speed'] = np.hypot(east, north)
    rows['ducking'] = np.interp(at, times, np.asarray(ducking, np.float64)) >= 0.5
    rows['yawRate'] = change(yaw)
    rows['pitchRate'] = change(pitch)
    rows['pitch'] = np.interp(at, times, pitch)
    return rows


def joined(parts):
    """The (entity, rows) of each life as one array; every life is an episode of its own."""
    kept = []
    for episode, (entity, rows) in enumerate(parts):
        rows['entity'], rows['episode'] = entity, episode
        kept.append(rows)
    return np.concatenate(kept) if kept else empty_rows()


def play_yaw(run):
    """The yaw at each row of one of detect.runs(), in degrees.

    A play record holds no yaw but its rates, and the velocity along and across the view. The rates tell how it
    turned; the angle between that velocity and the way to the next row tells from where. The rates are by the
    client's clock and the times by the server's, so that their sum strays: only ways nearby count.
    """
    elapsed = np.diff(run['time'].astype(np.float64))
    turned = np.radians(np.concatenate([[0.0], np.cumsum(run['yawRate'][:-1] * elapsed)]))
    # Places and directions as complex numbers.
    ways = np.diff(run['x'].astype(np.float64) + 1j * run['y'].astype(np.float64))
    velocities = (run['velForward'].astype(np.float64) + 1j * run['velLeft'].astype(np.float64)) * np.exp(1j * turned)
    turns = ways * np.conj(velocities[1:] + velocities[:-1])
    # Longer ways tell the direction better, and one on which the velocity itself turned tells little.
    sizes = np.abs(velocities)
    steady = np.maximum((velocities[1:] * np.conj(velocities[:-1])).real / (sizes[1:] * sizes[:-1] + 1e-9), 0.0)
    turns *= steady ** 2 / (np.sqrt(np.abs(turns)) + 1e-9)
    fades = np.exp(-elapsed / YAW_MEMORY)
    before = np.zeros(len(run), np.complex128)
    after = np.zeros(len(run), np.complex128)
    for index in range(len(turns)):
        before[index + 1] = (before[index] + turns[index]) * fades[index]
    for index in range(len(turns) - 1, -1, -1):
        after[index] = (after[index + 1] + turns[index]) * fades[index]
    return np.degrees(turned + np.unwrap(np.angle(before + after)))


def from_play(path):
    """The map and what a spectator would have seen of a .bbplay file."""
    map_name, rows = detect.read_play(path)
    parts = []
    for run in detect.runs(rows) if len(rows) else ():
        yaw = play_yaw(run)
        times = run['time'].astype(np.float64)
        positions = np.stack([run[axis].astype(np.float64) for axis in 'xyz'], 1)
        for life in lives(times, positions):
            parts.append((run['entity'][0], spectator_rows(times[life], positions[life], yaw[life],
                                                           run['pitch'][life], run['ducking'][life])))
    return map_name, joined(parts)


def read_snapshot(path):
    """The map, in lower case, the time of each player seen and the players of a spectator's .bbsnap file."""
    data = Path(path).read_bytes()
    if len(data) < SNAPSHOT_HEADER_BYTES or data[:len(SNAPSHOT_MAGIC)] != SNAPSHOT_MAGIC:
        raise ValueError(f'{path}: not a snapshot file')
    version, header_bytes = struct.unpack_from('<2I', data, len(SNAPSHOT_MAGIC))
    for field, value, known in (('version', version, SNAPSHOT_VERSION),
                                ('header bytes', header_bytes, SNAPSHOT_HEADER_BYTES)):
        if value != known:
            raise ValueError(f'{path}: a snapshot file with {field} {value}, this tool reads {known}')
    if not struct.unpack_from('<I', data, SNAPSHOT_FLAGS_OFFSET)[0] & FROM_SPECTATOR:
        raise ValueError(f'{path}: recorded by a player, not by HLTV or a spectator')
    player = np.dtype(PLAYER_FIELDS)
    times, players = [], [np.zeros(0, player)]
    position = SNAPSHOT_HEADER_BYTES
    while position < len(data):
        if position + FRAME_BYTES > len(data):
            raise ValueError(f'{path}: cut off')
        time, _, count = FRAME_START.unpack_from(data, position)
        position += FRAME_BYTES
        if position + count * player.itemsize > len(data):
            raise ValueError(f'{path}: cut off')
        players.append(np.frombuffer(data, player, count, position))
        times.append(np.full(count, time))
        position += count * player.itemsize
    times = np.concatenate(times) if times else np.zeros(0)
    players = np.concatenate(players)
    if not (np.isfinite(times).all() and np.isfinite(players['origin']).all() and np.isfinite(players['view']).all()):
        raise ValueError(f'{path}: damaged, holds values that are no numbers')
    return data[SNAPSHOT_MAP_NAME].split(b'\0', 1)[0].decode('utf-8', 'replace').lower(), times, players


def under_way(times, positions):
    """The sample of a life at which the player has gone MOVING_DISTANCE at one go; len(times) if it never does."""
    steps = np.hypot(*np.diff(positions[:, :2], axis=0).T)
    way = 0.0
    for index, (step, elapsed) in enumerate(zip(steps, np.diff(times)), 1):
        way = way + step if step > MOVING_SPEED * elapsed else 0.0
        if way >= MOVING_DISTANCE:
            return index
    return len(times)


def from_snapshot(path):
    """The map and the rows of every living player of a spectator's .bbsnap file, each life an episode."""
    map_name, times, players = read_snapshot(path)
    parts = []
    for entity in np.unique(players['entity']):
        # The dead stay in the file with their last place, so that they mark where a life ends.
        own = players['entity'] == entity
        own_times, own_players = times[own], players[own]
        side = np.where((own_players['flags'] & ALIVE) != 0, own_players['team'], 0)
        for stretch in np.split(np.arange(len(side)), np.flatnonzero(np.diff(side)) + 1):
            if side[stretch[0]] not in TEAMS:
                continue
            positions = own_players['origin'][stretch].astype(np.float64)
            for life in lives(own_times[stretch], positions):
                life = life[under_way(own_times[stretch][life], positions[life]):]
                if not len(life):
                    continue
                seen = own_players[stretch][life]
                parts.append((entity, spectator_rows(own_times[stretch][life], positions[life], seen['view'][:, 1],
                                                     seen['view'][:, 0], (seen['flags'] & DUCKING) != 0)))
    return map_name, joined(parts)


def told_apart(first, second, seed=0):
    """How well the detector tells the rows of two sources apart, by each of GROUPS.

    Both must hold the same play. As with a game of bots, the first part of each life trains and the rest scores.
    """
    halves = [detect.split_game(rows) for rows in (first, second)]
    result = {}
    for name, columns in GROUPS.items():
        (first_train, first_score), (second_train, second_score) = [
            [detect.windows(half, columns) for half in source] for source in halves]
        if not min(map(len, (first_train, first_score, second_train, second_score))):
            raise ValueError('too short a game to score')
        result[name] = detect.area(*detect.fit_and_score([first_train], second_train, [first_score], second_score,
                                                         detect.mirror(columns), seed, detect.STEPS))
    return result


def matched(first, second):
    """The rows of both that hold the same player at the same time."""
    keys = [np.round(rows['time'] / SPACING).astype(np.int64) * (1 << 16) + rows['entity'].astype(np.int64)
            for rows in (first, second)]
    _, left, right = np.intersect1d(*keys, return_indices=True)
    return first[left], second[right]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('play', help='the game as the server recorded it (.bbplay)')
    parser.add_argument('snapshot', help='the same game as HLTV recorded it, without a delay (.bbsnap)')
    arguments = parser.parse_args(argv)
    if np is None:
        print('error: numpy is not installed', file=sys.stderr)
        return 1
    try:
        (play_map, play), (seen_map, seen) = from_play(arguments.play), from_snapshot(arguments.snapshot)
        if play_map != seen_map:
            raise ValueError(f'{arguments.play} was played on {play_map}, {arguments.snapshot} on {seen_map}')
        if not len(play) or not len(seen):
            raise ValueError('nobody moves in one of the files')
        # One recording may have begun earlier or ended later.
        begin = max(play['time'].min(), seen['time'].min())
        end = min(play['time'].max(), seen['time'].max())
        play, seen = [rows[(rows['time'] >= begin) & (rows['time'] <= end)] for rows in (play, seen)]
        same_play, same_seen = matched(play, seen)
        if not len(same_play):
            raise ValueError('the files have no player at the same time')
        scores = told_apart(play, seen)
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    print(f'{len(play)} and {len(seen)} rows, {len(same_play)} of the same player at the same time')
    print('told apart (0.5: not at all, 1: always)')
    for name, score in scores.items():
        print(f'  {name:12}{score:.3f}')
    print('difference of rows: half are below, 95 per cent are below')
    for name in GROUPS['everything']:
        differences = np.abs(same_play[name] - same_seen[name])
        print(f'  {name:12}{np.percentile(differences, 50):8.2f}{np.percentile(differences, 95):8.2f}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
