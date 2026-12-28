"""Finds the moments of a recording that a clip can show, and what tells idle people and cheats. The same for all.

A moment is one player in one round for as long as a clip lasts. He lives all the time, the round has begun (its freeze
time is over) and is not decided yet. Times are the server's.
"""
import numpy as np

from botbrain_blind.rows import PLANTED, ROUND_END, ROUND_TIME

STEP = 0.05
SPAN = 4                    # speeds are over 4 steps, 0.2 s, as in botbrain_spectator.py
GRID = 20                   # moments begin a second apart
LEAD = 6.0                  # the camera needs 5 s of recording before a clip
MARGIN = 0.3                # a player lives this long before and after a clip
MAX_GAP = 0.25              # seconds without a sample
MAX_STEP = 70.0             # units from one sample to the next: a new life or round
LAG_SPEED = 60.0            # units a second before and across a stand in the data that is lag
MOVING = 100.0              # units a second
GUNS = {'rifle': (8, 14, 15, 22, 27, 28, 20), 'sniper': (3, 13, 18, 24), 'pistol': (1, 10, 11, 16, 17, 26),
        'close': (5, 7, 12, 19, 21, 23, 30)}   # all others, knife, grenades and bomb: 'none'
CLASSES = ['none', *GUNS]
CLASS_OF = np.zeros(256, np.int8)
for _place, _name in enumerate(GUNS, 1):
    CLASS_OF[list(GUNS[_name])] = _place

FIELDS = [('recording', '<i4'), ('entity', '<i4'), ('person', '<u4'), ('life', '<i4'), ('team', '<i4'),
          ('start', '<f8'), ('since', '<f4'), ('mates', '<i4'), ('enemies', '<i4'), ('moving', '<f4'),
          ('inView', '<f4'), ('shots', '<i4'), ('still', '<f4'), ('weapon', '<i4'), ('planted', '<i4'),
          ('went', '<f4'), ('reached', '<f4'), ('left', '<f4'), ('viewNear', '<f4'), ('lag', '<f4')]


def rounds_of(marks):
    """(start, end) of each round seen from its start: the freeze time is over, and somebody has won."""
    times = marks[marks['kind'] == ROUND_TIME]
    whole = times[times['value'] >= 60]
    if not len(whole):
        return []
    values, counts = np.unique(whole['value'], return_counts=True)
    begins = whole['server'][whole['value'] == values[np.argmax(counts)]].astype(float)
    ends = marks['server'][marks['kind'] == ROUND_END].astype(float)
    found = []
    for index, begin in enumerate(begins):
        following = begins[index + 1] if index + 1 < len(begins) else np.inf
        won = ends[(ends > begin) & (ends < following)]
        if len(won):
            found.append((begin, won[0]))
    return found


def runs(rows):
    """The places in rows, those of one player, of each stretch that he lives through in one team."""
    times = rows['server'].astype(float)
    ok = (rows['alive'] > 0) & (rows['team'] >= 1) & (rows['team'] <= 2) & (rows['spectator'] == 0)
    step = np.sqrt(sum(np.diff(rows[axis].astype(float)) ** 2 for axis in 'xyz'))
    cut = (np.diff(times) > MAX_GAP) | (np.diff(times) <= 0) | (step > MAX_STEP)
    cut |= np.diff(rows['team'].astype(int)) != 0
    cut |= np.diff(rows['person'].astype(np.int64)) != 0
    pieces = np.split(np.arange(len(rows)), np.flatnonzero(cut | (ok[1:] != ok[:-1])) + 1)
    return [piece for piece in pieces if ok[piece[0]] and len(piece) > 40]


class Track:
    """One stretch of a life every so many seconds, all straight between the samples. at is the server's time."""

    def __init__(self, rows, begin, end, step=STEP):
        times = rows['server'].astype(float)
        self.step = step
        self.at = np.arange(np.ceil(begin / step), np.floor(end / step) + 1) * step
        near = np.clip(np.searchsorted(times, self.at), 1, len(times) - 1)
        near -= (self.at - times[near - 1]) < (times[near] - self.at)
        self.near = near
        self.x, self.y, self.z = (np.interp(self.at, times, rows[axis].astype(float)) for axis in 'xyz')
        self.yaw = np.interp(self.at, times, np.unwrap(rows['yaw'].astype(float), period=360.0))
        self.pitch = np.interp(self.at, times, rows['pitch'].astype(float))
        self.velocity = np.stack([self.rate(self.x), self.rate(self.y)], 1)
        self.up = self.rate(self.z)
        self.speed = np.hypot(*self.velocity.T)
        for name in ('duck', 'ladder', 'weapon', 'inView', 'reached', 'enemy', 'enemyYaw', 'enemyPitch',
                     'enemyDistance', 'hidden', 'mate'):
            setattr(self, name, rows[name][near])
        self.shots = np.bincount(np.clip(np.round((times - self.at[0]) / step).astype(int), 0, len(self.at) - 1),
                                 rows['shots'] * ((times >= begin) & (times <= end)), len(self.at))

    def rate(self, values):
        """The change of values over SPAN steps around each, a second."""
        half = SPAN // 2
        wide = np.pad(values, half, mode='edge')
        places = np.arange(len(values))
        steps = np.minimum(places + half, len(values) - 1) - np.maximum(places - half, 0)
        return (wide[2 * half:] - wide[:-2 * half]) / (np.maximum(steps, 1) * self.step)


def longest(flags):
    """The length of the longest stretch of set flags that ends at or before each place, counted within the stretch."""
    index = np.arange(1, len(flags) + 1)
    return index - np.maximum.accumulate(np.where(flags, 0, index))


def still_in(length, starts, size):
    """The longest stretch of set flags inside each window, from longest()."""
    windows = np.lib.stride_tricks.sliding_window_view(length, size)[starts]
    return np.minimum(windows, np.arange(1, size + 1)).max(1)


def lags(piece):
    """Where a running player's data stood: (time, seconds) of each step from one new sample to the next in which he
    went on as before. That is the network and not the player, and the picture would only slide there."""
    values = np.stack([piece[name].astype(float) for name in ('x', 'y', 'z', 'yaw', 'pitch')], 1)
    new = np.flatnonzero(np.concatenate([[True], (np.diff(values, axis=0) != 0).any(1)]))
    times = piece['server'].astype(float)[new]
    # The last moment before the stand is that of the last new sample.
    gaps = np.diff(times)
    speed = np.hypot(np.diff(values[new, 0]), np.diff(values[new, 1])) / np.maximum(gaps, 1e-3)
    went_on = (speed > LAG_SPEED) & (np.concatenate([[0.0], speed[:-1]]) > LAG_SPEED)
    return times[:-1][went_on], gaps[went_on]


def counts_alive(rows, times):
    """How many of either team live at each of times."""
    result = np.zeros((len(times), 2), int)
    order = np.unique(rows['message'], return_index=True)[1]
    frames = rows['server'][order].astype(float)
    living = (rows['alive'] > 0) & (rows['spectator'] == 0)
    for team in (1, 2):
        total = np.add.reduceat((living & (rows['team'] == team)).astype(int), order)
        result[:, team - 1] = total[np.clip(np.searchsorted(frames, times), 0, len(frames) - 1)]
    return result


def view_of(tracks):
    """What tells idle people and cheats, of all that one person played in a recording."""

    def join(values):
        return np.concatenate(values) if values else np.zeros(0)

    turn = join([np.append(np.diff(t.yaw), 0.0) for t in tracks])
    tilt = join([np.append(np.diff(t.pitch), 0.0) for t in tracks])
    speed = join([t.speed for t in tracks])
    pitch = join([t.pitch for t in tracks])
    motion = np.hypot(turn, tilt)
    alone = join([t.reached == 0 for t in tracks]).astype(bool)
    hidden = join([t.hidden for t in tracks])
    # Following somebody behind a wall: the crosshair stays on him while both the view and he move across it.
    follows = join([followed(t) for t in tracks]).astype(bool)
    chance = alone & (hidden < 900) & (motion > 0.05)
    snaps = locked = first = 0
    off = []
    for t in tracks:
        shots = np.flatnonzero(t.shots > 0)
        gun = CLASS_OF[t.weapon]
        for place in shots:
            if t.inView[place] and gun[place] > 0:
                miss = float(np.hypot(t.enemyYaw[place], t.enemyPitch[place]))
                off.append(miss)
                if place >= 20 and not t.shots[place - 20:place].any():
                    first += 1
                    jump = abs(t.yaw[place] - t.yaw[place - 2])
                    snaps += miss < 1.0 and jump > 20.0
    seconds = len(turn) * STEP
    spin = join([np.abs(t.rate(t.yaw)) > 1080.0 for t in tracks]).astype(bool)
    return {'seconds': round(seconds, 1), 'idle': float(((motion < 0.02) & (speed < 5)).mean()) if len(turn) else 1.0,
            'follows': float((follows & chance).sum() / max(chance.sum(), 1)),
            'followSeconds': float(chance.sum() * STEP),
            'snaps': int(snaps), 'firsts': int(first), 'shots': len(off), 'off': float(np.median(off)) if off else None,
            'spin': float(spin.sum() * STEP), 'flip': float((np.abs(pitch) > 89.5).sum() * STEP)}


def followed(t):
    """Where the crosshair stays within 2 degrees of the nearest hidden enemy for half a second, though his direction
    moves by 3 degrees or more meanwhile: the view turned with him."""
    size = 10
    result = np.zeros(len(t.at), bool)
    if len(t.at) <= size:
        return result
    close = (t.hidden < 2.0) & (t.reached == 0)
    whole = np.convolve(close, np.ones(size), 'full')[:len(close)] >= size
    turned = np.zeros(len(t.at))
    turned[size:] = np.abs(t.yaw[size:] - t.yaw[:-size])
    for place in np.flatnonzero(whole & (turned > 3.0)):
        result[place - size + 1:place + 1] = True
    return result


def moments_of(recording, rows, marks, seconds):
    """The moments of so many seconds in a recording, and what view_of() says of each person."""
    out, people = [], {}
    first = float(rows['server'].min()) if len(rows) else 0.0
    planted = marks[marks['kind'] == PLANTED]
    size = round(seconds / STEP)
    games = rounds_of(marks)
    life = 0
    for entity in np.unique(rows['entity']):
        own = rows[rows['entity'] == entity]
        for stretch in runs(own):
            piece = own[stretch]
            times = piece['server'].astype(float)
            lag_at, lag_long = lags(piece)
            for begin, end in games:
                low, high = max(times[0], begin), min(times[-1], end)
                if high - low < 1.0:
                    continue
                life += 1
                track = Track(piece, low, high)
                person = int(piece['person'][0])
                people.setdefault((int(entity), person), []).append(track)
                last = len(track.at) - 1 - size - round(MARGIN / STEP)
                starts = np.arange(0, last + 1, GRID)
                starts = starts[track.at[starts] >= max(first + LEAD, times[0] + MARGIN)] if len(starts) else starts
                if not len(starts):
                    continue

                def total(flags):
                    sums = np.concatenate([[0], np.cumsum(flags)])
                    return sums[starts + size] - sums[starts]

                motion = np.hypot(np.append(np.diff(track.yaw), 0), np.append(np.diff(track.pitch), 0))
                quiet = longest((motion < 0.02) & (track.speed < 5))
                kind = CLASS_OF[track.weapon]
                shares = np.stack([total(kind == each) for each in range(len(CLASSES))], 1)
                found = np.zeros(len(starts), FIELDS)
                found['recording'], found['entity'], found['person'], found['life'] = recording, entity, person, life
                found['team'] = piece['team'][0]
                found['start'] = track.at[starts]
                found['since'] = found['start'] - begin
                alive = counts_alive(rows[(rows['server'] > low - 1) & (rows['server'] < high + 1)], found['start'])
                side = found['team'][0] - 1
                found['mates'], found['enemies'] = alive[:, side], alive[:, 1 - side]
                found['moving'] = total(track.speed > MOVING) * STEP
                found['inView'] = total(track.inView > 0) * STEP
                # The same with half a second more on either side: nobody comes into view just as a clip begins or ends.
                wide = np.convolve(track.inView > 0, np.ones(2 * round(0.5 / STEP) + 1), 'same') > 0
                found['viewNear'] = total(wide) * STEP
                found['reached'] = total(track.reached > 0) * STEP
                found['shots'] = total(track.shots)
                found['still'] = still_in(quiet, starts, size) * STEP
                found['weapon'] = shares.argmax(1)
                for place, start in enumerate(found['start']):
                    inside = lag_long[np.searchsorted(lag_at, start - 0.3):np.searchsorted(lag_at, start + seconds)]
                    found['lag'][place] = inside.max() if len(inside) else 0.0
                found['went'] = total(track.speed) * STEP
                found['left'] = high - found['start'] - seconds
                before = np.searchsorted(planted['server'], found['start'], 'right') - 1
                if len(planted):
                    found['planted'] = np.where(before >= 0, planted['value'][np.maximum(before, 0)], 0)
                out.append(found)
    moments = np.concatenate(out) if out else np.zeros(0, FIELDS)
    return moments, [{'recording': recording, 'entity': e, 'person': p, **view_of(t)} for (e, p), t in people.items()]
