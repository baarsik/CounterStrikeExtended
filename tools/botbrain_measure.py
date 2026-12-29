#!/usr/bin/env python3
r"""Measure how human bots look and how well they play, over games on local dedicated servers.

    python3 tools/botbrain_measure.py run --server build/measure-server --out ~/BotBrainData/measure/new
    python3 tools/botbrain_measure.py report ~/BotBrainData/measure/new --against ~/BotBrainData/measure/old \
        --people people.json
    python3 tools/botbrain_measure.py share ~/BotBrainData/measure/easy-t ~/BotBrainData/measure/easy-ct

The first form plays --games games on each map, up to four at a time, and
leaves <map>-<n>.log, .bbplay and .json of each. It goes on where an earlier
one stopped. The second prints one table of them and writes report.json into
the folder, which --against reads of the other one. The third prints the share
of the kills that the lower of two levels had over two sets of games in which
they changed sides. docs/bot-brain.md tells how to make the server folder and
what the rows mean. Needs macOS or Linux; report and share need numpy too.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, wait
import contextlib
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import statistics
import subprocess
import sys
import threading
import time
from typing import NamedTuple, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_detect as detect  # noqa: E402
import botbrain_spectator as spectator  # noqa: E402

np = detect.np

# The four maps that a bot must play well, and one for the hostages.
MAPS = ['de_dust2', 'de_inferno', 'de_nuke', 'de_train', 'cs_italy']
BOMB_MAPS = 'de_'
MAP_FILES = 'maps/'
HOSTAGE_MAPS = 'cs_'
# The only ports that evaluation servers may have, and so the most of them.
PORTS = range(27300, 27304)
# hlds runs Counter-Strike under the Steam app id of Half-Life.
STEAM_APP_ID = '10'
MAX_PLAYERS = 12

SETTINGS = {
    'sv_cheats': '0',
    'sv_aim': '0',
    'pausable': '0',
    'sv_maxspeed': '320',
    'mp_freezetime': '3',
    'mp_roundtime': '2',
    'mp_autoteambalance': '1',
    'bot_join_after_player': '0',
    'bot_join_team': 'any',
    'bot_quota': '10',
    'bot_brain': '2',
    'bot_allow_sub_machine_guns': '0',
    'bot_allow_shotguns': '0',
    'bot_allow_machine_guns': '0',
}
# What the tool itself needs, so that --set may not name it.
OWN_SETTINGS = ('log', 'mp_logecho', 'mp_timelimit', 'bot_brain_nav_log', 'bot_brain_play')
# Minutes of the time limit beyond a game's length: mp_timeleft tells the
# game's time while there is a limit, which must not end the game.
SPARE_MINUTES = 60
# Files of the game folder that say how bots play, by their settings and profiles. Games from before the tool took their
# checksums lack them, which says nothing of whether they were others.
LATER_FILES = ('game_init.cfg', 'BotProfile.db')

# Steam's start-up races with servers that start together, and can leave one
# that never loads its map.
START_GAP_SECONDS = 15.0
START_TRIES = 4
START_SECONDS = 60.0
# A server whose game's time stands still for so long hangs.
STALL_SECONDS = 60.0
POLL_SECONDS = 1.0
# How long a server gets for quit, and again for a signal, before it is killed.
STOP_SECONDS = 20.0

# How soon Ctrl+C is heeded.
SIGNAL_SECONDS = 0.5

ANALYSIS_LOCK = Path.home() / 'BotBrainData/evaltools/out/analysis.lock'
LOCK_POLL_SECONDS = 5.0

GAME_VERSION = 1
# How a game was played, which its file tells, and what came of it.
SETUP_KEYS = ('minutes', 'timescale', 'settings', 'commit', 'engine_commit', 'files')
GAME_KEYS = ('map', *SETUP_KEYS, 'cpu_seconds', 'game_seconds')
GAME_NAME = re.compile(r'(?P<map>.+)-(?P<number>\d+)')
REPORT_VERSION = 2
REPORT_FILE = 'report.json'
PART = '.part'
NOT_FINISHED = 'not finished'
NOT_SET = 'not set'
CHECKSUM_DIGITS = 12
# Before what is said of a game's rows "watched by".
AS_SEEN = 'as a spectator sees it: '

# A bot decides 32 times a second, or as often as the log says of its side's model; bots of a slower server react
# late. As navtool summary has it.
DECISION_RATE = 32.0
LEAST_DECISION_SHARE = 30.0 / DECISION_RATE
# A record must begin and end so near a game's beginning and end, and hold this
# much of the time that the log says its bots lived; whole ones hold 0.96 to
# 0.99. It has no rows while everybody is dead or in the freeze period.
RECORD_SLACK_SECONDS = 30.0
LEAST_RECORDED_SHARE = 0.8

STANDING_SPEED = 20.0
SPIN_DEGREES = 360.0
SPIN_SECONDS = 1.0
UNSEEN_SECONDS = 0.5
ATTACK_BIT = 1

# How a play record scales an enemy's place, mirrored from src/botbrain/features.cpp.
YAW_SCALE = 180.0
PITCH_SCALE = 90.0
DISTANCE_SCALE = 1024.0
# A turn onto an enemy counts when he comes into view so far off the crosshair, in degrees: nearer is hardly a turn,
# and from further off the bots' rule for turning onto enemies does not act. It ends ON_ENEMY_DEGREES off.
LEAST_TURN_DEGREES = 10.0
MOST_TURN_DEGREES = 45.0
ON_ENEMY_DEGREES = 2.0
# No turn and no wait for a shot counts for longer, as few are followed for so long.
LONGEST_SECONDS = 1.0
# The enemy of the next row is another one if this one had to pass the bot faster, in units a second. Two who run
# come to 640, and between 600 and 1000 lie only 33 of 66,000 rows of real games.
SAME_ENEMY_SPEED = 800.0
SECONDS_PER_MINUTE = 60.0
SECONDS_PER_HOUR = 3600.0

# Fewer games say too little of how games vary. As navtool summary has it.
LEAST_GAMES = 3
ERRORS = 2.0
# How far above the baseline the detector's scores may be.
MOVEMENT_LIMIT = 0.02
OTHER_LIMIT = 0.03
# Differences between floating-point numbers that stand for the same one.
ROUNDING = 1e-9
# The spread of hostage touches that is small enough, as a share of the baseline.
STEADY_SHARE = 1.0 / 3.0
# Below this share of the baseline, rare events are worse whatever the spread.
FALLEN_SHARE = 0.5
# The timescale at which people play. A report names the others in the rows "watched by".
PEOPLES_TIMESCALE = 1.0
# The people of this map all play at the game's own speed, those of the others do not.
STOCK_MAP = 'de_dust2'


class Row(NamedTuple):
    """A row of the table. A game gives each of its numbers with its units, and a set of games the ratio of their sums.

    worse is 1 when more is worse, -1 when less is, and 0 when the design sets no limit. A limit is how much worse
    than the baseline is still allowed; without one it is the spread.
    """

    key: str
    label: str
    digits: int
    scale: float = 1.0
    unit: str = ''
    worse: int = 0
    limit: Optional[float] = None
    # Only on maps whose names begin so.
    maps: str = ''
    # Too rare for one map: the maps' games count as one set.
    pooled: bool = False
    # Whether a fall below FALLEN_SHARE is worse even inside the spread.
    may_not_fall: bool = False
    # Whether a spread over STEADY_SHARE leaves it open.
    must_be_steady: bool = False
    zbot: bool = False
    # Whether --against says if it is worse. One that is not judged is left out when no map has it.
    judged: bool = True


ROWS = [
    Row('movement', 'told by movement', 3, worse=1, limit=MOVEMENT_LIMIT),
    Row('turning', 'told by turning', 3, worse=1, limit=OTHER_LIMIT),
    Row('everything', 'told by everything', 3, worse=1, limit=OTHER_LIMIT),
    Row('watched_movement', 'watched by movement', 3, judged=False),
    Row('watched_turning', 'watched by turning', 3, judged=False),
    Row('watched_everything', 'watched by everything', 3, judged=False),
    Row('planted', 'bombs planted a round', 3, worse=-1, maps=BOMB_MAPS, zbot=True),
    Row('defused', 'bombs defused a plant', 3, worse=-1, maps=BOMB_MAPS, pooled=True, may_not_fall=True, zbot=True),
    Row('out_of_time', 'rounds out of time', 1, 100.0, '%', worse=1),
    Row('touched', 'hostages touched a round', 3, worse=-1, maps=HOSTAGE_MAPS, must_be_steady=True),
    Row('rescued', 'hostages rescued a round', 3, worse=-1, maps=HOSTAGE_MAPS, may_not_fall=True),
    Row('stuck', 'seconds stuck a bot-minute', 2, worse=1),
    Row('kills_ct', 'kills by CTs a round', 2, zbot=True),
    Row('kills_t', 'kills by terrorists a round', 2, zbot=True),
    Row('won_ct', 'rounds won by CTs', 1, 100.0, '%', zbot=True),
    Row('won_t', 'rounds won by terrorists', 1, 100.0, '%', zbot=True),
    Row('cpu', 'server CPU, ms a game second', 1, 1000.0, worse=1),
    Row('standing', 'time standing', 1, 100.0, '%'),
    Row('walked', 'units walked a living minute', 0),
    Row('spins', 'spins a bot-hour', 2),
    Row('first_shot', 'first sight to first shot, s', 3),
    Row('shot_or_lost', 'first shot, lost ones too, s', 3),
    Row('aimed', 'first sight to within 2 deg, s', 3),
    Row('turn_rate', 'turn onto an enemy, deg/s', 1),
]
DETECTOR_ROWS = tuple(detect.GROUPS)
# The rows of botbrain_spectator.py by the names of its scores.
WATCHED_ROWS = {name: f'watched_{name}' for name in spectator.GROUPS}


# Reading games


TIME = r'L \d\d/\d\d/\d{4} - \d\d:\d\d:\d\d: '
PLAYER = r'".*<-?\d+><[^<>]*><(CT|TERRORIST)>"'
KILL = re.compile(TIME + PLAYER + ' killed ' + PLAYER + ' with "')
PLAYER_EVENT = re.compile(TIME + PLAYER + r' triggered "(\w+)"')
ROUND_WON = re.compile(TIME + r'Team "(CT|TERRORIST)" triggered "(\w+)" \(CT "\d+"\) \(T "\d+"\)')
ROUND_START = re.compile(TIME + 'World triggered "Round_Start"')
NAV_LINE = f'(?:{TIME})?bot_brain: '
NAV_ROUND = re.compile(NAV_LINE + r'round \S+ \d+ bots (\d+) lived ([\d.]+) s .*?\bdecisions (\d+)\b'
                       r'(?: lived-t ([\d.]+) s decisions-t (\d+)\b)?')
NAV_STUCK = re.compile(NAV_LINE + r'stuck \S+ \([^)]*\) (?:standing|pushing) ([\d.]+) s .*?\bstay (\d+)\b')
NAV_UNSTUCK = re.compile(NAV_LINE + r'unstuck \S+ \([^)]*\) stay (\d+) after ([\d.]+) s\b')
NAV_RATE = re.compile(NAV_LINE + r'settings .*\bdecision-rate ([\d.]+)(?: decision-rate-t ([\d.]+))?(?: |$)')
NAV_FULL = re.compile(NAV_LINE + 'log full$')
# The number of a bbot, its side and its skill, told when it joins and when it spawns with another, and a skill line
# that the game did not take.
NAV_SKILL = re.compile(NAV_LINE + r'skill \S+ (\d+) team (ct|t) (reaction \S+ settle \S+ preaim-cut \S+)$')
SKILL_REFUSED = re.compile(f'(?:{TIME})?' + r'(bbot_skill_\w+: .*; the built-in values apply)$')
# The log names those who come and go by a count of all who ever joined, not by the number above.
BOT_ENTERED = re.compile(TIME + r'".*<(\d+)><BOT><[^<>]*>" entered the game$')
BOT_LEFT = re.compile(TIME + r'".*<(\d+)><BOT><[^<>]*>" disconnected$')
# A bbot's settle is never below 0.1; learned bots without a skill, which ZBot drives, show this.
NO_SETTLE = ' settle 0 '
EVENTS = {
    'Planted_The_Bomb': 'planted',
    'Defused_The_Bomb': 'defused',
    'Touched_A_Hostage': 'touched',
    'Rescued_A_Hostage': 'rescued',
}
OUT_OF_TIME = ('Target_Saved', 'Hostages_Not_Rescued')
SIDES = {'CT': 'ct', 'TERRORIST': 't'}
SIDE_NAMES = {'ct': 'CTs', 't': 'terrorists'}


def read_log(text):
    """What a server's log tells of its game, counted from the first round's start on."""
    counts = dict.fromkeys(['rounds', 'planted', 'defused', 'touched', 'rescued', 'out_of_time', 'kills_ct', 'kills_t',
                            'won_ct', 'won_t', 'lived', 'decisions', 'stuck'], 0)
    counts['full'] = False
    # How often the counter-terrorists' model decides, and the terrorists'. Older logs tell only the slower one's, and
    # not which bots lived and decided: there it holds for all.
    counts['decision_rate'] = counts['decision_rate_t'] = DECISION_RATE
    counts['lived_t'], counts['decisions_t'], counts['by_side'] = 0, 0, False
    # How many bots played in each round that a line tells of.
    counts['bots'] = []
    # What bbots of each side played with: what they had at the lines that tell of rounds. As it joins, a bbot shows
    # the skill of another level until it spawns, and it spawns for a round before the line of the last one comes.
    counts['skills'] = {side: set() for side in SIDES.values()}
    counts['refused'] = []
    # The latest side and skill of each bbot, by its number; the number that the line before told of; and those of
    # the bots that joined, as the log counts them.
    latest, told, numbers = {}, None, {}
    # The seconds told so far of each stay that has not ended.
    stays = {}
    for line in text.split('\n'):
        line = line.rstrip('\r')
        # A bbot's skill comes right before the line that it entered.
        joining, told = told, None
        if match := NAV_ROUND.match(line):
            for side, skill in latest.values():
                counts['skills'][side].add(skill)
            counts['bots'].append(int(match[1]))
            counts['lived'] += float(match[2])
            counts['decisions'] += int(match[3])
            if match[4]:
                counts['by_side'] = True
                counts['lived_t'] += float(match[4])
                counts['decisions_t'] += int(match[5])
        elif match := NAV_STUCK.match(line):
            stays[match[2]] = float(match[1])
            counts['stuck'] += float(match[1])
        elif match := NAV_UNSTUCK.match(line):
            if match[1] in stays:
                counts['stuck'] += max(float(match[2]) - stays.pop(match[1]), 0.0)
        elif match := NAV_RATE.match(line):
            counts['decision_rate'] = float(match[1])
            counts['decision_rate_t'] = float(match[2] or match[1])
        elif NAV_FULL.match(line):
            counts['full'] = True
        elif match := NAV_SKILL.match(line):
            told = match[1]
            latest[told] = (match[2], match[3])
        elif match := BOT_ENTERED.match(line):
            numbers[match[1]] = joining
        elif match := BOT_LEFT.match(line):
            latest.pop(numbers.pop(match[1], None), None)
        elif match := SKILL_REFUSED.match(line):
            counts['refused'].append(match[1])
        elif ROUND_START.fullmatch(line):
            counts['rounds'] += 1
        elif not counts['rounds']:
            continue
        elif match := KILL.match(line):
            if match[1] != match[2]:
                counts['kills_' + SIDES[match[1]]] += 1
        elif match := ROUND_WON.fullmatch(line):
            counts['won_' + SIDES[match[1]]] += 1
            counts['out_of_time'] += match[2] in OUT_OF_TIME
        elif match := PLAYER_EVENT.fullmatch(line):
            if match[2] in EVENTS:
                counts[EVENTS[match[2]]] += 1
    return counts


def spins(run):
    """How often a view turns SPIN_DEGREES or more one way within SPIN_SECONDS in a run of rows.

    The next spin begins where the last was complete.
    """
    begins = run['time'].astype(np.float64)
    ends = np.append(begins[1:], begins[-1] + detect.PLAY_SPACING)
    turns = run['yawRate'] * (ends - begins)
    turned = np.concatenate([[0.0], np.cumsum(turns)])
    rows = np.arange(len(run))
    count = 0
    for side in (-1.0, 1.0):
        # A turn that begins at a row lasts until a row that turns back, or the second is over.
        back = np.append(np.flatnonzero(turns * side < 0.0), len(run))
        stops = np.minimum(np.searchsorted(ends, begins + SPIN_SECONDS, 'right'), back[np.searchsorted(back, rows)])
        whole = side * (turned[np.maximum(stops, rows)] - turned[rows]) >= SPIN_DEGREES
        free = 0
        for start in np.flatnonzero(whole):
            if start >= free:
                count += 1
                free = start + 1 + int(np.argmax(side * (turned[start + 1:] - turned[start]) >= SPIN_DEGREES))
    return count


def first_sights(run):
    """The first row of each first sight of an enemy in a run of rows, and the row after which he is in view no more.

    A first sight is the first row with an enemy in view after UNSEEN_SECONDS without one.
    """
    times = run['time'].astype(np.float64)
    in_view = run['enemyInView'] > 0.0
    changes = np.flatnonzero(np.diff(in_view)) + 1
    # From one change to the next.
    for index, begin in enumerate(changes):
        unseen_from = changes[index - 1] if index else 0
        if in_view[begin] and times[begin] - times[unseen_from] >= UNSEEN_SECONDS:
            yield begin, changes[index + 1] if index + 1 < len(changes) else len(run)


class Followed(NamedTuple):
    """For how many seconds something was followed, and whether until it ended: until a shot, or a turn's end."""

    seconds: float
    ended: bool


def first_shots(run):
    """The wait from each first sight of an enemy in a run of rows for an attack, for as long as he stays in view."""
    times = run['time'].astype(np.float64)
    attacks = (run['buttons'].astype(np.int64) & ATTACK_BIT) != 0
    waits = []
    for begin, end in first_sights(run):
        shots = np.flatnonzero(attacks[begin:end])
        last = begin + shots[0] if len(shots) else end - 1
        waits.append(Followed(float(times[last] - times[begin]), len(shots) > 0))
    return waits


def turned(degrees):
    """The shorter way round."""
    return np.remainder(degrees + 180.0, 360.0) - 180.0


def first_within(times, yaw, pitch, degrees):
    """When an enemy first was within so many degrees of the crosshair, None if never.

    From one row to the next he goes straight and evenly, so he may be there between two that are both further off.
    """
    if math.hypot(yaw[0], pitch[0]) <= degrees:
        return float(times[0])
    aside, up = turned(np.diff(yaw)), np.diff(pitch)
    # Where the way leads round behind the back, it ends at the next row's angle a full turn on.
    yaw = yaw[:-1] + 360.0 * np.round((np.diff(yaw) - aside) / 360.0)
    # Where the way crosses the circle: a share of it at which square * share^2 + 2 * along * share + outside is 0.
    square = aside ** 2 + up ** 2
    along = yaw * aside + pitch[:-1] * up
    outside = yaw ** 2 + pitch[:-1] ** 2 - degrees ** 2
    root = along ** 2 - square * outside
    meets = (along < 0.0) & (root >= 0.0)
    shares = np.full(len(aside), np.inf)
    shares[meets] = (-along[meets] - np.sqrt(root[meets])) / square[meets]
    crossed = np.flatnonzero(shares <= 1.0 + ROUNDING)
    if not len(crossed):
        return None
    row = crossed[0]
    return float(times[row] + shares[row] * (times[row + 1] - times[row]))


def turns_onto_enemies(run):
    """The turns onto enemies in a run of rows: from first sight, and from LEAST_TURN_DEGREES off where one came so far.

    A turn is followed while the bot has a clear line to the enemy, also outside its view, until his head is within
    ON_ENEMY_DEGREES of the crosshair. When he dies or goes behind something, or the bot dies, before that, it is not
    known how long it would have taken: it has not ended.
    """
    times = run['time'].astype(np.float64)
    yaw = run['enemyYaw'].astype(np.float64) * YAW_SCALE
    pitch = run['enemyPitch'].astype(np.float64) * PITCH_SCALE
    distance = run['enemyDistance'].astype(np.float64) * DISTANCE_SCALE
    off = np.hypot(yaw, pitch)
    # How far he went as the bot sees it, from each row to the next: the record does not name him, and when he dies
    # it goes on with another in sight.
    seconds = np.diff(times)
    aside = turned(np.diff(yaw) + run['yawRate'][:-1] * seconds)
    way = np.hypot(np.diff(distance), np.radians(aside) * np.minimum(distance[:-1], distance[1:]))
    lost = np.append((run['enemyVisible'][1:] <= 0.0) | (way > SAME_ENEMY_SPEED * seconds), True)
    whole, last_part = [], []
    for begin, _ in first_sights(run):
        if not LEAST_TURN_DEGREES <= off[begin] <= MOST_TURN_DEGREES:
            continue
        followed = slice(begin, begin + int(np.argmax(lost[begin:])) + 1)
        near, on_enemy = (first_within(times[followed], yaw[followed], pitch[followed], degrees)
                          for degrees in (LEAST_TURN_DEGREES, ON_ENEMY_DEGREES))
        ended = on_enemy is not None
        stop = on_enemy if ended else float(times[followed][-1])
        whole.append(Followed(stop - float(times[begin]), ended))
        if near is not None:
            last_part.append(Followed(stop - near, ended))
    return whole, last_part


def mean_seconds(followed):
    """The mean time until the end of what was followed, none counting for more than LONGEST_SECONDS.

    One that was lost counts among those under way for as long as it was followed, and after that is taken to have
    gone on as they did (Kaplan and Meier's estimate). Leaving it out would let those count that were quick
    enough to end, and a slow bot look fast.
    """
    under_way, share, mean, last = len(followed), 1.0, 0.0, 0.0
    for seconds, ended in sorted(followed, key=lambda each: (each[0], not each[1])):
        if seconds > LONGEST_SECONDS:
            break
        if ended:
            mean += share * (seconds - last)
            share *= 1.0 - 1.0 / under_way
            last = seconds
        under_way -= 1
    return mean + share * (LONGEST_SECONDS - last)


def play_values(rows):
    """The rows of the table that a play record gives, without its first seconds, as the detector takes it."""
    rows = detect.after_start(rows)
    alive = len(rows) * detect.PLAY_SPACING
    runs = detect.runs(rows)
    waits = [wait for run in runs for wait in first_shots(run)]
    shots = [wait.seconds for wait in waits if wait.ended]
    whole, last_part = [], []
    for run in runs:
        of_run, last_part_of_run = turns_onto_enemies(run)
        whole += of_run
        last_part += last_part_of_run
    return {
        'standing': (int((rows['speed'] < STANDING_SPEED).sum()), len(rows)),
        'walked': (float(rows['speed'].astype(np.float64).sum()) * detect.PLAY_SPACING, alive / SECONDS_PER_MINUTE),
        'spins': (sum(map(spins, runs)), alive / SECONDS_PER_HOUR),
        'first_shot': (statistics.median(shots), 1) if shots else (0.0, 0),
        'shot_or_lost': (mean_seconds(waits), 1) if waits else (0.0, 0),
        'aimed': (mean_seconds(whole), 1) if whole else (0.0, 0),
        'turn_rate': (LEAST_TURN_DEGREES - ON_ENEMY_DEGREES, mean_seconds(last_part)) if last_part else (0.0, 0),
    }


def log_values(counts, game):
    """The rows of the table that a server's log and the game's own file give."""
    rounds = counts['rounds']
    return {
        'planted': (counts['planted'], rounds),
        'defused': (counts['defused'], counts['planted']),
        'out_of_time': (counts['out_of_time'], rounds),
        'touched': (counts['touched'], rounds),
        'rescued': (counts['rescued'], rounds),
        'stuck': (counts['stuck'], counts['lived'] / SECONDS_PER_MINUTE),
        'kills_ct': (counts['kills_ct'], rounds),
        'kills_t': (counts['kills_t'], rounds),
        'won_ct': (counts['won_ct'], rounds),
        'won_t': (counts['won_t'], rounds),
        'cpu': (game['cpu_seconds'], game['game_seconds']),
    }


def check_record(path, map_name, counts, game_seconds):
    """The rows of a play record, or ValueError if it does not cover its game: the server tells of no failed write."""
    if not path.is_file():
        raise ValueError('no play record')
    recorded, rows = detect.read_play(path)
    if recorded != map_name.lower():
        raise ValueError(f'the play record is of {recorded}')
    if not len(rows):
        raise ValueError('the play record is empty')
    first, last = float(rows['time'].min()), float(rows['time'].max())
    if first > RECORD_SLACK_SECONDS or last < game_seconds - RECORD_SLACK_SECONDS:
        raise ValueError(f'the play record goes from {first:.0f} to {last:.0f} s of {game_seconds:.0f} s')
    recorded_seconds = len(rows) * detect.PLAY_SPACING
    if recorded_seconds < LEAST_RECORDED_SHARE * counts['lived']:
        raise ValueError(f'the play record holds {recorded_seconds:.0f} s of the {counts["lived"]:.0f} s that its bots '
                         'lived')
    # LEAST_RECORDED_SHARE alone would let one of ten bots be missing.
    recorded_bots, bots = len(np.unique(rows['entity'])), max(counts['bots'])
    if recorded_bots < bots:
        raise ValueError(f'the play record holds {recorded_bots} of {bots} bots')
    return rows


def plays_bbots(game):
    """Whether bbots were asked for, in any case, as the game takes it."""
    return game['settings'].get('bot_type', '').lower() == 'bbot'


def check_bbots(counts):
    """ValueError if bbots did not play as asked: a game module may not know them, or not take a skill line."""
    if counts['refused']:
        raise ValueError(f'a skill was refused: {counts["refused"][0]}')
    skills = {name: counts['skills'][side] for side, name in SIDE_NAMES.items()}
    for what, sides in (('no skill', [name for name, shown in skills.items() if not shown]),
                        ('settle 0', [name for name, shown in skills.items()
                                      if any(NO_SETTLE in skill for skill in shown)])):
        if sides:
            raise ValueError(f'its log tells {what} of its {" and ".join(sides)}: they were no bbots')


def read_game_file(folder, name):
    """What run wrote of a finished game."""
    try:
        game = json.loads((folder / f'{name}.json').read_text(encoding='utf-8'))
        if game['version'] != GAME_VERSION:
            raise ValueError(f'version {game["version"]}, this tool reads {GAME_VERSION}')
        missing = [key for key in GAME_KEYS if key not in game]
        if missing:
            raise ValueError('no ' + ', '.join(missing))
        return game
    except (KeyError, TypeError, ValueError) as error:
        raise ValueError(f'{name}.json is damaged: {error}') from error


def check_speed(counts):
    """ValueError when the bots of a side decided too seldom for their model."""
    lived, decisions = counts['lived'], counts['decisions']
    sides = [('', lived, decisions, counts['decision_rate'])]
    if counts['by_side']:
        lived_t, decisions_t = counts['lived_t'], counts['decisions_t']
        sides = [(' by the CTs', lived - lived_t, decisions - decisions_t, counts['decision_rate']),
                 (' by the terrorists', lived_t, decisions_t, counts['decision_rate_t'])]
    for side, seconds, made, rate in sides:
        if seconds > 0 and made / seconds < LEAST_DECISION_SHARE * rate:
            raise ValueError(f'the server was too slow, {made / seconds:.1f} decisions a second{side}')


def read_game(folder, name, zbot):
    """One game: its name, map, setup and values by row. ValueError if it does not count."""
    game = read_game_file(folder, name)
    map_name, asked, played = game['map'], game['minutes'] * SECONDS_PER_MINUTE, game['game_seconds']
    if played < asked:
        raise ValueError(f'shorter than asked: {played:.0f} of {asked:.0f} s')
    counts = read_log((folder / f'{name}.log').read_text(encoding='utf-8', errors='replace'))
    if not counts['rounds']:
        raise ValueError('no round began')
    bbots = plays_bbots(game)
    if bbots:
        check_bbots(counts)
    values = log_values(counts, game)
    if not zbot:
        if not counts['lived']:
            raise ValueError('no learned bots in its log')
        check_speed(counts)
        if counts['full']:
            raise ValueError('its log of navigation was full before the end')
        # Bots still join in the first round.
        bots, asked_bots = min(counts['bots'][1:] or counts['bots']), int(game['settings']['bot_quota'])
        if bots < asked_bots:
            raise ValueError(f'only {bots} of {asked_bots} bots played in a round')
        values.update(play_values(check_record(folder / f'{name}.bbplay', map_name, counts, played)))
    rows = [row for row in ROWS if row.key in values and map_name.startswith(row.maps) and (row.zbot or not zbot)]
    return {'name': name, 'map': map_name, 'setup': {key: game[key] for key in SETUP_KEYS},
            'values': {row.key: list(values[row.key]) for row in rows},
            **({'skills': {side: sorted(shown) for side, shown in counts['skills'].items()}} if bbots else {})}


def game_names(folder):
    """The names of the finished games in a folder, by map and number, and of those not finished."""
    def order(name):
        match = GAME_NAME.fullmatch(name)
        return match['map'], int(match['number'])

    finished = {path.stem for path in folder.glob('*.json') if GAME_NAME.fullmatch(path.stem)}
    begun = {path.stem for pattern in ('*.log', '*' + PART) for path in folder.glob(pattern)
             if GAME_NAME.fullmatch(path.stem)}
    return sorted(finished, key=order), sorted(begun - finished, key=order)


# Counting sets of games


class Measure(NamedTuple):
    value: float
    # Two standard errors, None when there are too few games to tell.
    error: Optional[float]


def ratio(maps):
    """What the games of all these maps together have for each unit, given (number, units) of each game by map.

    The error is from the spread between the games of each map, for one map as navtool summary counts it.
    """
    total = sum(units for games in maps for _, units in games)
    if not total > 0.0:
        return None
    value = sum(number for games in maps for number, _ in games) / total
    if any(len(games) < LEAST_GAMES for games in maps):
        return Measure(value, None)
    squares = 0.0
    for games in maps:
        off = [number - value * units for number, units in games]
        mean = sum(off) / len(off)
        squares += sum((each - mean) ** 2 for each in off) * len(off) / (len(off) - 1.0)
    return Measure(value, ERRORS * math.sqrt(squares) / total)


def mean_of(measures):
    """The mean over maps, each counting alike; its error is that of the maps' own, not how they differ."""
    errors = [measure.error for measure in measures]
    return Measure(sum(measure.value for measure in measures) / len(measures),
                   None if None in errors else math.hypot(*errors) / len(errors))


def by_map(row, report):
    """The (number, units) that each game of a report has for a row, by map, without maps that have none."""
    maps = {}
    for game in report['games']:
        if row.key in game['values']:
            maps.setdefault(game['map'], []).append(tuple(game['values'][row.key]))
    return {name: games for name, games in maps.items() if sum(units for _, units in games) > 0.0}


def counted_maps(row, names):
    """The maps that a row's mean is over: hostage maps are for the hostages alone, unless there are no others."""
    if row.maps == HOSTAGE_MAPS:
        return names
    return [name for name in names if not name.startswith(HOSTAGE_MAPS)] or names


def over_maps(row, maps, names):
    """A row's Measure over these maps, None without any."""
    if not names:
        return None
    if row.pooled:
        return ratio([maps[name] for name in names])
    return mean_of([ratio([maps[name]]) for name in names])


def difference(new, old):
    error = None if new.error is None or old.error is None else math.hypot(new.error, old.error)
    return Measure(new.value - old.value, error)


def verdict(row, new, old, zbot=False):
    """'ok', 'worse' or 'unclear': whether a row keeps its limit against the baseline, as docs/bot-brain.md tells."""
    change = difference(new, old)
    if change.error is None:
        return 'unclear'
    within = abs(change.value) <= change.error + ROUNDING
    if zbot:
        return 'ok' if within else 'worse'
    if not row.worse:
        return 'ok' if within else 'unclear'
    if row.may_not_fall and new.value < FALLEN_SHARE * old.value:
        return 'worse'
    loss = row.worse * change.value
    if row.limit is not None:
        if loss <= row.limit + ROUNDING:
            return 'ok'
        return 'unclear' if within else 'worse'
    if loss > change.error + ROUNDING:
        return 'worse'
    if row.must_be_steady and change.error > STEADY_SHARE * old.value + ROUNDING:
        return 'unclear'
    return 'ok'


# Printing


LABEL_WIDTH = 32
CELL_WIDTH = 19


def shown(row, measure, signed=False):
    if measure is None:
        return '-'
    error = '?' if measure.error is None else f'{row.scale * measure.error:.{row.digits}f}'
    return f'{row.scale * measure.value:{"+" if signed else ""}.{row.digits}f}{row.unit} +- {error}'


def map_order(names):
    """Bomb maps first, so that STOCK_MAP stands beside the mean."""
    return sorted(names, key=lambda name: (not name.startswith(BOMB_MAPS), name != STOCK_MAP, name))


def table_text(report):
    """The table of one set of games: a column for the mean over the maps and one for each."""
    names = map_order({game['map'] for game in report['games']})
    counts = [sum(game['map'] == name for game in report['games']) for name in names]
    lines = [f'{"":{LABEL_WIDTH}}' + ''.join(f'{text:>{CELL_WIDTH}}' for text in ['mean', *names]),
             f'{"games":{LABEL_WIDTH}}' + ''.join(f'{count:>{CELL_WIDTH}}' for count in [sum(counts), *counts])]
    for row in ROWS:
        maps = by_map(row, report)
        if (row.zbot or not report['zbot']) and (row.judged or maps):
            cells = [shown(row, over_maps(row, maps, counted_maps(row, map_order(maps))))]
            cells += [shown(row, ratio([maps[name]]) if name in maps else None) for name in names]
            lines.append(f'{row.label:{LABEL_WIDTH}}' + ''.join(f'{cell:>{CELL_WIDTH}}' for cell in cells))
    return '\n'.join(lines) + '\n'


def comparison_text(new, old):
    """Two sets of games: the mean over the maps that both have, with verdicts, and each of those maps."""
    names = map_order({game['map'] for game in new['games']} & {game['map'] for game in old['games']})
    if not names:
        raise ValueError('the two sets have no map in common')
    lines = []

    def heading(title):
        lines.append(f'{title:{LABEL_WIDTH}}' + ''.join(f'{text:>{CELL_WIDTH}}' for text in
                                                        ('these', 'against', 'change')))

    def add(label, row, first, second, judged=False):
        line = f'{label:{LABEL_WIDTH}}{shown(row, first):>{CELL_WIDTH}}{shown(row, second):>{CELL_WIDTH}}'
        if first and second:
            line += f'{shown(row, difference(first, second), signed=True):>{CELL_WIDTH}}'
            line += '   ' + verdict(row, first, second, new['zbot']) if judged else ''
        elif judged and (first or second):
            line += f'{"-":>{CELL_WIDTH}}   unclear'
        lines.append(line)

    rows = [(row, by_map(row, new), by_map(row, old)) for row in ROWS if row.zbot or not new['zbot']]
    rows = [(row, first, second) for row, first, second in rows if row.judged or first or second]
    heading('mean over the maps')
    for row, first, second in rows:
        common = counted_maps(row, [name for name in names if name in first and name in second])
        if common:
            add(row.label, row, over_maps(row, first, common), over_maps(row, second, common), judged=row.judged)
        else:
            # What only one of the sets has.
            sides = [over_maps(row, maps, counted_maps(row, [name for name in names if name in maps]))
                     for maps in (first, second)]
            add(row.label, row, *sides, judged=row.judged)
        if row.key in DETECTOR_ROWS and STOCK_MAP in common:
            add(f'  on {STOCK_MAP}', row, ratio([first[STOCK_MAP]]), ratio([second[STOCK_MAP]]), judged=True)
    for name in names:
        lines.append('')
        heading(f'{name}, ' + ' against '.join(str(sum(game['map'] == name for game in report['games']))
                                                for report in (new, old)) + ' games')
        for row, first, second in rows:
            sides = [ratio([maps[name]]) if name in maps else None for maps in (first, second)]
            if any(sides):
                add(row.label, row, *sides)
    return '\n'.join(lines) + '\n'


def setup_values(report):
    """Every value that games of a report have for each part of their setup."""
    values = {}
    for game in report['games']:
        setup = {key: value for key, value in game['setup'].items() if not isinstance(value, dict)}
        setup.update(game['setup']['settings'])
        setup.update({name: checksum[:CHECKSUM_DIGITS] for name, checksum in game['setup']['files'].items()})
        for key, value in setup.items():
            values.setdefault(key, set()).add(str(value))
    return values


def watched_notes(report, against):
    """What a reader must know of the rows "watched by", if there are any."""
    lines = []
    for label, each in (('', report), ('against: ', against)):
        games = [game for game in each['games'] if WATCHED_ROWS['movement'] in game['values']] if each else []
        timescales = {game['setup']['timescale'] for game in games} - {PEOPLES_TIMESCALE}
        if games and not lines:
            lines.append("watched by turning: the people's angles hold the kick of the weapon and the bots' do not, "
                         'which alone gives 0.52')
        if timescales:
            lines.append(f'{label}warning: the rows "watched by" hold games at timescale '
                         + ' and '.join(f'{timescale:g}' for timescale in sorted(timescales))
                         + ', people play at 1: whole games of de_dust2 scored alike at 4 and 1, others were not '
                         'compared')
    return lines


def notes(report, against=None):
    """What a reader must know of the sets: games left out, what the detector's rows cover, and other setups."""
    lines = []
    for label, each in (('', report), ('against: ', against)):
        if each is None:
            continue
        lines += [f'{label}left out: {left["game"]}: {left["why"]}' for left in each['left_out']]
        lines += [f'{label}no detector score: {left["game"]}: {left["why"]}' for left in each['unscored']]
        lines += [f'{label}warning: games of one set differ: {key} ' + ' and '.join(sorted(values))
                  for key, values in setup_values(each).items() if len(values) > 1]
    if against is not None:
        first, second = setup_values(report), setup_values(against)
        # A checksum that only one set has is of another map, or of a file that the other's tool did not look at.
        settings = {name for each in (report, against) for game in each['games'] for name in game['setup']['settings']}
        lines += [f'the sets differ: {key} ' + ' against '.join(' and '.join(sorted(each.get(key, {NOT_SET})))
                                                                for each in (first, second))
                  for key in {**first, **second} if first.get(key) != second.get(key)
                  and (key in settings or (key in first and key in second))]
        for label, those, others in (('these', report, against), ('those against them', against, report)):
            only = {game['map'] for game in those['games']} - {game['map'] for game in others['games']}
            lines += [f'not compared: only {label} have {name}' for name in map_order(only)]
        for key, tool in (('detector', detect), ('spectator', spectator)):
            versions = {each[key] for each in (report, against) if each.get(key)}
            if len(versions) > 1:
                lines.append(f'warning: the sets were scored by different versions of {Path(tool.__file__).name}')
    if not report['zbot']:
        covered = {game['map'] for each in (report, against) if each for game in each['games']
                   if DETECTOR_ROWS[0] in game['values']}
        for each in (report, against) if against else ():
            covered &= {game['map'] for game in each['games'] if DETECTOR_ROWS[0] in game['values']}
        lines.append('the detector\'s rows ("told by") cover ' + (', '.join(map_order(covered)) or 'no map')
                     + f'; people: {report["people"]}')
    lines += watched_notes(report, against)
    lines.append(f'+-: two standard errors, from the spread between games; ? with fewer than {LEAST_GAMES} on a map')
    return lines


# Reporting


@contextlib.contextmanager
def analysis_lock(log):
    """Holds the lock that lets only one analysis run on this machine."""
    ANALYSIS_LOCK.parent.mkdir(parents=True, exist_ok=True)
    waits = False
    while True:
        try:
            ANALYSIS_LOCK.mkdir()
            break
        except FileExistsError:
            if not waits:
                log(f'waiting for another analysis, which holds {ANALYSIS_LOCK}')
            waits = True
            time.sleep(LOCK_POLL_SECONDS)
    try:
        yield
    finally:
        ANALYSIS_LOCK.rmdir()


def read_report(folder, zbot):
    """The report of a folder of games that others are compared with."""
    path = folder / REPORT_FILE
    if not path.is_file():
        raise ValueError(f'{folder} has no {REPORT_FILE}: report on it first')
    try:
        report = json.loads(path.read_text(encoding='utf-8'))
        version, known = report['version'], {game['name'] for game in report['games']}
        known |= {left['game'] for left in report['left_out'] if left['why'] != NOT_FINISHED}
        kind, _, _, _ = report['zbot'], report['people'], report['detector'], report['unscored']
    except (KeyError, TypeError, ValueError) as error:
        raise ValueError(f'{path}: not a report: {error!r}') from error
    if version != REPORT_VERSION:
        raise ValueError(f'{path}: a report of version {version}, this tool reads {REPORT_VERSION}: report on it again')
    if kind != zbot:
        raise ValueError(f'{path}: a report ' + ('with' if kind else 'without') + ' --zbot')
    finished, _ = game_names(folder)
    if known != set(finished):
        raise ValueError(f'{path}: {folder} has other games by now: report on it again')
    return report


def read_games(folder, zbot, log):
    """The games of a folder that count, and why the others do not."""
    finished, unfinished = game_names(folder)
    left_out = [{'game': name, 'why': NOT_FINISHED} for name in unfinished]
    games = []
    for name in finished:
        try:
            games.append(read_game(folder, name, zbot))
        except (OSError, ValueError) as error:
            left_out.append({'game': name, 'why': str(error)})
    for left in left_out:
        log(f'{left["game"]}: left out: {left["why"]}')
    if not games:
        raise ValueError(f'{folder}: no game that counts')
    return games, left_out


def make_report(folder, people, zbot, log):
    """Reads and scores every game of a folder; what cannot count is named in the report instead."""
    games, left_out = read_games(folder, zbot, log)
    unscored = []
    watched = []
    if not zbot:
        scored = {}
        for game in games:
            if game['map'].lower() in people['maps']:
                scored[str(folder / f'{game["name"]}.bbplay')] = game
        for name in map_order({game['map'] for game in games if game not in scored.values()}):
            unscored.append({'game': name, 'why': 'no people to compare with'})
            log(f'{name}: no people to compare with, it gets no detector score')
        result = detect.score_games(people, list(scored), log=log, warn=log)
        for scores in result['games']:
            values = {name: [scores[name], 1] for name in DETECTOR_ROWS}
            scored[scores['play']]['values'].update(values)
        unscored += [{'game': scored[left['play']]['name'], 'why': left['why']} for left in result['left_out']]
        watched = [play for play, game in scored.items() if detect.WATCHED in people['maps'][game['map'].lower()]]
        if watched:
            result = spectator.score_games(people, watched, log=lambda line: log(f'{AS_SEEN}{line}'), warn=log)
            for scores in result['games']:
                values = {row: [scores[name], 1] for name, row in WATCHED_ROWS.items()}
                scored[scores['play']]['values'].update(values)
            unscored += [{'game': scored[left['play']]['name'], 'why': AS_SEEN + left['why']}
                         for left in result['left_out']]
    return {
        'version': REPORT_VERSION,
        'zbot': zbot,
        'people': None if zbot else people['digest'],
        'detector': None if zbot else checksum_of(Path(detect.__file__)),
        # Only with what it scored.
        **({'spectator': checksum_of(Path(spectator.__file__))} if watched else {}),
        'games': games,
        'left_out': left_out,
        'unscored': unscored,
    }


def write_json(path, document):
    """Writes a file that is there whole or not at all."""
    part = path.with_name(path.name + PART)
    part.write_text(json.dumps(document, indent=2) + '\n', encoding='utf-8')
    part.replace(path)


def report_command(arguments, log):
    folder = Path(arguments.folder)
    if not folder.is_dir():
        raise ValueError(f'{folder}: no such folder')
    if arguments.zbot == bool(arguments.people):
        raise ValueError('give either --people or --zbot')
    people = None if arguments.zbot else detect.read_people(arguments.people)
    # Before the scoring, which takes minutes.
    against = read_report(Path(arguments.against), arguments.zbot) if arguments.against else None
    if against and people and against['people'] != people['digest']:
        raise ValueError(f'{arguments.against} was scored against other people, {against["people"]}, not '
                         f'{people["digest"]}: report on it again with these')
    with contextlib.nullcontext() if arguments.zbot else analysis_lock(log):
        report = make_report(folder, people, arguments.zbot, log)
    write_json(folder / REPORT_FILE, report)
    print(comparison_text(report, against) if against else table_text(report))
    print('\n'.join(notes(report, against)))


# Two levels against each other


# Which level the CTs play, and which the terrorists.
LEVEL_SETTINGS = ('bot_difficulty', 'bot_difficulty_t')
LEVEL_SIDES = ('kills_ct', 'kills_t')


def levels_of(game):
    """The levels of a game's CTs and terrorists. ValueError unless its settings say both."""
    settings = game['setup']['settings']
    if not plays_bbots(game['setup']):
        raise ValueError(f'{game["name"]} was not played with bot_type bbot: only bbots have a level for each side')
    for setting in LEVEL_SETTINGS:
        if not re.fullmatch('[0-3]', settings.get(setting, '')):
            raise ValueError(f'{game["name"]} was not played with {setting} at 0, 1, 2 or 3')
    return tuple(int(settings[setting]) for setting in LEVEL_SETTINGS)


def differing_parts(games):
    """The names of the settings and files that were not the same in all these games, but for the levels.

    The commits are those of the tool and the engine: the files' checksums tell what played.
    """
    setups = [{**{key: game['setup'][key] for key in ('minutes', 'timescale')}, **game['setup']['settings'],
               **game['setup']['files']} for game in games]
    differs = []
    for key in dict.fromkeys(key for setup in setups for key in setup if key not in LEVEL_SETTINGS):
        # The files of a map are in the games on it alone.
        values = {str(setup.get(key, NOT_SET)) for game, setup in zip(games, setups)
                  if not key.startswith(MAP_FILES) or key.startswith(f'{MAP_FILES}{game["map"]}.')}
        if key in LATER_FILES:
            values.discard(NOT_SET)
        if len(values) > 1:
            differs.append(key)
    return differs


def levels_that_changed_sides(first, second):
    """The levels of the CTs and terrorists of the first games. ValueError unless they changed sides in the second
    games, nothing else changed, and the bots played differently."""
    levels = {levels_of(game) for game in first}
    if len(levels) > 1 or {levels_of(game)[::-1] for game in second} != levels:
        raise ValueError('the levels did not change sides from the one folder to the other')
    only, = levels
    if only[0] == only[1]:
        raise ValueError('one level alone played on both sides')
    differs = differing_parts(first + second)
    if differs:
        raise ValueError(f'the games differ in more than the sides of the levels: {", ".join(differs)}')
    # What the bots of each level had by the log. A bot has the same variation in every game, so where both sides
    # play one level, what a bot shows on one side in one game it shows on the other in another.
    played = {level: set() for level in only}
    for game in first + second:
        for level, side in zip(levels_of(game), SIDE_NAMES):
            played[level].update(game['skills'][side])
    both = sorted(set.intersection(*played.values()))
    if both:
        raise ValueError(f'the levels are not those asked for: both levels played with {both[0]}')
    return only


def share_command(arguments, log):
    """Prints the share of all kills that the lower of two levels had in two sets of games, changing sides."""
    folders = [Path(folder) for folder in arguments.folders]
    sets, lines = [], []
    for folder in folders:
        if not folder.is_dir():
            raise ValueError(f'{folder}: no such folder')
        games, left_out = read_games(folder, False, log)
        lines += [f'left out: {folder.name}/{left["game"]}: {left["why"]}' for left in left_out]
        maps = {}
        for game in games:
            maps.setdefault(game['map'], []).append(game)
        sets.append(maps)
    names = map_order(set(sets[0]) & set(sets[1]))
    if not names:
        raise ValueError('the two sets have no map in common')
    for name in map_order({*sets[0], *sets[1]}):
        # With more games on one side, the better side of a map would count for the level that had it.
        count = min(len(maps.get(name, [])) for maps in sets)
        for folder, maps in zip(folders, sets):
            lines += [f'not counted: {folder.name}/{game["name"]}: the other folder has fewer games of its map'
                      for game in maps.get(name, [])[count:]]
            maps[name] = maps.get(name, [])[:count]
    levels = levels_that_changed_sides(*([game for name in names for game in maps[name]] for maps in sets))
    lower, higher = sorted(levels)
    # The lower level's side in the first folder is the higher one's in the second.
    lower_sides = [LEVEL_SIDES[levels.index(level)] for level in (lower, higher)]
    # The (kills of the lower level, all kills) of each game, by its side and map.
    kills = {side: {name: [(game['values'][side][0], sum(game['values'][each][0] for each in LEVEL_SIDES))
                           for game in maps[name]] for name in names}
             for side, maps in zip(lower_sides, sets)}

    print(f'bot_difficulty {lower} against {higher}, changing sides')
    counts = [2 * len(sets[0][name]) for name in names]
    print(f'{"":{LABEL_WIDTH}}' + ''.join(f'{text:>{CELL_WIDTH}}' for text in ['all maps', *names]))
    print(f'{"games":{LABEL_WIDTH}}' + ''.join(f'{count:>{CELL_WIDTH}}' for count in [sum(counts), *counts]))
    for label, sides in ((f'kills of level {lower}', LEVEL_SIDES), ('  as terrorists', ('kills_t',)),
                         ('  as CTs', ('kills_ct',))):
        row = Row('share', label, 1, 100.0, '%')
        cells = [shown(row, ratio([kills[side][name] for side in sides for name in each]))
                 for each in (names, *([name] for name in names))]
        print(f'{label:{LABEL_WIDTH}}' + ''.join(f'{cell:>{CELL_WIDTH}}' for cell in cells))
    lines.append(f'+-: two standard errors, from the spread between games; ? with fewer than {LEAST_GAMES} of a side '
                 'on a map')
    print('\n' + '\n'.join(lines))


# Playing games


class NotStarted(Exception):
    """No server starts, or none may, so that further games need not be tried."""


class PortTaken(Exception):
    """Another program has the port."""


class Broken(Exception):
    """A game that a server began and did not finish."""


class Stopped(Exception):
    """The run ends early."""


def checksum_of(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def port_is_free(port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.bind(('', port))
        except OSError:
            return False
    return True


def commit_of(repository):
    """The commit of a checkout, with a + when files differ from it; None without git."""
    try:
        commit, changes = (subprocess.run(['git', '-C', str(repository), *command], capture_output=True, text=True,
                                          check=True).stdout.strip()
                           for command in (['rev-parse', 'HEAD'], ['status', '--porcelain', '--untracked-files=no']))
    except (OSError, subprocess.CalledProcessError):
        return None
    return commit + ('+' if changes else '')


def differing_files(files, game_files):
    """The names whose checksums in the server folder and in a finished game differ, also those that one of them lacks.

    Not LATER_FILES that the game lacks: its run may not have looked.
    """
    return [name for name in sorted({*files, *game_files}) if files.get(name) != game_files.get(name)
            and (name in game_files or name not in LATER_FILES)]


def played_files(game_folder, map_name):
    """The checksums of what decides how bots play: the server, the game's modules, the models, the map's files and
    LATER_FILES.

    Of the server's own folder these are hlds and every library, a client's too.
    """
    checksums = {}
    for folder, patterns in ((game_folder.parent, ('hlds', '*.dylib', '*.so', '*.so.*')),
                             (game_folder, ('dlls/*', 'botbrain/*', f'maps/{map_name}.*', *LATER_FILES))):
        paths = {path for pattern in patterns for path in folder.glob(pattern) if path.is_file()}
        checksums.update({path.relative_to(folder).as_posix(): checksum_of(path) for path in sorted(paths)})
    return checksums


class Server:
    """A dedicated server that this run started."""

    def __init__(self, folder, port, config, map_name, timescale, log_path):
        command = ['./hlds', '-console', '-game', 'cstrike', '-port', str(port), '+sv_lan', '1', '-insecure',
                   '+maxplayers', str(MAX_PLAYERS), '-timescale', f'{timescale:g}', '+servercfgfile', config,
                   '+map', map_name]
        environment = dict(os.environ, SteamAppId=STEAM_APP_ID, SteamGameId=STEAM_APP_ID)
        with open(log_path, 'wb') as output:
            self.process = subprocess.Popen(command, cwd=folder, env=environment, stdin=subprocess.PIPE, stdout=output,
                                            stderr=subprocess.STDOUT)
        self.log = open(log_path, 'rb')
        self.line = b''
        self.cpu_seconds = None

    def running(self):
        """Whether the server still runs; once it does not, cpu_seconds is what it used."""
        if self.cpu_seconds is None:
            # Not poll(), which would lose the usage.
            pid, status, usage = os.wait4(self.process.pid, os.WNOHANG)
            if pid:
                self.process.returncode = os.waitstatus_to_exitcode(status)
                self.cpu_seconds = usage.ru_utime + usage.ru_stime
        return self.cpu_seconds is None

    def lines(self):
        """The whole lines that came since the last call."""
        *lines, self.line = (self.line + self.log.read()).split(b'\n')
        return [line.decode('utf-8', 'replace').rstrip('\r') for line in lines]

    def send(self, command):
        with contextlib.suppress(OSError):
            self.process.stdin.write(command.encode() + b'\n')
            self.process.stdin.flush()

    def exits_within(self, seconds):
        deadline = time.monotonic() + seconds
        while self.running() and time.monotonic() < deadline:
            time.sleep(min(POLL_SECONDS, 0.1))
        return not self.running()

    def stop(self):
        """Ends the server, by its console if it listens."""
        self.send('quit')
        for end in (signal.SIGTERM, signal.SIGKILL):
            if self.exits_within(STOP_SECONDS):
                break
            # Not by Popen, which would first take the status that running() waits for. Until that is taken, the
            # process keeps its number, even when it has ended, so this neither fails nor reaches another.
            os.kill(self.process.pid, end)
        while self.running():
            time.sleep(min(POLL_SECONDS, 0.1))
        with contextlib.suppress(OSError):
            self.process.stdin.close()
        self.log.close()


SERVER_ADDRESS = re.compile(r'Server IP address .*:(\d+)')
TIME_LEFT = re.compile(r'"mp_timeleft" is "(\d+):(\d\d)"')
ENGINE_COMMIT = re.compile(r'Commit: (\S+)')


class Run:
    """Plays the games that a folder still lacks, one at a time on each port."""

    def __init__(self, arguments, settings, log):
        self.server = Path(arguments.server).resolve()
        self.game_folder = self.server / 'cstrike'
        self.out = Path(arguments.out).resolve()
        self.minutes = arguments.minutes
        self.timescale = arguments.timescale
        self.ports = arguments.ports
        self.settings = settings
        self.log = log
        self.commit = commit_of(Path(__file__).resolve().parent)
        self.files = {name: played_files(self.game_folder, name) for name in arguments.maps}
        # By number first, so that a run cut short has as many games of each map.
        self.games = [(name, number) for number in range(arguments.games) for name in arguments.maps]
        self.failures = []
        self.taken_ports = []
        self.lock = threading.Lock()
        self.next_start = 0.0
        self.stopping = threading.Event()
        # Set when servers do not start: another would not either.
        self.giving_up = False

    def check_finished(self):
        """Drops the games that are there already, which must be of the same setup."""
        finished, _ = game_names(self.out)
        for name in finished:
            game = read_game_file(self.out, name)
            files = self.files.get(game['map']) or played_files(self.game_folder, game['map'])
            ours = {'minutes': self.minutes, 'timescale': self.timescale, 'settings': self.settings}
            differs = [key for key, value in ours.items() if game[key] != value]
            differs += differing_files(files, game['files'])
            if differs:
                raise ValueError(f'{self.out} holds games of another setup: {name} differs in {", ".join(differs)}')
        self.games = [(name, number) for name, number in self.games if f'{name}-{number}' not in finished]
        if finished:
            self.log(f'{len(finished)} games are finished already')

    def pause(self, seconds):
        if self.stopping.wait(seconds):
            raise Stopped

    def wait_for_start(self):
        """Waits until START_GAP_SECONDS after the last server's start."""
        with self.lock:
            start = max(time.monotonic(), self.next_start)
            self.next_start = start + START_GAP_SECONDS
        self.pause(max(start - time.monotonic(), 0.0))

    def write_config(self, port, folder):
        own = {'log': 'on', 'mp_logecho': '1', 'mp_timelimit': f'{math.ceil(self.minutes) + SPARE_MINUTES}',
               'bot_brain_nav_log': '1', 'bot_brain_play': f'{folder}/'}
        # Another run may wait for this port with settings of its own.
        path = self.game_folder / f'measure-{port}-{os.getpid()}.cfg'
        path.write_text(''.join(f'{name} "{value}"\n' for name, value in {**self.settings, **own}.items()),
                        encoding='utf-8')
        return path

    def start(self, port, config, map_name, folder):
        """A server on which a round has begun."""
        for attempt in range(1, START_TRIES + 1):
            self.wait_for_start()
            if not port_is_free(port):
                raise PortTaken(f'port {port} is busy')
            server = Server(self.server, port, config.name, map_name, self.timescale, folder / 'log')
            why = 'no round began'
            try:
                deadline = time.monotonic() + START_SECONDS
                own_port = True
                while own_port and server.running() and time.monotonic() < deadline:
                    for line in server.lines():
                        if (address := SERVER_ADDRESS.match(line)) and int(address[1]) != port:
                            # hlds goes on to the next free one, which is not for this run to use.
                            why = f'it took port {address[1]}'
                            own_port = False
                        elif own_port and ROUND_START.fullmatch(line):
                            return server
                    self.pause(POLL_SECONDS)
            except BaseException:
                server.stop()
                raise
            if not server.running():
                why = f'it ended with status {server.process.returncode}'
            server.stop()
            for record in folder.glob('*.bbplay'):
                record.unlink()
            self.log(f'{map_name} on port {port} did not start, try {attempt} of {START_TRIES}: {why}')
        failed = f'no server started in {START_TRIES} tries; the last log is {folder / "log"}'
        raise NotStarted(failed) if own_port else PortTaken(failed)

    def follow(self, server):
        """Waits until the game is as long as asked; its seconds and the engine's commit."""
        limit = (math.ceil(self.minutes) + SPARE_MINUTES) * SECONDS_PER_MINUTE
        seconds = 0.0
        engine_commit = None
        server.send('version')
        progress = time.monotonic()
        while seconds < self.minutes * SECONDS_PER_MINUTE:
            server.send('mp_timeleft')
            self.pause(POLL_SECONDS)
            for line in server.lines():
                if match := TIME_LEFT.match(line):
                    now = limit - int(match[1]) * SECONDS_PER_MINUTE - int(match[2])
                    if now > seconds:
                        progress = time.monotonic()
                    seconds = now
                elif match := ENGINE_COMMIT.match(line):
                    engine_commit = match[1]
            if not server.running():
                raise Broken(f'the server ended after {seconds:.0f} s with status {server.process.returncode}')
            if time.monotonic() - progress > STALL_SECONDS:
                raise Broken(f'the game stood still after {seconds:.0f} s')
        return seconds, engine_commit

    def play(self, port, map_name, number):
        if played_files(self.game_folder, map_name) != self.files[map_name]:
            raise NotStarted(f'{self.game_folder} has changed since the run began')
        name = f'{map_name}-{number}'
        folder = self.out / (name + PART)
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        config = self.write_config(port, folder)
        try:
            server = self.start(port, config, map_name, folder)
            self.log(f'{name}: playing on port {port}')
            began = time.monotonic()
            try:
                seconds, engine_commit = self.follow(server)
            finally:
                server.stop()
        finally:
            config.unlink(missing_ok=True)
        records = list(folder.glob('*.bbplay'))
        if len(records) > 1:
            raise Broken('the server changed the map')
        record = self.out / f'{name}.bbplay'
        record.unlink(missing_ok=True)
        if records:
            records[0].replace(record)
        (folder / 'log').replace(self.out / f'{name}.log')
        # Last, as it marks the game as finished.
        write_json(self.out / f'{name}.json', {
            'version': GAME_VERSION,
            'map': map_name,
            'minutes': self.minutes,
            'timescale': self.timescale,
            'settings': self.settings,
            'commit': self.commit,
            'engine_commit': engine_commit,
            'files': self.files[map_name],
            'cpu_seconds': round(server.cpu_seconds, 3),
            'game_seconds': seconds,
        })
        shutil.rmtree(folder)
        self.log(f'{name}: {seconds:.0f} s played in {time.monotonic() - began:.0f} s')

    def work(self, port):
        """Plays games on one port until none is left."""
        while True:
            with self.lock:
                if self.giving_up or self.stopping.is_set() or not self.games:
                    return
                map_name, number = self.games.pop(0)
            try:
                self.play(port, map_name, number)
            except Stopped:
                return
            except PortTaken as error:
                self.log(f'{map_name}-{number}: {error}; no more games on this port')
                with self.lock:
                    self.games.insert(0, (map_name, number))
                    self.taken_ports.append(port)
                return
            except (NotStarted, Broken) as error:
                self.log(f'{map_name}-{number}: {error}')
                self.failures.append(f'{map_name}-{number}')
                self.giving_up = self.giving_up or isinstance(error, NotStarted)
            except BaseException:
                self.stopping.set()
                raise

    def play_all(self):
        with ThreadPoolExecutor(len(self.ports)) as workers:
            try:
                futures = [workers.submit(self.work, port) for port in self.ports]
                # Not one long wait, from which Ctrl+C need not wake.
                while wait(futures, SIGNAL_SECONDS).not_done:
                    pass
                for future in futures:
                    future.result()
            finally:
                # After Ctrl+C the workers stop their servers.
                self.stopping.set()


@contextlib.contextmanager
def folder_lock(folder):
    """Keeps a second run out of a folder; the lock ends with the process."""
    import fcntl
    with open(folder / '.lock', 'w') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise ValueError(f'{folder}: another run plays games into it') from error
        yield


def run_command(arguments, log):
    if len(arguments.ports) > len(PORTS):
        raise ValueError(f'at most {len(PORTS)} servers may run at once')
    if len(set(arguments.ports)) < len(arguments.ports):
        raise ValueError('a port is given twice')
    for port in arguments.ports:
        if port not in PORTS:
            raise ValueError(f'port {port} is outside {PORTS[0]}-{PORTS[-1]}')
        if not port_is_free(port):
            raise ValueError(f'port {port} is busy')
    if arguments.games < 1 or not arguments.minutes > 0.0 or not arguments.timescale > 0.0:
        raise ValueError('--games, --minutes and --timescale must be above 0')
    if len(set(arguments.maps)) < len(arguments.maps):
        raise ValueError('a map is given twice')
    settings = dict(SETTINGS)
    for setting in arguments.set:
        name, equals, value = setting.partition('=')
        if not equals or not re.fullmatch(r'\w+', name) or re.search(r'["\n]', value):
            raise ValueError(f'--set {setting}: not cvar=value')
        if name in OWN_SETTINGS:
            raise ValueError(f'--set {setting}: the tool itself sets {name}')
        settings[name] = value
    game_folder = Path(arguments.server) / 'cstrike'
    for path in [Path(arguments.server) / 'hlds', *(game_folder / 'maps' / f'{name}.{kind}' for name in arguments.maps
                                                  for kind in ('bsp', 'nav'))]:
        if not path.is_file():
            raise ValueError(f'{path} is missing')
    Path(arguments.out).mkdir(parents=True, exist_ok=True)
    with folder_lock(Path(arguments.out)):
        run = Run(arguments, settings, log)
        run.check_finished()
        run.play_all()
    taken = ' and '.join(f'port {port} was taken' for port in sorted(run.taken_ports))
    if run.failures or run.games:
        names = f' ({", ".join(run.failures)})' if run.failures else ''
        raise ValueError(f'{len(run.failures)} games failed{names} and {len(run.games)} were not begun'
                         + (f', and {taken}' if taken else '') + ': run again to play them')
    if taken:
        raise ValueError(f'every game is finished, but {taken} by another program')
    log('every game is finished')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    run = commands.add_parser('run', help='play games')
    run.add_argument('--server', required=True, help='folder of a runnable hlds with cstrike')
    run.add_argument('--out', required=True, help='folder for the games')
    run.add_argument('--maps', nargs='+', default=MAPS)
    run.add_argument('--games', type=int, default=7, help='games on each map')
    run.add_argument('--minutes', type=float, default=20.0, help='length of a game, by its own clock')
    run.add_argument('--timescale', type=float, default=4.0, help='how many times as fast as real time')
    run.add_argument('--set', nargs='+', action='extend', default=[], metavar='cvar=value', help='other game settings')
    run.add_argument('--ports', nargs='+', type=int, default=list(PORTS), help='a server at a time runs on each')
    report = commands.add_parser('report', help='print the table')
    report.add_argument('folder', help='folder of games')
    report.add_argument('--against', help='folder of games to compare with, which has a report')
    report.add_argument('--people', help='the people of each map (people.json)')
    report.add_argument('--zbot', action='store_true', help='games of ZBot: only what a server\'s own log tells')
    share = commands.add_parser('share', help='print the share of kills of the lower of two levels')
    share.add_argument('folders', nargs=2, metavar='folder',
                       help='folder of games; in the other one the levels play on the other sides')
    arguments = parser.parse_args(argv)
    if np is None and arguments.command != 'run':
        print('error: numpy is not installed', file=sys.stderr)
        return 1

    def log(message):
        print(f'{time.strftime("%H:%M:%S")} {message}', file=sys.stderr, flush=True)

    try:
        {'run': run_command, 'report': report_command, 'share': share_command}[arguments.command](arguments, log)
    except KeyboardInterrupt:
        print('stopped', file=sys.stderr)
        return 1
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    # As Ctrl+C, so that servers are stopped and the lock is given back.
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    sys.exit(main())
