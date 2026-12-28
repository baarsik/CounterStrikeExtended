"""What the watched player does in a clip, by the yardsticks of botbrain_tells.py where a recording has them.

One value or None for each of names.MEASURES. All is taken from the recording's rows alone, every ROW seconds, the same
way for every source. A recording holds no keys, so stops and changes of way come from where the player was.
"""
import numpy as np

import botbrain_tells as tells

from botbrain_blind import moments
from botbrain_blind.names import MEASURES

ROW = tells.ROW
SECOND = tells.SECOND
RUNNING, SLOWED = 200.0, 100.0          # units/s: a stop from a run, within STOP_ROWS
STOP_ROWS = 14
WALKING = (60.0, 150.0)                 # units/s that no gun but the heaviest forces on somebody who runs
TAP_GAP = 0.3                           # seconds between two shots of one burst
JUMP_SPEED = 150.0                      # units/s upwards at once: no stairs or ramp do that
GO = 40.0                               # units/s: slower is standing for go-stop-go


def middle(values):
    return float(np.median(values)) if len(values) else None


def rises(flags):
    """How often flags become set."""
    return int((flags[1:] & ~flags[:-1]).sum())


def measure(rows, start, seconds):
    """The MEASURES of a player whose rows these are, from start on."""
    track = moments.Track(rows, start, start + seconds, ROW)
    count = len(track.at)

    def percent(flags, of=None):
        if of is None:
            return 100.0 * float(flags.mean())
        return 100.0 * float(flags[of].mean()) if of.sum() * ROW >= 1.0 else None

    # As in tells.count: a rate that, times ROW, is the turn to the next row.
    yaw_rate = np.append(np.diff(track.yaw), 0.0) / ROW
    pitch_rate = np.append(np.diff(track.pitch), 0.0) / ROW
    speed = track.speed
    ladder = track.ladder > 0
    moving = (speed > tells.MOVING) & ~ladder
    value = {}
    swings = tells.swings(yaw_rate, 5.0)
    value['view_reversals'] = len(swings)
    value['view_twitch_bursts'] = len(tells.bursts(swings, 4))
    value['view_big_back_and_forth'] = len(tells.swings(yaw_rate, 10.0))
    value['view_turned_degrees'] = float(np.abs(yaw_rate).sum() * ROW)
    turning = np.abs(yaw_rate) > 10.0
    value['view_turn_speed'] = middle(np.abs(yaw_rate)[turning])
    value['view_turn_speed_fast'] = float(np.percentile(np.abs(yaw_rate), 95))
    total = np.abs(yaw_rate).sum()
    value['view_unevenness'] = float(np.abs(np.diff(yaw_rate)).sum() / total) if total * ROW > 20.0 else None
    wide = round(0.7 / ROW)
    value['view_turns_over_60'] = rises(np.abs(track.yaw[wide:] - track.yaw[:-wide]) >= 60.0)
    resting = np.hypot(yaw_rate, pitch_rate) < tells.RESTING
    looks = tells.stretches(resting)
    value['view_rest_share'] = percent(resting)
    value['view_longest_rest'] = float(looks.max() * ROW) if len(looks) else 0.0
    value['view_held_share'] = 100.0 * float(looks[looks * ROW > tells.HELD_SECONDS].sum()) / count
    value['view_pitch_mean'] = float(track.pitch.mean())
    value['view_pitch_down_share'] = percent(track.pitch > 10.0)
    value['view_pitch_up_share'] = percent(track.pitch < -5.0)
    value['view_pitch_moving_share'] = percent(np.abs(pitch_rate) >= tells.RESTING)
    way = np.degrees(np.arctan2(track.velocity[:, 1], track.velocity[:, 0]))
    off = np.abs((way - track.yaw + 180.0) % 360.0 - 180.0)
    enough = moving.sum() * ROW >= 1.0
    value['view_off_way'] = float(off[moving].mean()) if enough else None
    value['view_off_way_share'] = percent(off > 45.0, moving)
    value['backwards_share'] = percent(off > 120.0, moving)
    value['speed_mean'] = float(speed.mean())
    value['distance_walked'] = float(np.hypot(np.diff(track.x), np.diff(track.y)).sum())
    value['standing_share'] = percent((speed < tells.STANDING) & ~ladder)
    value['running_share'] = percent(speed > RUNNING)
    duck = track.duck > 0
    value['walking_share'] = percent((speed > WALKING[0]) & (speed < WALKING[1]) & ~duck & ~ladder)
    value['ducked_share'] = percent(duck)
    value['ducks'] = rises(duck)
    value['stops_from_run'] = rises((speed[:-STOP_ROWS] > RUNNING) & (speed[STOP_ROWS:] < SLOWED) & ~ladder[STOP_ROWS:])
    slow = speed < GO
    begins = np.flatnonzero(slow[1:] & ~slow[:-1])
    goes = 0
    for begin in begins + 1:
        rest = np.flatnonzero(speed[begin:begin + SECOND] >= SLOWED)
        goes += bool(len(rest)) and bool((speed[max(0, begin - SECOND // 2):begin] >= SLOWED).any())
    value['go_stop_go'] = goes
    gap = round(0.5 / ROW)
    around = np.abs((way[gap:] - way[:-gap] + 180.0) % 360.0 - 180.0) > 120.0
    value['way_reversals'] = rises(around & (speed[gap:] > SLOWED) & (speed[:-gap] > SLOWED))
    value['jumps'] = rises((track.up > JUMP_SPEED) & ~ladder)
    value['weapon_changes'] = int((np.diff(track.weapon.astype(int)) != 0).sum())
    seen = track.inView > 0
    angle = np.hypot(track.enemyYaw, track.enemyPitch)
    value['enemy_in_view_seconds'] = float(seen.sum() * ROW)
    sights = [i for i in np.flatnonzero(seen[1:] & ~seen[:-1]) + 1 if i >= SECOND and not seen[i - SECOND:i].any()]
    value['first_sights'] = len(sights)
    value['first_sight_off'] = middle(angle[sights])
    fire = track.shots > 0
    waits = [np.flatnonzero(fire[i:i + round(tells.SHOT_SECONDS / ROW) + 1]) for i in sights if not fire[i - 1]]
    value['first_sight_to_shot'] = middle([first[0] * ROW for first in waits if len(first)])
    value['aim_off_firing'] = middle(angle[fire & seen])
    value['shots'] = int(track.shots.sum())
    when = np.flatnonzero(fire)
    opened = 1 + int((np.diff(when) * ROW > TAP_GAP).sum()) if len(when) else 0
    value['bursts_fired'] = opened
    value['shots_per_burst'] = value['shots'] / opened if opened else None
    value['firing_distance'] = middle(track.enemyDistance[fire & seen])
    value['shots_without_enemy_share'] = percent(~seen[fire]) if len(when) else None
    value['nearest_mate_distance'] = middle(track.mate[track.mate < 9999.0])
    assert set(value) == set(MEASURES)
    return {name: None if value[name] is None else round(float(value[name]), 3) for name in MEASURES}


def of_clip(rows, clip):
    """The measures of a clip of the key from the rows of its whole recording."""
    rows = rows[(rows['entity'] == clip['slot']) & (rows['alive'] > 0)]
    # Shots stand in the samples, which must not be mixed with those of before the clip.
    around = (rows['server'] >= clip['start'] - 1.0) & (rows['server'] <= clip['start'] + clip['seconds'] + 1.0)
    return measure(rows[around], clip['start'], clip['seconds'])
