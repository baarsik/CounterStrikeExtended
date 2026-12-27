#!/usr/bin/env python3
"""Measure how players throw grenades: how often, which, and whether anybody was near where they went off.

    build/demo2snap/demo2snap match.dem match.bbsnap
    build/demo2snap/demo2snap --grenades match.dem match.bbnades
    python3 tools/botbrain_grenades.py match.bbsnap [...]

Each snapshot file needs its grenades beside it, under the same name with
.bbnades. Both have to come from HLTV's or a spectator's demo: a player's own
shows neither every throw nor where the enemies were. docs/bot-brain.md
describes the files and what people's recordings give.
"""
import argparse
from pathlib import Path
import struct
import sys

# The tools beside this script, also when Python runs isolated (-I).
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_spectator as spectator  # noqa: E402

np = spectator.np

# As src/botbrain/demo/grenade_set.h writes them.
MAGIC = b'BBNADES\0'
VERSION = 1
HEADER = struct.Struct('<8sII64siiIIII')
THROW = np.dtype([('thrownAt', '<f4'), ('burstAt', '<f4'), ('weapon', '<i4'), ('thrower', '<i4'), ('team', '<i4'),
                  ('flags', '<u4'), ('timeRemaining', '<f4'), ('entity', '<u4'), ('origin', '<f4', 3),
                  ('velocity', '<f4', 3), ('view', '<f4', 3), ('burst', '<f4', 3)])
CARRY = np.dtype([('time', '<f4'), ('counts', '<i4', 3)])
SEEN, BURST_KNOWN, BURST_GUESSED, CALLED, BY_RECORDER, BOMB_PLANTED = (1 << bit for bit in range(6))

EXPLOSIVE, SMOKE, FLASH = 4, 9, 25
KINDS = {'explosive': EXPLOSIVE, 'flash': FLASH, 'smoke': SMOKE}

# An explosive or a flash is wasted when no living enemy is within this of its burst, neither as it goes off nor
# LATER_SECONDS after. In 160 HLTV recordings of professionals 13 per cent were.
NEAR = 1000.0
LATER_SECONDS = 6.0
# Players' places this far in time from the burst still tell where they were.
MOST_SECONDS_AWAY = 0.6
# Seconds without a place that count as play: a longer gap is no life seen.
MOST_GAP = 1.0


def read_grenades(path):
    """The map, in lower case, the recorder's entity, the throws and what the recorder carried, of a .bbnades file."""
    data = Path(path).read_bytes()
    if len(data) < HEADER.size or data[:len(MAGIC)] != MAGIC:
        raise ValueError(f'{path}: not a grenade file')
    _, version, header_bytes, name, _, recorder, _, throws, carries, _ = HEADER.unpack_from(data)
    if version != VERSION or header_bytes != HEADER.size:
        raise ValueError(f'{path}: a grenade file of version {version}, this tool reads {VERSION}')
    if len(data) != HEADER.size + throws * THROW.itemsize + carries * CARRY.itemsize:
        raise ValueError(f'{path}: cut off')
    thrown = np.frombuffer(data, THROW, throws, HEADER.size)
    carried = np.frombuffer(data, CARRY, carries, HEADER.size + throws * THROW.itemsize)
    if not all(np.isfinite(thrown[field]).all() for field in ('thrownAt', 'burstAt', 'burst')):
        raise ValueError(f'{path}: damaged, holds values that are no numbers')
    return name.split(b'\0', 1)[0].decode('utf-8', 'replace').lower(), recorder, thrown, carried


def minutes_lived(times, players):
    """How long the living players of both teams were seen, together."""
    alive = ((players['flags'] & spectator.ALIVE) != 0) & np.isin(players['team'], spectator.TEAMS)
    seconds = 0.0
    for entity in np.unique(players['entity'][alive]):
        steps = np.diff(times[alive & (players['entity'] == entity)])
        seconds += steps[(steps > 0.0) & (steps < MOST_GAP)].sum()
    return seconds / spectator.SECONDS_PER_MINUTE


def nearest_enemy(times, players, team, place, moment):
    """How far the nearest living enemy of team is from place in the frame nearest moment; None where that is
    unknown, infinity when none lives."""
    index = np.searchsorted(times, moment)
    near = [i for i in (index - 1, index) if 0 <= i < len(times)]
    frame = times[min(near, key=lambda i: abs(times[i] - moment))] if near else np.inf
    if abs(frame - moment) > MOST_SECONDS_AWAY:
        return None
    shown = players[np.searchsorted(times, frame):np.searchsorted(times, frame, side='right')]
    enemies = shown[((shown['flags'] & spectator.ALIVE) != 0) & np.isin(shown['team'], spectator.TEAMS)
                    & (shown['team'] != team)]
    if not len(enemies):
        return np.inf
    return float(np.linalg.norm(enemies['origin'].astype(np.float64) - place, axis=1).min())


def measure(times, players, throws):
    """Of one recording: minutes lived, throws of each kind, and of the explosives and flashes with a living enemy
    about how many there were and how many were wasted."""
    counts = {'minutes': minutes_lived(times, players), 'judged': 0, 'wasted': 0}
    counts.update((name, int((throws['weapon'] == kind).sum())) for name, kind in KINDS.items())
    # Without the server's clock running on, places cannot be looked up by time.
    if len(times) == 0 or (np.diff(times) < 0.0).any():
        return counts
    known = (throws['flags'] & (BURST_KNOWN | BURST_GUESSED)) != 0
    aimed = known & np.isin(throws['weapon'], (EXPLOSIVE, FLASH)) & np.isin(throws['team'], spectator.TEAMS)
    for thrown in throws[aimed]:
        place = thrown['burst'].astype(np.float64)
        first = nearest_enemy(times, players, thrown['team'], place, thrown['burstAt'])
        if first is None or np.isinf(first):
            continue
        later = nearest_enemy(times, players, thrown['team'], place, thrown['burstAt'] + LATER_SECONDS)
        counts['judged'] += 1
        counts['wasted'] += min(first, np.inf if later is None else later) > NEAR
    return counts


def measure_files(paths):
    """The counts of each snapshot file, by map."""
    maps = {}
    for path in map(Path, paths):
        map_name, times, players = spectator.read_snapshot(path)
        other, _, throws, _ = read_grenades(path.with_suffix('.bbnades'))
        if other != map_name:
            raise ValueError(f'{path}: a game on {map_name}, its grenades on {other}')
        maps.setdefault(map_name, []).append(measure(times, players, throws))
    return maps


def row_of(games):
    """What the counts of some recordings come to: throws a minute, shares of the kinds, share wasted."""
    total = {name: sum(game[name] for game in games) for name in games[0]}
    thrown = sum(total[name] for name in KINDS)
    row = {'throws a minute': thrown / total['minutes'] if total['minutes'] else np.nan}
    row.update((f'{name} share', total[name] / thrown if thrown else np.nan) for name in KINDS)
    row['wasted share'] = total['wasted'] / total['judged'] if total['judged'] else np.nan
    return row


def spread_of(games, draws=200):
    """The spread of row_of() over recordings drawn again; None of a single one."""
    if len(games) < 2:
        return None
    chosen = np.random.default_rng(0).integers(0, len(games), (draws, len(games)))
    rows = [row_of([games[index] for index in draw]) for draw in chosen]
    return {name: float(np.nanstd([row[name] for row in rows])) for name in rows[0]}


def table(maps):
    """The lines to print."""
    groups = [(name, maps[name]) for name in sorted(maps)]
    if len(groups) > 1:
        groups.append(('all', [game for _, games in groups for game in games]))
    lines = []
    for name, games in groups:
        row, spread = row_of(games), spread_of(games)
        minutes = sum(game['minutes'] for game in games)
        lines.append(f'{name}: {len(games)} recordings, {minutes:.0f} minutes lived')
        lines += [f'  {measured:<16} {value:.2f}' + (f' ± {spread[measured]:.2f}' if spread else '')
                  for measured, value in row.items()]
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('snapshots', nargs='+', help='.bbsnap files with their .bbnades beside them')
    arguments = parser.parse_args(argv)
    try:
        print('\n'.join(table(measure_files(arguments.snapshots))))
    except (OSError, ValueError) as error:
        print(f'botbrain_grenades: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
