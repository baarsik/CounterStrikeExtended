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
# Over one row that alone told people's play from the same play with 0.82 when
# simulated and 0.65 with delays of real players, over this with 0.50 and 0.53.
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

# The least share of a file's rows, and of each player's, that the other must hold
# while both recorded. Rows that one lacks are not scored, so that a recording
# without its crouched players would pass. Sound copies of six games in HLTV's form
# held 99 per cent, and 97 of any player's, whenever they began; without the
# crouched, the standing, the airborne or one player of ten, 90 at most.
LEAST_SHARE = 0.95
# So many rows of any player, 1.5 s, may be missing whatever their share: the ends of
# a life cost up to 5, a gap about 6, and who has few rows soon loses 5 per cent.
SPARE_ROWS = 30
# Seconds in common that a score needs: in a game shorter than this a copy 4.5 per
# cent slower was told apart with no more than 0.53.
LEAST_SECONDS = 300.0

MOVEMENT = ['velForward', 'velLeft', 'velUp', 'speed', 'ducking']
TURNING = ['yawRate', 'pitchRate', 'pitch']
COLUMNS = ['time', 'entity', 'episode', *MOVEMENT, *TURNING]
# What each score is told, as detect.GROUPS.
GROUPS = {'movement': MOVEMENT, 'turning': TURNING, 'everything': MOVEMENT + TURNING}


def empty_rows(count=0):
    return np.zeros(count, [(name, '<f4') for name in COLUMNS])


def pieces(breaks):
    """The places of the samples of each piece, given whether one ends between each sample and the next."""
    return np.split(np.arange(len(breaks) + 1), np.flatnonzero(breaks) + 1)


def lives(times, positions):
    """The places in times of each life: the clock goes on, and no step is one that nobody can walk."""
    steps = np.linalg.norm(np.diff(positions, axis=0), axis=1)
    return pieces((np.diff(times) <= 0.0) | (steps > MAX_STEP))


def stretches(times):
    """The places in times of each stretch without a gap."""
    return pieces(np.diff(times) > detect.MAX_GAP)


def spectator_rows(times, positions, yaw, pitch, ducking):
    """The rows of one stretch of a life, at whole multiples of SPACING, with entity and episode left 0.

    positions holds x, y and z of each time, angles are in degrees and yaw may jump by full turns. Between the
    samples everything runs straight. The first and the last half SPAN have no rows, so none reaches across a gap.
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
    """The (entity, rows) of each stretch as one array; every stretch is an episode of its own."""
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


def under_way(steps, elapsed):
    """Which step of a life brings the player to MOVING_DISTANCE at one go, by length and seconds of each; their number
    if none does.

    A gap is a long step like any other: who had set off before it need not do so again.
    """
    way = 0.0
    for index, (step, seconds) in enumerate(zip(steps, elapsed)):
        way = way + step if step > MOVING_SPEED * seconds else 0.0
        if way >= MOVING_DISTANCE:
            return index
    return len(steps)


def from_snapshot(path):
    """The map and the rows of every living player of a spectator's .bbsnap file."""
    map_name, times, players = read_snapshot(path)
    parts = []
    for entity in np.unique(players['entity']):
        # The dead stay in the file with their last place, so that they mark where a life ends.
        own = players['entity'] == entity
        own_times, own_players = times[own], players[own]
        side = np.where((own_players['flags'] & ALIVE) != 0, own_players['team'], 0)
        for alive in pieces(np.diff(side) != 0):
            if side[alive[0]] not in TEAMS:
                continue
            for life in lives(own_times[alive], own_players['origin'][alive].astype(np.float64)):
                life = alive[life]
                ways = np.diff(own_players['origin'][life][:, :2].astype(np.float64), axis=0)
                life = life[under_way(np.hypot(*ways.T), np.diff(own_times[life])) + 1:]
                for stretch in stretches(own_times[life]) if len(life) else ():
                    seen = own_players[life[stretch]]
                    parts.append((entity, spectator_rows(own_times[life[stretch]], seen['origin'], seen['view'][:, 1],
                                                         seen['view'][:, 0], (seen['flags'] & DUCKING) != 0)))
    return map_name, joined(parts)


def moments(rows):
    """A number for each row's player and time."""
    return rows['entity'].astype(np.int64) * (1 << 32) + np.round(rows['time'] / SPACING).astype(np.int64)


def within(rows, others, begin, end):
    """The rows from begin to end, less those at a life's start that others can lack without a fault.

    A player has rows once he has set off. A recording that began later cannot tell that he had, and a unit more or
    less can decide it. So who stands at the start of a life counts from when he moves or the others hold him.
    """
    rows = rows[(rows['time'] >= begin) & (rows['time'] <= end)]
    others = others[(others['time'] >= begin) & (others['time'] <= end)]
    held, kept = np.isin(moments(rows), moments(others)), np.ones(len(rows), bool)
    for life in pieces((np.diff(rows['entity']) != 0) | (np.diff(rows['episode']) != 0)) if len(rows) else ():
        waiting = life[:under_way(rows['speed'][life] * SPACING, np.full(len(life), SPACING))]
        kept[waiting[:np.argmax(held[waiting])] if held[waiting].any() else waiting] = False
    return rows[kept]


def shares(rows, others):
    """Which share of rows the others hold too: of all, and of each slot that has any, with its number of rows."""
    held = np.isin(moments(rows), moments(others))
    slots = {}
    for slot in np.unique(rows['entity']):
        own = rows['entity'] == slot
        slots[int(slot)] = (float(held[own].mean()), int(own.sum()))
    return float(held.mean()), slots


def matched(first, second):
    """The rows of both that hold the same player at the same time, with one numbering of episodes.

    An episode ends wherever it does in either, or where either lacks a row. Cut each by its own, the detector would
    train on a moment of one source and be scored on the same moment of the other.
    """
    shared, left, right = np.intersect1d(moments(first), moments(second), return_indices=True)
    first, second = first[left], second[right]
    ends = np.diff(shared) != 1
    for rows in (first, second):
        ends |= np.diff(rows['episode']) != 0
    for rows in (first, second):
        rows['episode'] = np.concatenate([[0], np.cumsum(ends)])[:len(rows)]
    return first, second


def told_apart(first, second, seed=0):
    """How well the detector tells the rows of two sources apart, by each of GROUPS.

    Both must hold the same play, as matched() gives it. As with a game of bots, the first part of each episode
    trains and the rest scores.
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


def check_shares(path, rows, other, others):
    """Print which share of the rows of path the other file holds; what is wrong if that is too little, else None."""
    share, slots = shares(rows, others)
    lowest = min(slots, key=lambda slot: slots[slot][0])
    print(f"{other} holds {share:.1%} of the {len(rows)} rows of {path}, and of each player's at least "
          f'{slots[lowest][0]:.1%} (slot {lowest}, {slots[lowest][1]} rows)')
    lacking = [f'{share:.1%} of all'] if share < LEAST_SHARE else []
    for slot, (own, count) in slots.items():
        if own < LEAST_SHARE and (1.0 - own) * count > SPARE_ROWS + 0.5:
            lacking.append(f'{own:.1%} of slot {slot}')
    return f'{other} lacks rows of {path}: it holds {", ".join(lacking)}' if lacking else None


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
        for path, rows in ((arguments.play, play), (arguments.snapshot, seen)):
            if not len(rows):
                raise ValueError(f'{path}: holds nobody who moves')
        # One recording may have begun later or ended earlier.
        begin, end = max(play['time'].min(), seen['time'].min()), min(play['time'].max(), seen['time'].max())
        play, seen = within(play, seen, begin, end), within(seen, play, begin, end)
        if not len(play) or not len(seen):
            raise ValueError(f'{arguments.play} and {arguments.snapshot} hold nobody who moves at the same time')
        print(f'both files cover {(end - begin) / 60.0:.1f} minutes')
        wrong = [check_shares(arguments.play, play, arguments.snapshot, seen),
                 check_shares(arguments.snapshot, seen, arguments.play, play)]
        if any(wrong):
            raise ValueError(f'{"; ".join(filter(None, wrong))}. {LEAST_SHARE:.0%} are needed')
        same_play, same_seen = matched(play, seen)
        scores = told_apart(same_play, same_seen)
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    print('told apart (0.5: not at all, 1: always)')
    for name, score in scores.items():
        print(f'  {name:12}{score:.3f}')
    print("HLTV's rows less the play record's: mean, and the size that half and 95 per cent are below")
    for name in GROUPS['everything']:
        differences = same_seen[name].astype(np.float64) - same_play[name]
        half, most = np.percentile(np.abs(differences), (50, 95))
        print(f'  {name:12}{differences.mean():+9.2f}{half:9.2f}{most:9.2f}')
    if end - begin < LEAST_SECONDS:
        print(f'warning: only {end - begin:.0f} seconds in common, too little to trust a low score: '
              f'{LEAST_SECONDS:.0f} are needed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
