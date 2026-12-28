#!/usr/bin/env python3
"""Count what gives bots away to a spectator, beside the same counts of people.

botbrain_detect.py says how well bots can be told from people, not by what.
This reads the same play records (.bbplay) and counts single habits: a view
that swings one way and back several times within a second, movement keys let go
and pressed again at once, standing, walking backwards, looking elsewhere as an
enemy comes into sight, how soon the first shot follows and how far off it is,
crouching with no enemy about, a view held still, and firing on at long range.
Every number is an average over recordings, a game of bots or one person's
recording, with the range that eight in ten of the people's recordings lie in.
Needs only numpy.

    python3 tools/botbrain_tells.py --people people.json ~/BotBrainData/measure/new [folder or game.bbplay...]
        [--maps maps/ [--by-map]] [--json out.json]

Each folder is a column of its own. People are those of the maps the games were
played on. people.json is that of botbrain_detect.py. With --maps, a folder with
each map's .bsp, .nav and .bbthreat, it also counts whether the view checks the
places enemies are likely at (botbrain_angles.py). These rows differ more between
maps than between bots, so they are means over the maps that every column has,
each map counting the same. --by-map prints them for each map as well.
"""
import argparse
import json
from pathlib import Path

import numpy as np

import botbrain_angles as angles
import botbrain_detect as detect
import botbrain_measure as measure

ROW = detect.PLAY_SPACING
SECOND = round(1 / ROW)
# Slower than this a player stands or creeps, in units a second.
STANDING = 20.0
MOVING = 100.0
# Features' distances are in these units, and angles in half turns.
DISTANCE_SCALE = 1024.0
ANGLE_SCALE = 180.0
PITCH_SCALE = 90.0
# Bits of a row's buttons, as in the ActionButton of src/botbrain/features.h.
ATTACK = 1
DUCK = 8
# Turns slower than this, in degrees a row, are no part of a swing.
STILL_TURN = 0.1
# A swing that begins later than this many rows after the last one is no answer to it.
SWING_PAUSE = 6
# An enemy that went out of sight this long ago is still on a player's mind.
MIND_SECONDS = 5.0
# A shot later than this many seconds after a first sight is no answer to it.
SHOT_SECONDS = 2.0
# A view that turns slower than this rests, in degrees a second, and a rest longer than so many seconds is a held look.
RESTING = 2.0
HELD_SECONDS = 2.0
# People with less of a situation than this many seconds do not count in it.
LEAST_SECONDS = 20.0
# Nor do those with fewer first sights, or first shots, than this in what is counted by them.
LEAST_SIGHTS = 5

# Name, unit and what is counted.
TELLS = {
    'view bursts, moving': 'a 10 min, 4 or more swings over 5 deg back and forth in a second, no enemy near in time',
    'view bursts, standing': 'the same while slower than 100 units/s',
    'view back and forth': 'a min, a swing of 10 deg or more answered by one back within a second, no enemy near',
    'go-stop-go': 'a min, forward or back let go and pressed again, or the reverse, within half a second',
    'forward to back': 'a min, forward turned into back or back into forward within 0.3 s',
    'left-right-left': 'a min, go-stop-go for the side keys',
    'standing, enemy in sight': '% of that time',
    'standing, enemy just gone': '% of the 5 s after an enemy went out of sight',
    'standing, no enemy': '% of the rest',
    'speed, no enemy': 'units/s over the ground, with no enemy in sight or just gone',
    'moving backwards': '% of the time moving with no enemy in sight or just gone',
    'first sight, median': 'deg from the crosshair as an enemy comes into sight after a second without one',
    'first sight, over 45 deg': '% of those sights',
    'firing at first sight': '% of those sights with the attack key already down just before',
    'first sight to first shot': 'median s, over the other sights with a first shot within 2 s at an enemy in sight',
    'aim off at first shot': 'median units the crosshair passes the head by, that of the enemy the record holds',
    'crouch presses, no enemy': 'a min, the crouch key goes down with no enemy in sight or just gone',
    'looks held over 2 s': '% of the time the view rests, under 2 deg/s, in rests longer than 2 s, no enemy near',
    'firing, 700 to 1200 units': '% of the time with an enemy that far in sight',
    'firing, over 1200 units': 'the same farther away',
}


def swings(rate, least):
    """The rows at which a swing of at least least degrees begins that answers one the other way."""
    turn = rate.astype(np.float64) * ROW
    sign = np.sign(turn) * (np.abs(turn) > STILL_TURN)
    edges = np.concatenate([[0], np.flatnonzero(np.diff(sign)) + 1, [len(turn)]])
    answers, last, last_end = [], 0.0, -len(turn)
    for begin, end in zip(edges[:-1], edges[1:]):
        size = turn[begin:end].sum()
        if sign[begin] == 0 or abs(size) < least:
            continue
        if last * size < 0 and begin - last_end <= SWING_PAUSE:
            answers.append(begin)
        last, last_end = size, end
    return np.array(answers, np.int64)


def bursts(answers, many):
    """The first rows of bursts: many swings or more, each answering the last, within a second."""
    found, index = [], 0
    while index + many - 1 < len(answers):
        end = index + many - 1
        if answers[end] - answers[index] > SECOND:
            index += 1
            continue
        found.append(answers[index])
        while end + 1 < len(answers) and answers[end + 1] - answers[end] <= SECOND // 2:
            end += 1
        index = end + 1
    return np.array(found, np.int64)


def returns(keys, within):
    """The rows at which a key goes back to what it was after being something else for at most within rows."""
    edges = np.concatenate([[0], np.flatnonzero(np.diff(keys)) + 1])
    if len(edges) < 3:
        return np.zeros(0, np.int64)
    values = keys[edges]
    back = (values[2:] == values[:-2]) & (edges[2:] - edges[1:-1] <= within)
    return edges[2:][back]


def flips(keys, within):
    """The rows at which a key turns into the opposite one, let go for less than within rows between."""
    pressed = np.flatnonzero(keys)
    opposite = (keys[pressed[1:]] != keys[pressed[:-1]]) & (np.diff(pressed) <= within)
    return pressed[1:][opposite]


def near(flags, rows):
    """Whether any of flags is set within rows of each."""
    return np.convolve(flags, np.ones(2 * rows + 1), 'same')[:len(flags)] > 0 if len(flags) else flags


def stretches(flags):
    """How many rows each unbroken stretch of set flags lasts."""
    edges = np.flatnonzero(np.diff(np.concatenate([[False], flags, [False]])))
    return edges[1::2] - edges[::2]


def same_enemy(run, row):
    """Whether the next row can hold the enemy of this one: the record does not name him, but he moves only so fast."""
    here, there = run[row], run[row + 1]
    seconds = float(there['time']) - float(here['time'])
    aside = measure.turned((float(there['enemyYaw']) - float(here['enemyYaw'])) * ANGLE_SCALE
                           + float(here['yawRate']) * seconds)
    distances = float(here['enemyDistance']) * DISTANCE_SCALE, float(there['enemyDistance']) * DISTANCE_SCALE
    way = np.hypot(distances[1] - distances[0], np.radians(aside) * min(distances))
    return bool(way <= measure.SAME_ENEMY_SPEED * seconds)


def first_shot(run, sight, seen, fire):
    """Seconds from a first sight to the first shot and how many units it is aimed off the enemy's head, or None.

    None where no shot comes within SHOT_SECONDS or no enemy is in sight at the first one. Units at the enemy's
    distance, as bots open fire from farther away than people and the same miss is a smaller angle there.

    The enemy is the one the record holds, the first of the policy's slots: the one in view nearest the crosshair,
    who stays while he is seen even if another comes nearer. A shot at another is measured to him all the same.

    A row holds the keys pressed until the next row but the angles at its beginning. A shot falls anywhere between
    the two, so its aim is taken halfway: bots still turn onto the enemy there, and the row's beginning alone puts
    them 0.2 deg further off. Where the next row holds another enemy, the shot's own row has to do.
    """
    shots = np.flatnonzero(fire[sight:sight + round(SHOT_SECONDS / ROW) + 1])
    if not len(shots) or not seen[sight + shots[0]]:
        return None
    row = sight + shots[0]
    yaw = float(run['enemyYaw'][row]) * ANGLE_SCALE
    pitch = float(run['enemyPitch'][row]) * PITCH_SCALE
    if row + 1 < len(run) and seen[row + 1] and same_enemy(run, row):
        yaw += float(measure.turned(float(run['enemyYaw'][row + 1]) * ANGLE_SCALE - yaw)) / 2
        pitch += (float(run['enemyPitch'][row + 1]) * PITCH_SCALE - pitch) / 2
    units = np.radians(np.hypot(yaw, pitch)) * float(run['enemyDistance'][row]) * DISTANCE_SCALE
    return float(run['time'][row]) - float(run['time'][sight]), float(units)


def count(rows, area_map=None):
    """What each of TELLS came to in one recording, None where it had too little of the situation. With the
    botbrain_angles.Map of its map also what the view does about places where enemies are likely."""
    totals = dict.fromkeys(TELLS, 0.0)
    time = dict.fromkeys(TELLS, 0)
    errors, held, shots = [], [], []
    for run in detect.runs(detect.after_start(rows)):
        if len(run) < SECOND:
            continue
        seen = run['enemyVisible'] > 0.5
        calm = ~near(seen, SECOND // 2 + 1)
        # Rows since an enemy was in sight, long for none in this run.
        index = np.arange(len(run))
        last = np.maximum.accumulate(np.where(seen, index, -len(run) - round(MIND_SECONDS / ROW)))
        gone = ~seen & (index - last <= MIND_SECONDS / ROW)
        rest = ~seen & ~gone
        speed = run['speed']
        ground = run['onGround'] > 0.5
        moving = speed > MOVING
        buttons = run['buttons'].astype(np.int64)
        fire = buttons & ATTACK > 0

        def add(name, happened, situation):
            totals[name] += float(happened)
            time[name] += int(situation.sum())

        big = bursts(swings(run['yawRate'], 5.0), 4)
        for name, situation in (('view bursts, moving', calm & ground & moving),
                                ('view bursts, standing', calm & ground & ~moving)):
            add(name, situation[big].sum(), situation)
        add('view back and forth', calm[swings(run['yawRate'], 10.0)].sum(), calm)
        add('go-stop-go', calm[returns(run['forward'], SECOND // 2)].sum(), calm)
        add('forward to back', ground[flips(run['forward'], round(0.3 / ROW))].sum(), ground)
        add('left-right-left', calm[returns(run['side'], SECOND // 2)].sum(), calm)
        still = speed < STANDING
        add('standing, enemy in sight', (still & seen).sum(), seen)
        add('standing, enemy just gone', (still & gone).sum(), gone)
        add('standing, no enemy', (still & rest).sum(), rest)
        add('speed, no enemy', speed[rest & ground].sum(), rest & ground)
        travel = rest & moving & ground
        add('moving backwards', (travel & (run['velForward'] < -0.5 * speed)).sum(), travel)
        for row in np.flatnonzero(seen[1:] & ~seen[:-1]) + 1:
            if row >= SECOND and not seen[row - SECOND:row].any():
                errors.append(abs(float(run['enemyYaw'][row])) * ANGLE_SCALE)
                held.append(fire[row - 1])
                shot = None if held[-1] else first_shot(run, row, seen, fire)
                if shot is not None:
                    shots.append(shot)
        crouch = buttons & DUCK > 0
        add('crouch presses, no enemy', (rest[1:] & crouch[1:] & ~crouch[:-1]).sum(), rest)
        resting = calm & (np.hypot(run['yawRate'], run['pitchRate']) < RESTING)
        looks = stretches(resting)
        add('looks held over 2 s', looks[looks * ROW > HELD_SECONDS].sum(), resting)
        distance = run['enemyDistance'] * DISTANCE_SCALE
        for name, situation in (('firing, 700 to 1200 units', seen & (distance >= 700) & (distance < 1200)),
                                ('firing, over 1200 units', seen & (distance >= 1200))):
            add(name, (fire & situation).sum(), situation)

    # What is counted by sights or shots rather than by time, and how they make one number.
    each = {
        'first sight, median': (errors, np.median),
        'first sight, over 45 deg': ([100 * (error > 45) for error in errors], np.mean),
        'firing at first sight': ([100 * down for down in held], np.mean),
        'first sight to first shot': ([seconds for seconds, _ in shots], np.median),
        'aim off at first shot': ([units for _, units in shots], np.median),
    }
    values = {}
    for name, unit in TELLS.items():
        if name in each:
            samples, together = each[name]
            value = together(samples) if len(samples) >= LEAST_SIGHTS else None
        elif time[name] * ROW < LEAST_SECONDS:
            value = None
        elif unit.startswith('units'):
            value = totals[name] / time[name]
        elif unit.startswith('%') or unit.startswith('the same farther'):
            value = 100 * totals[name] / time[name]
        else:
            minutes = time[name] * ROW / 60
            value = totals[name] / minutes * (10 if name.startswith('view bursts') else 1)
        values[name] = None if value is None else float(value)
    if area_map is not None:
        values.update(area_map.count(rows))
    return values


def summary(counts, name):
    """The mean of a tell over recordings, twice its standard error, and the range of eight in ten."""
    values = np.array([one[name] for one in counts if one.get(name) is not None])
    if not len(values):
        return None
    error = 2 * values.std(ddof=1) / np.sqrt(len(values)) if len(values) > 1 else float('nan')
    return {'mean': float(values.mean()), 'error': float(error), 'low': float(np.percentile(values, 10)),
            'high': float(np.percentile(values, 90)), 'recordings': len(values)}


def over_maps(columns, name):
    """A tell for each column, columns being lists of (map, counts), as the mean over the maps that all of them have,
    each counting the same; those maps; and which columns lack each of the others. A column that has the tell on no map
    at all shows nothing and does not count."""
    summaries = {}
    for column, counts in columns.items():
        maps = {where for where, _ in counts}
        summaries[column] = {where: summary([one for at, one in counts if at == where], name) for where in sorted(maps)}
        summaries[column] = {where: one for where, one in summaries[column].items() if one is not None}
    compared = [maps for maps in summaries.values() if maps]
    everywhere = sorted(set().union(*compared))
    common = [where for where in everywhere if all(where in maps for maps in compared)]
    lacking = {where: [column for column, maps in summaries.items() if maps and where not in maps]
               for where in everywhere if where not in common}
    result = {}
    for column, maps in summaries.items():
        result[column] = None
        if maps:
            result[column] = {'maps': maps}
        if maps and common:
            values = {part: [maps[where][part] for where in common] for part in ('mean', 'error', 'low', 'high')}
            result[column] |= {part: float(np.mean(values[part])) for part in ('mean', 'low', 'high')}
            result[column] |= {'error': float(np.sqrt(np.sum(np.square(values['error']))) / len(common)),
                               'recordings': sum(maps[where]['recordings'] for where in common)}
    return result, common, lacking


def games(path):
    path = Path(path).expanduser()
    found = sorted(path.glob('*.bbplay')) if path.is_dir() else [path]
    if not found:
        raise ValueError(f'{path}: no play records')
    return found


def line(name, summaries, everyone):
    """A row of the table: a tell of each column, and the range of people."""
    made = f'{name:30}'
    for one in summaries:
        made += f'{"-":>20}' if one is None or 'mean' not in one else f'{one["mean"]:12.2f} +- {one["error"]:4.2f}'
    return made + ('' if everyone is None or 'low' not in everyone
                   else f'   {everyone["low"]:.2f} to {everyone["high"]:.2f}')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--people', required=True, type=Path)
    parser.add_argument('--maps', type=Path, help='folder with the .bsp, .nav and .bbthreat of the maps, for the rows '
                                                  'about places where enemies are likely')
    parser.add_argument('--presence', type=Path, help='folder with their .bbpresence files, if not that of --maps')
    parser.add_argument('--by-map', action='store_true', help='those rows for each map as well')
    parser.add_argument('--json', type=Path, help='file for the numbers')
    parser.add_argument('bots', nargs='+', help='folders of games, or games')
    arguments = parser.parse_args(argv)
    if arguments.maps is None and (arguments.presence or arguments.by_map):
        parser.error('--presence and --by-map need --maps')
    try:
        # Each column's recordings, as the map and what was counted.
        maps, columns = {}, {}

        def counted(path):
            name, rows = detect.read_play(path)
            if name not in maps:
                maps[name] = angles.read_map(arguments.maps, name, arguments.presence) if arguments.maps else None
            return name, count(rows, maps[name])

        for path in arguments.bots:
            columns[Path(path).expanduser().resolve().name] = [counted(game) for game in games(path)]
        listed = json.loads(arguments.people.read_text())['maps']
        for kind in detect.KINDS:
            columns[kind] = [counted(arguments.people.parent / one['bbplay'])
                             for name in sorted(set(maps) & set(listed)) for one in listed[name][kind]]
    except (OSError, ValueError, KeyError) as problem:
        raise SystemExit(f'error: {problem}')

    known = [name for name, area_map in maps.items() if area_map is not None]
    people = [one for kind in detect.KINDS for one in columns[kind]]
    result = {}
    print(f'{"":30}' + ''.join(f'{column[:18]:>20}' for column in columns) + '   eight in ten people')
    for name in TELLS:
        result[name] = {column: summary([one for _, one in counts], name) for column, counts in columns.items()}
        print(line(name, result[name].values(), summary([one for _, one in people], name)))
    # Rows over the same maps share a line below the table.
    notes = {}
    for name in angles.TELLS if known else ():
        result[name], common, lacking = over_maps(columns, name)
        everyone = [summary([one for at, one in people if at == where], name) for where in common]
        everyone = None if not common or None in everyone else {
            part: float(np.mean([one[part] for one in everyone])) for part in ('low', 'high')}
        print(line(name, result[name].values(), everyone))
        for where in sorted(common + list(lacking)) if arguments.by_map else ():
            print(line(f'  {where}', [one and one['maps'].get(where) for one in result[name].values()],
                       summary([one for at, one in people if at == where], name)))
        note = f'mean of {", ".join(common)}, each map counting the same' if common else 'no map that every column has'
        if lacking:
            note += '; left out: ' + ', '.join(f'{where} (none in {", ".join(columns_without)})'
                                               for where, columns_without in lacking.items())
        notes.setdefault(note, []).append(name)
    print('\n' + '\n'.join(f'{name}: {unit}' for name, unit in (TELLS | angles.TELLS).items() if name in result))
    for note, names in notes.items():
        print(f'\n{"; ".join(names)}: {note}')
    if arguments.maps:
        without = sorted(set(maps) - set(known))
        untimed = sorted(name for name in known if not maps[name].timed)
        if without:
            print(f'\nNo .bsp, .nav and .bbthreat, so no likely places: {", ".join(without)}')
        if untimed:
            print(f'\nNo .bbpresence, so likely places count alike at any time of the round: {", ".join(untimed)}')
    if arguments.json:
        arguments.json.write_text(json.dumps(result, indent=1) + '\n')


if __name__ == '__main__':
    main()
