"""Draws the clips and pairs of a test at random by a seed that nobody may know but the key.

Nothing here looks at what a moment looks like: only the numbers of moments.py count. The same settings, recordings and
seed give the same pairs.
"""
import itertools
import random
from typing import NamedTuple

import numpy as np

from botbrain_blind.settings import PERSON

KINDS, TEAMS = ('calm', 'fight'), (1, 2)
TEAM_NAMES = {1: 'T', 2: 'CT'}
WEAPONS = ('none', 'rifle', 'sniper', 'pistol', 'close')
CALM_MOVING = 0.4           # share of the clip faster than 100 units/s
FIGHT_VIEW = 1.0            # seconds with an enemy in view, or a shot
IDLE_STILL = 0.75           # share of the clip without the view or the place changing at all: nobody plays
MOST_LAG = 0.15             # seconds a running player's data may stand still because of the network
# How far the two of a pair may be apart: seconds since the round began, and living players of either side.
MOST_SINCE, MOST_LIVING = 8.0, 1
# Seconds between the ends of two clips of one recording, whoever is watched.
APART = 10.0
# Tries for the second clip of a pair with the same class of weapon, and then with any.
SAME_WEAPON_TRIES, ALL_TRIES = 3000, 4000
PLAN_TRIES, PLAN_STEPS, ORDER_TRIES, CHOICE_TRIES = 200, 20000, 100000, 50
ID_BITS = 64

# People to leave out.
LEAST_SEEN = 60.0           # seconds to judge somebody by
IDLE_SHARE = 0.6            # of his time with neither view nor place changing
# Of the time with nobody in line of sight: the crosshair within 2 degrees of a hidden enemy and moving along with him.
FOLLOWS, FOLLOW_SECONDS = 0.025, 30.0
# First shots within 1 degree of an enemy after a jump of over 20 degrees in 0.1 s: number and share.
SNAPS = (2, 0.1)
AIM = (30, 1.2)             # shots with an enemy in view, and their median distance from the head in degrees
SPIN = 0.5                  # seconds of turning faster than three turns a second, or of a view past 89.5 degrees
SHORT, IDLE = 'seen too shortly', 'idle'


class Plan(NamedTuple):
    """How many pairs a test has, and how they come."""

    pairs: int
    block: int
    repeats: int
    gap: int

    def blocks(self):
        """Where each block begins and ends among the pairs. The last one may be shorter than the others."""
        return [(begin, min(begin + self.block, self.pairs)) for begin in range(0, self.pairs, self.block)]

    def repeats_in(self):
        """How many repeats each block holds: none the first, the others as many each, the later ones the rest."""
        later = len(self.blocks()) - 1
        if not later:
            return [0]
        return [0] + [self.repeats // later + (at >= later - self.repeats % later) for at in range(later)]

    def stops(self):
        """After how many pairs shown each block is complete."""
        return list(itertools.accumulate(end - begin + again
                                         for (begin, end), again in zip(self.blocks(), self.repeats_in())))


def verdict(one):
    """Why somebody is left out, or None."""
    if one['seconds'] < LEAST_SEEN:
        return SHORT
    if one['idle'] > IDLE_SHARE:
        return IDLE
    if one['followSeconds'] >= FOLLOW_SECONDS and one['follows'] > FOLLOWS:
        return 'crosshair follows hidden enemies'
    if one['snaps'] >= SNAPS[0] and one['snaps'] / one['firsts'] >= SNAPS[1]:
        return 'snaps onto heads'
    if one['shots'] >= AIM[0] and one['off'] < AIM[1]:
        return 'aim too close'
    if one['spin'] > SPIN or one['flip'] > SPIN:
        return 'spins'
    return None


def kinds_of(moments, seconds):
    calm = (moments['viewNear'] == 0) & (moments['shots'] == 0) & (moments['moving'] >= CALM_MOVING * seconds)
    fight = (moments['inView'] >= FIGHT_VIEW) | (moments['shots'] > 0)
    return np.where(calm, 0, np.where(fight, 1, -1))


def eligible(kind_of_source, moments, people, seconds):
    """The moments of a source that may be shown, their kinds, and how many people were left out for what."""
    reasons, out = {}, set()
    person = kind_of_source == PERSON
    # A person who is out for one recording is out for all; one seen too shortly only there. Bots cannot cheat, and
    # one name in two games means two bots.
    for one in people:
        why = verdict(one)
        if why and (person or why == IDLE):
            reasons[why] = reasons.get(why, 0) + 1
            out.add((one['recording'] if why == SHORT or not person else None, one['person']))
    keep = np.array([(None, who) not in out and (recording, who) not in out
                     for recording, who in zip(moments['recording'].tolist(), moments['person'].tolist())], bool)
    kinds = kinds_of(moments, seconds)
    keep &= (kinds >= 0) & (moments['still'] < IDLE_STILL * seconds)
    lag = keep & (moments['lag'] > MOST_LAG)
    reasons['moments with lag'] = f'{int(lag.sum())} of {int(keep.sum())}'
    keep &= ~lag
    return moments[keep], kinds[keep], reasons


def near(values, options, most):
    """Whether each of the options comes as often among the values, but for so many."""
    counts = [values.count(option) for option in options]
    return max(counts) - min(counts) <= most


def even(places, count, plan):
    """Whether the whole and every block have the pairings, sources, sides, kinds and teams as evenly as can be."""
    pairings = list(itertools.combinations(range(count), 2))
    cells = [(kind, team) for kind in range(len(KINDS)) for team in TEAMS]
    for begin, end in ((0, plan.pairs), *plan.blocks()):
        part = places[begin:end]
        if not near([tuple(sorted(place[:2])) for place in part], pairings, 1):
            return False
        if not near([source for place in part for source in place[:2]], range(count), 1):
            return False
        if not near([tuple(place[2:]) for place in part], cells, 0):
            return False
        for source in range(count):
            mine = [place for place in part if source in place[:2]]
            if not near([place[:2].index(source) for place in mine], (0, 1), 1) \
                    or not near([place[2] for place in mine], (0, 1), 2):
                return False
    return True


def make_plan(count, plan, draw):
    """The places of the pairs as (source A, source B, kind, team), even() in the whole and in every block."""
    for _ in range(PLAN_TRIES):
        places = arrange(count, plan, draw)
        if even(places, count, plan):
            return places
    raise RuntimeError('no even plan for so many pairs, blocks and sources')


def arrange(count, plan, draw):
    """A plan by random changes that lessen its unevenness."""
    pairings = list(itertools.combinations(range(count), 2))
    # The pairings that are drawn once more than others are random ones.
    draw.shuffle(pairings)
    order = [pairings[at % len(pairings)] for at in range(plan.pairs)]
    draw.shuffle(order)
    cells = [(kind, team) for kind in range(len(KINDS)) for team in TEAMS]
    places = [(*(pair if draw.random() < 0.5 else pair[::-1]), *cells[at % len(cells)])
              for at, pair in enumerate(order)]
    index = {tuple(sorted(pair)): at for at, pair in enumerate(pairings)}

    def spread(values, options, size):
        counts = [0] * options
        for value in values:
            counts[value] += 1
        return sum((many - size / options) ** 2 for many in counts)

    def cost_of(part):
        size = len(part)
        pairing = [index[tuple(sorted(place[:2]))] for place in part]
        total = 3 * spread(pairing, len(pairings), size)
        total += spread([source for place in part for source in place[:2]], count, 2 * size)
        total += spread([2 * place[2] + place[3] - 1 for place in part], len(cells), size)
        total += spread([2 * source + place[2] for place in part for source in place[:2]], 2 * count, 2 * size)
        total += spread([2 * source + place[3] - 1 for place in part for source in place[:2]], 2 * count, 2 * size) / 2
        total += spread([2 * source + side for place in part for side, source in enumerate(place[:2])],
                        2 * count, 2 * size)
        total += spread([2 * which + place[2] for which, place in zip(pairing, part)], 2 * len(pairings), size)
        return total

    def cost():
        return 3 * cost_of(places) + sum(cost_of(places[begin:end]) for begin, end in plan.blocks())

    best = cost()
    for step in range(PLAN_STEPS):
        heat = 2.0 * (1 - step / PLAN_STEPS) + 1e-3
        one, other = draw.randrange(plan.pairs), draw.randrange(plan.pairs)
        change = draw.randrange(3)
        before = places[one], places[other]
        if change == 0:
            places[one] = (places[one][1], places[one][0], *places[one][2:])
        elif change == 1:
            places[one], places[other] = (*before[1][:2], *before[0][2:]), (*before[0][:2], *before[1][2:])
        else:
            places[one], places[other] = (*before[0][:2], *before[1][2:]), (*before[1][:2], *before[0][2:])
        now = cost()
        if now <= best or draw.random() < np.exp((best - now) / heat):
            best = now
        else:
            places[one], places[other] = before
    return places


class Drawer:
    """Draws moments so that nobody and no moment of a recording comes twice."""

    def __init__(self, sources, data, seconds, draw):
        self.sources, self.data, self.seconds, self.draw = sources, data, seconds, draw
        self.free = [np.ones(len(moments), bool) for moments, _ in data]

    def candidates(self, source, kind, team):
        moments, kinds = self.data[source]
        return np.flatnonzero(self.free[source] & (kinds == kind) & (moments['team'] == team))

    def take(self, source, index):
        moments = self.data[source][0]
        one = moments[index]
        recording = moments['recording'] == one['recording']
        same = recording & (moments['person'] == one['person'])
        same |= recording & (moments['entity'] == one['entity'])
        same |= recording & (np.abs(moments['start'] - one['start']) < self.seconds + APART)
        self.free[source][same] = False
        if self.sources[source].kind == PERSON:
            # Bots of one name in two games are two players; a person is one in all recordings.
            for place, other in enumerate(self.sources):
                if other.kind == PERSON:
                    self.free[place][self.data[place][0]['person'] == one['person']] = False

    def pair(self, a, b, kind, team):
        """A random moment of either source, then a random one of the other among those that match it."""
        first, second = (a, b) if self.draw.random() < 0.5 else (b, a)
        mine, theirs = self.candidates(first, kind, team), self.candidates(second, kind, team)
        other = self.data[second][0][theirs]
        for attempt in range(ALL_TRIES if len(mine) and len(theirs) else 0):
            index = int(mine[self.draw.randrange(len(mine))])
            one = self.data[first][0][index]
            fits = np.abs(other['since'] - one['since']) <= MOST_SINCE
            fits &= np.abs(other['mates'] - one['mates']) <= MOST_LIVING
            fits &= np.abs(other['enemies'] - one['enemies']) <= MOST_LIVING
            if self.sources[first].kind == self.sources[second].kind == PERSON:
                fits &= other['person'] != one['person']
            if attempt < SAME_WEAPON_TRIES:
                fits &= other['weapon'] == one['weapon']
            found = theirs[fits]
            if len(found):
                partner = int(found[self.draw.randrange(len(found))])
                self.take(first, index)
                self.take(second, partner)
                return (index, partner) if first == a else (partner, index)
        raise LookupError(f'{self.sources[a].name} and {self.sources[b].name}, {KINDS[kind]}, {TEAM_NAMES[team]}')


def order_with_repeats(places, plan, draw):
    """The order shown as (pair, swapped). A repeat comes in a later block than its pair, its sides swapped."""
    pairings = min(plan.repeats, len({tuple(sorted(place[:2])) for place in places}))
    again_in, blocks = plan.repeats_in(), plan.blocks()
    for _ in range(ORDER_TRIES):
        again = []
        for block, many in enumerate(again_in):
            free = [at for at in range(blocks[block][0]) if all(at != other for other, _ in again)]
            again += [(at, block) for at in draw.sample(free, many)]
        fights = sum(places[at][2] for at, _ in again)
        if abs(2 * fights - len(again)) > 1 or len({tuple(sorted(places[at][:2])) for at, _ in again}) < pairings:
            continue
        shown = [(at, False) for at in range(plan.pairs)]
        for at, block in reversed(again):
            begin, end = blocks[block]
            shown.insert(draw.randrange(begin + 1, end + 1), (at, True))
        where = {item: place for place, item in enumerate(shown)}
        if all(where[(at, True)] - where[(at, False)] >= plan.gap for at, _ in again):
            return shown
    raise RuntimeError('no place for the repeats')


def choose(sources, data, plan, seconds, seed):
    """The whole choice: pairs and spare ones as (a, b, kind, team, moment of a, moment of b), and the order shown."""
    draw = random.Random(seed)
    lacking = None
    count = len(sources)
    for _ in range(CHOICE_TRIES):
        places = make_plan(count, plan, draw)
        drawer = Drawer(sources, data, seconds, draw)
        try:
            # In random order, so that no pair of the blocks has the first pick.
            found = {at: drawer.pair(*places[at]) for at in draw.sample(range(plan.pairs), plan.pairs)}
        except LookupError as error:
            lacking = error
            continue
        spares = []
        for a, b in itertools.combinations(range(count), 2):
            for kind in range(len(KINDS)):
                place = (a, b, kind, draw.choice(TEAMS))
                try:
                    spares.append((*place, *drawer.pair(*place)))
                except LookupError:
                    pass
        return [(*places[at], *found[at]) for at in range(plan.pairs)], spares, order_with_repeats(places, plan, draw)
    raise RuntimeError(f'the recordings hold too few moments, for example for a pair of {lacking}')


def make_key(sources, data, recordings, plan, seconds, seed, demo_time):
    """What is what. recordings names each source's demos and rows; demo_time(rows, start) is the demo's own time."""
    places, spares, shown = choose(sources, data, plan, seconds, seed)
    names = random.Random(f'{seed} names')
    clips = {}

    def clip(source, index, spare):
        name = f'{names.getrandbits(ID_BITS):016x}'
        moments, kinds = data[source]
        one = moments[index]
        recording = recordings[source][one['recording']]
        clips[name] = {
            'source': sources[source].name, 'demo': recording['demo'], 'rows': recording['rows'],
            'demo_file': recording['file'],
            'slot': int(one['entity']), 'person': f'{int(one["person"]):08x}', 'life': int(one['life']),
            'start': round(float(one['start']), 4), 'seconds': seconds,
            'demo_start': round(demo_time(recording['rows'], float(one['start'])), 3),
            'situation': KINDS[kinds[index]], 'team': TEAM_NAMES[int(one['team'])],
            'since_round_start': round(float(one['since']), 2), 'mates_alive': int(one['mates']),
            'enemies_alive': int(one['enemies']), 'bomb_planted': bool(one['planted']),
            'weapon': WEAPONS[one['weapon']], 'enemy_in_view_seconds': round(float(one['inView']), 2),
            'shots': int(one['shots']), 'moving_seconds': round(float(one['moving']), 2), 'spare': spare}
        return name

    def about(a, b, kind, team):
        return {'a': a, 'b': b, 'sources': [clips[a]['source'], clips[b]['source']], 'situation': KINDS[kind],
                'team': TEAM_NAMES[team]}

    made = [(clip(a, i, False), clip(b, j, False), kind, team) for a, b, kind, team, i, j in places]
    extra = [(clip(a, i, True), clip(b, j, True), kind, team) for a, b, kind, team, i, j in spares]
    pairs, first = [], {}
    for number, (at, again) in enumerate(shown, 1):
        a, b, kind, team = made[at]
        pairs.append({'pair': number, **about(*((b, a) if again else (a, b)), kind, team), 'repeat_of': first.get(at)})
        first.setdefault(at, number)
    return {'seed': seed, 'sources': [source.name for source in sources],
            'kinds': {source.name: source.kind for source in sources}, 'plan': plan._asdict(), 'pairs': pairs,
            'spare_pairs': [about(*one) for one in extra], 'clips': clips}


def shown_pairs(key):
    """All that the page may know: numbers, clip ids and after which pairs a block is complete."""
    return {'pairs': [{name: pair[name] for name in ('pair', 'a', 'b')} for pair in key['pairs']],
            'stops': Plan(**key['plan']).stops()}
