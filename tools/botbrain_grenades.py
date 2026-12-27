#!/usr/bin/env python3
"""Measure how players throw grenades: how often, which, and whether anybody was near where they went off.

    build/demo2snap/demo2snap match.dem match.bbsnap
    build/demo2snap/demo2snap --grenades match.dem match.bbnades
    python3 tools/botbrain_grenades.py match.bbsnap [...]
    python3 tools/botbrain_grenades.py --log server.log [...]

Each snapshot file needs its grenades beside it, under the same name with
.bbnades. Both have to come from HLTV's or a spectator's demo: a player's own
shows neither every throw nor where the enemies were. --log measures learned
bots in the same way from the logs of servers run with bot_brain_grenade_log 1,
and lists why they did not throw. docs/bot-brain.md describes the files, the
log and what people's recordings give.
"""
import argparse
from collections import Counter
from pathlib import Path
import re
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


# The lines of bot_brain_grenade_log, as src/cstrike/regamedll/bot_brain_grenade_log.cpp writes them. -1 stands for a
# distance to no living enemy.
_NUMBER = r'(-?\d+(?:\.\d+)?)'
_KIND = '|'.join(KINDS)
BURST_LINE = re.compile(rf'bot_brain: grenade burst (\S+) ([\w-]+) ({_KIND}) (?:T|CT) at {_NUMBER} from .*? '
                        rf'enemy {_NUMBER} least {_NUMBER} later {_NUMBER} mates (\d+) self ([01])\s*$')
GIVEN_UP_LINE = re.compile(rf'bot_brain: grenade given-up (\S+) ([\w-]+) (?:{_KIND}) (?:T|CT) at {_NUMBER} '
                           rf'after {_NUMBER} pin [01] reason ([\w-]+)\s*$')
LIFE_LINE = re.compile(rf'bot_brain: grenade life (\S+) (?:T|CT) lived {_NUMBER} money (\d+) bought (\d+) (\d+) (\d+) '
                       r'carried (\d+) (\d+) (\d+) threw (\d+) (\d+) (\d+) asked (\d+) refused (\S+)\s*$')
REFUSED = re.compile(r'([\w-]+/[\w-]+):(\d+)')


def read_log(path):
    """Of one server log, by map: the counts row_of() takes, and what else tells why bots throw as much as they do."""
    maps = {}
    for line in Path(path).read_text(errors='replace').splitlines():
        burst, given_up, life = BURST_LINE.search(line), GIVEN_UP_LINE.search(line), LIFE_LINE.search(line)
        found = burst or given_up or life
        if not found:
            continue
        counts, why = maps.setdefault(found[1].lower(), (
            {'minutes': 0.0, 'judged': 0, 'wasted': 0, **dict.fromkeys(KINDS, 0)}, Counter()))
        if burst:
            enemy, later = float(burst[5]), float(burst[7])
            why[f'thrown {burst[2]}'] += 1
            why['flashes'] += burst[3] == 'flash'
            why['flashes teammates saw'] += burst[3] == 'flash' and int(burst[8]) > 0
            why['flashes the thrower saw'] += burst[3] == 'flash' and burst[9] == '1'
            if burst[3] != 'smoke' and enemy >= 0.0:
                counts['judged'] += 1
                counts['wasted'] += enemy > NEAR and not 0.0 <= later <= NEAR
        elif given_up:
            why[f'given up {given_up[2]}/{given_up[5]}'] += 1
        else:
            counts['minutes'] += float(life[2]) / spectator.SECONDS_PER_MINUTE
            numbers = [int(life[index]) for index in range(3, 14)]
            bought, carried, threw = numbers[1:4], numbers[4:7], numbers[7:10]
            for name, thrown in zip(KINDS, threw):
                counts[name] += thrown
            why['lives'] += 1
            why['lives with a grenade'] += any(carried)
            why['bought'] += sum(bought)
            why['carried'] += sum(carried)
            why['asked'] += numbers[10]
            why.update({f'refused {name}': int(count) for name, count in REFUSED.findall(life[14])})
    return maps


def read_logs(paths):
    """The counts of each log by map, as measure_files() has them, and all logs' reasons together."""
    maps, reasons = {}, Counter()
    for path in paths:
        for map_name, (counts, why) in read_log(path).items():
            maps.setdefault(map_name, []).append(counts)
            reasons.update(why)
    return maps, reasons


def reasons_table(why):
    """The lines that tell why bots threw no more."""
    lives, thrown = why['lives'], sum(count for name, count in why.items() if name.startswith('thrown '))
    given_up = sum(count for name, count in why.items() if name.startswith('given up '))
    lines = [f"{lives} lives, {why['lives with a grenade'] / lives if lives else np.nan:.2f} of them with a grenade; "
             f"{why['bought'] / lives if lives else np.nan:.2f} bought and "
             f"{why['carried'] / lives if lives else np.nan:.2f} carried in a life",
             f"{why['flashes']} flashes, {why['flashes teammates saw']} of them seen by a teammate, "
             f"{why['flashes the thrower saw']} by the thrower",
             f'{thrown + given_up} throws begun, {given_up} given up']
    for title, start, whole in (('thrown', 'thrown ', thrown + given_up),
                                ('given up', 'given up ', thrown + given_up),
                                ('refused, of the times bots were asked', 'refused ', why['asked'])):
        rows = sorted(((count, name[len(start):]) for name, count in why.items() if name.startswith(start)),
                      reverse=True)
        if rows:
            lines.append(f'{title}:')
            lines += [f'  {name:<24} {count:>8} {count / whole if whole else np.nan:.2f}' for count, name in rows]
    return lines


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
    parser.add_argument('files', nargs='+', help='.bbsnap files with their .bbnades beside them, or server logs')
    parser.add_argument('--log', action='store_true', help='the files are logs of servers with bot_brain_grenade_log 1')
    arguments = parser.parse_args(argv)
    try:
        if arguments.log:
            maps, reasons = read_logs(arguments.files)
            if not maps:
                raise ValueError('no grenades in the logs: were the servers run with bot_brain_grenade_log 1?')
            print('\n'.join(table(maps) + reasons_table(reasons)))
        else:
            print('\n'.join(table(measure_files(arguments.files))))
    except (OSError, ValueError) as error:
        print(f'botbrain_grenades: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
