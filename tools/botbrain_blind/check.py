"""Holds every filmed clip against the recording it claims to show.

Three independent sources of what happened are compared:
  rows    the recording as read by hltvrows, not by the game client,
  log     where the client says its picture stood and looked in each frame,
  mp4     how far the picture really turned from frame to frame (film/turn.swift).
rows against log shows the right player, moment and view; log against mp4 shows that the pictures are those of the log.

What is printed names clips by their ids and no sources. sealed/checks.json holds the numbers, sealed/controls.json what
the recording and not the player does in each clip, for the analysis. At the end all clips are made equally long files.
"""
import random
import struct
import subprocess
from concurrent.futures import ThreadPoolExecutor

import numpy as np

from botbrain_blind import mp4, programs, rows
from botbrain_blind.film import HEIGHT, RATE, WIDTH, frames_of
from botbrain_blind.settings import read_json, write_json

AT_ONCE = 4
# Milliseconds without a new command of the player: longer, the client stands and then hurries.
MOST_STAND = 250.0
LONG_GAP = 100.0            # milliseconds
MOST_STALLED = 0.05         # share of a clip in such gaps from which it is told of
FRAME_MS = (16.4, 16.9)     # one frame of 60 a second, as the log rounds it
SAME_COMMAND = 0.001        # seconds: an update without a new command repeats the time of the one before
# How far a single frame may be off: degrees of yaw and pitch, units, milliseconds. Places run in a smooth curve
# between the samples, which is a few units off a straight line.
MOST_YAW, MOST_PITCH, MOST_PLACE, MOST_SHIFT, MOST_LEFT_OUT = 1.5, 1.0, 8.0, 10.0, 10.0
DARK, BRIGHT, MOST_DARK, MOST_STUCK = 12, 215, 60, 2
STANDARD_VIEW = 90.0
# Half-size pixels a frame: walls close by and quick turns would count too much without a cap.
CAP = 10.0
QUICKEST_TURN = 55.0
HALF_WIDTH = 640
# How much what is near moves as the player steps aside, tried one after another.
NEAR = (0.0, 0.5, 1.0, 2.0, 4.0)
MOST_FRAMES_OFF = 4
SHEET_COLUMNS, SHEET_PICTURES = 3, 6


def wrap(angles):
    return (angles + 180) % 360 - 180


def rms(values):
    return float(np.sqrt(np.mean(np.square(values))))


def track(players, slot):
    """(times, yaw, pitch, places, persons, alive) of one player, or None."""
    own = players[players['entity'] == slot]
    if len(own) < 2:
        return None
    places = np.stack([own['x'], own['y'], own['z']], 1).astype(float)
    return (own['server'].astype(float), np.unwrap(own['yaw'].astype(float), period=360), own['pitch'].astype(float),
            places, own['person'], own['alive'])


def apart(frames, path, shift=0.0):
    """Differences in yaw, pitch and place between the frames of the log and straight lines through the rows."""
    times, yaws, pitches, places = path[:4]
    at = frames[:, 1] + shift
    if at[0] < times[0] - 0.1 or at[-1] > times[-1] + 0.1:
        return None
    yaw = wrap(np.interp(at, times, yaws) - frames[:, 6])
    pitch = np.interp(at, times, pitches) - frames[:, 5]
    east, north = np.interp(at, times, places[:, 0]), np.interp(at, times, places[:, 1])
    place = np.hypot(east - frames[:, 2], north - frames[:, 3])
    return yaw, pitch, place


def together(differences):
    return rms(differences[0]) + rms(differences[1]) + 0.2 * rms(differences[2]) if differences else np.inf


def turning(frames):
    """How far the logged view should move the middle of the half-size picture sideways: by turning, by walking."""
    focal = HALF_WIDTH / 2 / np.tan(np.radians(frames[:, 8]) / 2)
    turn = -np.radians(np.diff(np.unwrap(frames[:, 6], period=360))) * focal[1:]
    yaw = np.radians(frames[1:, 6])
    way = np.diff(frames[:, 2:4], axis=0)
    side = way[:, 0] * np.sin(yaw) - way[:, 1] * np.cos(yaw)
    known = (np.abs(turn) < QUICKEST_TURN) & (frames[1:, 8] == STANDARD_VIEW)
    return np.stack([np.where(known, turn, np.nan), side])


def alike(expected, moved, lag=0):
    """How much the picture moves as it should when the player turns and walks sideways."""
    edge = MOST_FRAMES_OFF
    turn, side = expected[:, edge:-edge]
    seen = moved[edge + lag:edge + lag + len(turn)]
    known = np.isfinite(turn)
    seen = np.clip(seen[known], -CAP, CAP)
    if known.sum() < 100 or seen.std() == 0:
        return 0.0
    tries = [np.clip(turn[known] + near * side[known], -CAP, CAP) for near in NEAR]
    return max(float(np.corrcoef(one, seen)[0, 1]) if one.std() > 0 else 0.0 for one in tries)


def picture_faults(pictures):
    """Every clip's movement against the log of every clip: its own must fit best, and without a shift.
    pictures holds {id: (expected, moved)}; returns {id: numbers}."""
    result = {}
    for name, (expected, moved) in pictures.items():
        lags = {lag: alike(expected, moved, lag) for lag in range(-MOST_FRAMES_OFF, MOST_FRAMES_OFF + 1)}
        best = max(lags, key=lags.get)
        others = max((alike(other, moved) for one, (other, _) in pictures.items()
                      if one != name and other.shape == expected.shape), default=0.0)
        # Somebody who hardly turns says little about a frame more or less; only a clearly better shift counts.
        fault = lags[best] > lags[0] + 0.05 or lags[0] < others + 0.1
        result[name] = {'lag': best, 'own': lags[0], 'others': others, 'fault': fault}
    return result


def read_log(path):
    """(frames, samples, whether the client finished) of a clip's log."""
    lines = [line.split() for line in path.read_text().splitlines()]
    frames, samples = (np.array([[float(part) for part in line[1:]] for line in lines if line[0] == kind])
                       for kind in 'FS')
    return frames, samples, lines[-1] == ['END', 'done']


def look(path):
    """What turn and clip say of the pictures of a file."""
    def lines(*command):
        return subprocess.run([str(part) for part in command], capture_output=True, text=True, check=True).stdout
    seen = np.array([line.split() for line in lines(programs.program('turn'), path).splitlines()], float)
    return seen, lines(programs.program('clip'), 'info', path).split()


def check_log(clip, frames, samples, players):
    """(numbers, faults) of a log against the recording."""
    faults = []
    result = {'start_off_ms': float((frames[0, 1] - clip['start']) * 1000)}
    steps = np.diff(frames[:, 1]) * 1000
    if abs(result['start_off_ms']) > 1 or steps.min() < FRAME_MS[0] or steps.max() > FRAME_MS[1]:
        faults.append('time')
    near = players[(players['server'] > frames[0, 1] - 3) & (players['server'] < frames[-1, 1] + 3)]
    mine = track(near, clip['slot'])
    if mine is None:
        return result, [*faults, 'the player is not in the recording']
    # An update without a new command of the player repeats the one before; the client leaves it out, and so must this.
    late = samples[1:, 0][np.diff(samples[:, 1]) <= SAME_COMMAND]
    kept = np.array([len(late) == 0 or np.abs(late - at).min() > 0.002 for at in mine[0]])
    # What it leaves out was a few units from the update before, where only a part of a step had come.
    result['left_out_most'] = float(max((np.hypot(*(mine[3][at, :2] - mine[3][at - 1, :2]))
                                         for at in np.flatnonzero(~kept) if at), default=0.0))
    mine = tuple(values[kept] for values in mine)
    differences = apart(frames, mine)
    if differences is None:
        return result, [*faults, 'the player is not in all of the clip']
    yaw, pitch, place = differences
    result.update(yaw_most=float(np.abs(yaw).max()), pitch_most=float(np.abs(pitch).max()),
                  place_most=float(place.max()))
    shifts = np.arange(-0.2, 0.2001, 0.01)
    result['best_shift_ms'] = float(shifts[int(np.argmin([together(apart(frames, mine, by)) for by in shifts]))] * 1000)
    paths = {int(slot): track(near, slot) for slot in np.unique(near['entity'])}
    fits = {slot: together(apart(frames, path)) for slot, path in paths.items() if path is not None}
    if min(fits, key=fits.get) != clip['slot']:
        faults.append('another player fits better')
    during = (mine[0] >= frames[0, 1]) & (mine[0] <= frames[-1, 1])
    if {f'{who:08x}' for who in mine[4][during].tolist()} != {clip['person']} or not mine[5][during].all():
        faults.append('person or life')
    if result['yaw_most'] > MOST_YAW or result['pitch_most'] > MOST_PITCH or result['place_most'] > MOST_PLACE \
            or abs(result['best_shift_ms']) > MOST_SHIFT or result['left_out_most'] > MOST_LEFT_OUT:
        faults.append('view or place off')
    # The gaps between samples with a new command: what is drawn between them is a straight line.
    fresh = samples[np.concatenate([[True], np.diff(samples[:, 1]) > SAME_COMMAND])]
    inside = fresh[(fresh[:, 0] > frames[0, 1] - 0.1) & (fresh[:, 0] < frames[-1, 1] + 0.1), 0]
    gaps = np.diff(inside) * 1000
    if not len(gaps):
        return result, [*faults, 'no updates of the player']
    result['gap_ms'] = {'median': float(np.median(gaps)), 'most': float(gaps.max()),
                        'share_over_100': float(gaps[gaps > LONG_GAP].sum() / (1000 * clip['seconds']))}
    if gaps.max() > MOST_STAND:
        faults.append(f'no new command for {gaps.max():.0f} ms')
    return result, faults


def check_file(path, clip, frames):
    """(numbers, faults, how far the picture moved) of the mp4."""
    faults = []
    about = mp4.describe(path)
    if about['dated'] or about['strange'] or about['tracks'] != 1:
        faults.append('metadata')
    seen, info = look(path)
    many = frames_of(clip)
    if info[1] != str(many) or info[3] != f'{WIDTH}x{HEIGHT}' or float(info[-1]) > 1.002 / RATE or len(seen) != many:
        return {}, [*faults, 'file'], None
    dark = int((seen[:, 3] < DARK).sum())
    # Pictures that are the same as the one before although the view moved.
    way = np.hypot(np.diff(frames[:, 2]), np.diff(frames[:, 3]))
    way += np.abs(np.diff(np.unwrap(frames[:, 6], period=360)))
    stuck = int(((seen[1:, 6] < 50) & (way > 0.5)).sum())
    if stuck > MOST_STUCK or dark > MOST_DARK and set(frames[:, 8].tolist()) == {STANDARD_VIEW}:
        faults.append('pictures stand or are dark')
    return {'dark': dark, 'bright': int((seen[:, 3] > BRIGHT).sum()), 'stuck': stuck}, faults, seen[1:, 1]


def files_of(folder, name):
    """Which film and log of a clip these are: the content of the one and the date of the other."""
    log = folder.logs / f'{name}.log'
    return [mp4.checksum(folder.clips / f'{name}.mp4'), log.stat().st_mtime_ns if log.exists() else None]


def check_clip(folder, name, clip, players):
    log = folder.logs / f'{name}.log'
    result = {'of': files_of(folder, name), 'faults': []}
    try:
        frames, samples, finished = read_log(log)
        if not finished or len(frames) != frames_of(clip) or len(samples) < 2:
            result['faults'] = ['log incomplete']
            return result
        numbers, faults = check_log(clip, frames, samples, players)
        more, wrong, moved = check_file(folder.clips / f'{name}.mp4', clip, frames)
        result.update(**numbers, **more, faults=faults + wrong)
        if moved is not None:
            folder.moved.mkdir(parents=True, exist_ok=True)
            np.savez(folder.moved / f'{name}.npz', expected=turning(frames), moved=moved)
    except (OSError, ValueError, IndexError, struct.error, subprocess.CalledProcessError) as error:
        result['faults'].append(f'{type(error).__name__}: {error}')
    return result


def check(folder, again=False, say=print):
    """Checks what was filmed or changed since the last time and writes the controls. Returns whether all shown clips
    pass."""
    clips = folder.read_key()['clips']
    there = {name: clip for name, clip in clips.items() if (folder.clips / f'{name}.mp4').exists()}
    known = read_json(folder.checks) if folder.checks.exists() and not again else {}
    todo = {}
    for name, clip in there.items():
        if name not in known or known[name].get('of') != files_of(folder, name):
            todo.setdefault(clip['rows'], []).append(name)

    def recording(path):
        players, _ = rows.read(folder.sealed / path)
        return {name: check_clip(folder, name, clips[name], players) for name in todo[path]}

    with ThreadPoolExecutor(AT_ONCE) as pool:
        for found in pool.map(recording, sorted(todo)):
            known.update(found)
    known = {name: known[name] for name in there}
    pictures = {}
    for name in known:
        if (kept := folder.moved / f'{name}.npz').exists():
            with np.load(kept) as data:
                pictures[name] = data['expected'], data['moved']
    for name, found in picture_faults(pictures).items():
        faults = known[name]['faults'] = [fault for fault in known[name]['faults'] if not fault.startswith('picture:')]
        if found.pop('fault'):
            faults.append('picture: does not turn as logged')
        known[name]['picture'] = found
    write_json(folder.checks, known)
    write_json(folder.controls, {name: {'update_gap_ms': round(row['gap_ms']['median'], 1),
                                        'stalled_share': round(row['gap_ms']['share_over_100'], 4)}
                                 for name, row in known.items() if 'gap_ms' in row})
    if known:
        mp4.make_equal([folder.clips / f'{name}.mp4' for name in there])
    return tell(folder, clips, known, say)


def tell(folder, clips, known, say):
    shown = sorted({pair[side] for pair in read_json(folder.pairs)['pairs'] for side in 'ab'})
    for name in shown:
        if name not in known:
            say(f'{name}: not filmed')
        elif known[name]['faults']:
            say(f'{name}: {", ".join(known[name]["faults"])}')
    bad = [name for name in shown if name not in known or known[name]['faults']]
    spares = [name for name in known if name not in shown]
    good = sum(not known[name]['faults'] for name in spares)
    say(f'{len(shown) - len(bad)} of {len(shown)} clips to show are in order; '
        f'{good} of {sum(clip["spare"] for clip in clips.values())} spare ones')
    return not bad


def tell_sources(folder, say=print):
    """What the recordings of the sources differ in that is not play. Names sources, but no clips."""
    key, controls = folder.read_key(), read_json(folder.controls)
    for source in key['sources']:
        rows_of = [controls[name] for name, clip in key['clips'].items()
                   if clip['source'] == source and name in controls]
        if rows_of:
            gap = np.median([row['update_gap_ms'] for row in rows_of])
            stalled = sum(row['stalled_share'] > MOST_STALLED for row in rows_of)
            say(f'{source}: an update every {gap:.0f} ms in the middle clip; {stalled} of {len(rows_of)} clips with '
                f'more than {100 * MOST_STALLED:.0f} % of the time in gaps over {LONG_GAP:.0f} ms')


def sheets(folder, many, say=print):
    """Contact sheets of some of the shown clips, drawn at random: do the pictures look as they should?"""
    names = sorted({pair[side] for pair in read_json(folder.pairs)['pairs'] for side in 'ab'})
    clips = read_json(folder.key)['clips']
    out = folder.sealed / 'sheets'
    out.mkdir(exist_ok=True)
    for name in random.Random('sheets').sample(names, min(many, len(names))):
        frames = frames_of(clips[name])
        wanted = [str(at * frames // SHEET_PICTURES) for at in range(SHEET_PICTURES)]
        programs.run([programs.program('clip'), 'sheet', folder.clips / f'{name}.mp4', out / f'{name}.png',
                      str(SHEET_COLUMNS), *wanted])
        say(str(out / f'{name}.png'))
