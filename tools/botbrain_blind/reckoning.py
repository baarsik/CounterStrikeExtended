"""How the analysis reckons: strengths of sources, relations with measures, and what a number of pairs can show.

Liking: Bradley-Terry with ties (Davidson) and a leaning to one side, held back a little (normal prior) so that a source
that always wins gets a finite strength. It is shown as the share of pairs a source would win against the others, a tie
as half; 50 % is average. Intervals: pairs drawn again with replacement.
Whether sources differ at all: the answers are dealt out to the pairs at random many times. The same deals give the
chance values of the differences between two sources, corrected for all the comparisons made at once.
Measures: difference A - B within the pair, as signed ranks, times the answer (-2 to 2). A's and B's sides are random,
so under "no relation" the sign of every pair may be turned; the largest of all measures in every such turn corrects for
having looked at many (Westfall-Young).
"""
import math

import numpy as np

LEVEL = 0.05
FEWEST_MEASURE = 8          # pairs with a difference and a preference below which a measure is left out
DRAWS = 4000                # resamples, and random deals
TURNS = 10000               # random turns for the measures
PRIOR_STRENGTH = 2.0        # standard deviations of the priors, in log odds
PRIOR_TIE = 2.0
PRIOR_SIDE = 1.0
STEPS = 25
NORMAL_95 = 1.96
TIE = 0.35                  # Davidson's weight that gives about 15 % "no difference"
WANTED_POWER = 0.8


class Model:
    """Bradley-Terry with ties for S sources; fits many sets of counts at once."""

    def __init__(self, sources):
        self.sources = sources
        size = len(sources)
        cells = []
        for i in range(size):
            for j in range(size):
                win = np.zeros(size + 2)
                win[i] += 0.5
                win[j] -= 0.5
                win[size + 1] = 0.5
                tie = np.zeros(size + 2)
                tie[size] = 1.0
                cells.append([win, tie, -win])
        self.x = np.array(cells)                                    # design, outcome, parameter
        self.precision = np.array([PRIOR_STRENGTH ** -2] * size + [PRIOR_TIE ** -2, PRIOR_SIDE ** -2])
        self.xx = np.einsum('cop,coq->copq', self.x, self.x)

    def cells(self, a, b, score):
        """(design, outcome) numbers of pairs given as source numbers and scores."""
        return np.asarray(a) * len(self.sources) + np.asarray(b), 1 - np.sign(np.asarray(score)).astype(int)

    def counts(self, design, outcome, weights=None):
        """Counts of one set of pairs, or of many: weights has a row for each set."""
        flat = design * 3 + outcome
        many = np.zeros((1 if weights is None else len(weights), len(self.x) * 3))
        if weights is None:
            np.add.at(many[0], flat, 1)
        else:
            for at, cell in enumerate(flat):
                many[:, cell] += weights[:, at]
        return many.reshape(-1, len(self.x), 3)

    def fit(self, counts):
        """(parameters, penalized log likelihood, covariance) of every set."""
        used = counts.sum(axis=(0, 2)) > 0
        x = self.x[used]
        xx = self.xx[used]
        counts = counts[:, used]
        total = counts.sum(axis=2)
        beta = np.zeros((len(counts), x.shape[2]))
        prior = np.diag(self.precision)
        for step in range(STEPS):
            chance = self.chances(beta, x)
            mean = np.einsum('bco,cop->bcp', chance, x)
            slope = np.einsum('bco,cop->bp', counts - total[:, :, None] * chance, x) - beta * self.precision
            bend = (np.einsum('bco,copq->bpq', total[:, :, None] * chance, xx)
                    - np.einsum('bc,bcp,bcq->bpq', total, mean, mean) + prior)
            move = np.linalg.solve(bend, slope[:, :, None])[:, :, 0]
            longest = np.abs(move).max(axis=1, keepdims=True)
            beta += move * np.minimum(1.0, 2.0 / np.maximum(longest, 1e-12))
            if longest.max() < 1e-7:
                break
        fit = (counts * np.log(self.chances(beta, x))).sum(axis=(1, 2)) - 0.5 * (beta ** 2 * self.precision).sum(axis=1)
        return beta, fit, np.linalg.inv(bend)

    @staticmethod
    def chances(beta, x):
        values = np.einsum('bp,cop->bco', beta, x)
        values = np.exp(values - values.max(axis=2, keepdims=True))
        return values / values.sum(axis=2, keepdims=True)

    def meet(self, beta):
        """How often source i is liked more than j (set, i, j), a tie as half, with no leaning to a side."""
        size = len(self.sources)
        half = (beta[:, :size, None] - beta[:, None, :size]) / 2
        up = np.exp(half)
        tie = np.exp(beta[:, size])[:, None, None]
        return (up + tie / 2) / (up + 1 / up + tie)

    def shares(self, beta):
        """Mean over the other sources of meet()."""
        size = len(self.sources)
        meet = self.meet(beta)
        return (meet.sum(axis=2) - 0.5) / (size - 1)

    def contrasts(self, beta, covariance):
        """Differences of strength over their standard errors, (set, i, j) for i < j."""
        size = len(self.sources)
        i, j = np.triu_indices(size, 1)
        spread = covariance[:, i, i] + covariance[:, j, j] - 2 * covariance[:, i, j]
        return (beta[:, i] - beta[:, j]) / np.sqrt(spread)


def compare(records, sources, rng, draws=DRAWS):
    """Strengths, intervals and chance values for these pairs."""
    model = Model(sources)
    number = {source: at for at, source in enumerate(sources)}
    design, outcome = model.cells([number[r['source'][0]] for r in records], [number[r['source'][1]] for r in records],
                                  [r['score'] for r in records])
    size = len(records)
    beta, fit, covariance = model.fit(model.counts(design, outcome))
    contrast = model.contrasts(beta, covariance)[0]

    resampled = model.fit(model.counts(design, outcome, rng.multinomial(size, np.full(size, 1 / size), draws)))[0]
    # The held-back fit and the few pairs make plain percentiles a little short: stretch them about the estimate.
    stretch = math.sqrt(size / max(1, size - len(sources)))

    def interval(one, many):
        low, high = np.percentile(many, [2.5, 97.5], axis=0)
        return np.clip(one + (low - one) * stretch, 0, 1), np.clip(one + (high - one) * stretch, 0, 1)

    share = model.shares(beta)[0]
    low, high = interval(share, model.shares(resampled))
    meet = model.meet(beta)[0]
    meet_low, meet_high = interval(meet, model.meet(resampled))

    flat = np.zeros((draws, len(model.x) * 3))
    rows = np.arange(draws)
    dealt = rng.permuted(np.tile(outcome, (draws, 1)), axis=1)
    for at in range(size):
        flat[rows, design[at] * 3 + dealt[:, at]] += 1
    chance_beta, chance_fit, chance_covariance = model.fit(flat.reshape(draws, len(model.x), 3))
    by_chance = np.abs(model.contrasts(chance_beta, chance_covariance))
    largest = by_chance.max(axis=1)

    result = {'pairs': size, 'p': rarity(fit[0], chance_fit), 'sources': {}, 'differences': []}
    for at, source in enumerate(sources):
        mine = [r['score'] if r['source'][0] == source else -r['score'] for r in records if source in r['source']]
        result['sources'][source] = {
            'share': float(share[at]), 'low': float(low[at]), 'high': float(high[at]),
            'strength': float(beta[0, at] - beta[0, :len(sources)].mean()), 'pairs': len(mine),
            'won': sum(s > 0 for s in mine), 'tied': sum(s == 0 for s in mine), 'lost': sum(s < 0 for s in mine),
            'mean_score': float(np.mean(mine)) if mine else None}
    for at, ((i, j), value) in enumerate(zip(zip(*np.triu_indices(len(sources), 1)), contrast)):
        direct = [r['score'] if r['source'][0] == sources[i] else -r['score'] for r in records
                  if set(r['source']) == {sources[i], sources[j]}]
        result['differences'].append({
            'one': sources[i], 'other': sources[j], 'chance': float(meet[i, j]), 'low': float(meet_low[i, j]),
            'high': float(meet_high[i, j]), 'p': rarity(abs(value), largest),
            'p_alone': rarity(abs(value), by_chance[:, at]),
            'won': sum(s > 0 for s in direct), 'tied': sum(s == 0 for s in direct), 'lost': sum(s < 0 for s in direct)})
    return result


def binomial(k, n):
    """Exact two-sided chance of a count at least as far from half."""
    if n == 0:
        return 1.0
    far = max(k, n - k)
    return min(1.0, 2 * sum(math.comb(n, i) for i in range(far, n + 1)) / 2 ** n)


def wilson(k, n):
    if n == 0:
        return 0.0, 1.0
    z = NORMAL_95
    middle = (k + z * z / 2) / (n + z * z)
    half = z / (n + z * z) * math.sqrt(k * (n - k) / n + z * z / 4)
    return max(0.0, middle - half), min(1.0, middle + half)


def tally(wins, losses, ties=0):
    n = wins + losses
    low, high = wilson(wins, n)
    return {'for': wins, 'against': losses, 'ties': ties, 'share': wins / n if n else None, 'low': low, 'high': high,
            'p': binomial(wins, n)}


def signed_ranks(differences):
    """Ranks of the sizes (ties share theirs) with the sign of the difference; missing and none are 0."""
    out = np.zeros(len(differences))
    there = np.flatnonzero(np.isfinite(differences) & (differences != 0))
    if len(there):
        size = np.abs(differences[there])
        _, group, count = np.unique(size, return_inverse=True, return_counts=True)
        last = np.cumsum(count)
        out[there] = np.sign(differences[there]) * (last - (count - 1) / 2)[group] / len(there)
    return out


def relate(records, groups, names, rng, turns=TURNS):
    """Which measures go along with being liked, within pairs. groups is {name of a group: flags of its records}. The
    chance values are corrected for all measures in all groups together."""
    score = np.array([record['score'] for record in records], float)
    found, products, left_out = [], [], {}
    for name in names:
        difference = np.array([record['measures'][0].get(name, np.nan) - record['measures'][1].get(name, np.nan)
                               for record in records])
        for group, inside in groups.items():
            product = signed_ranks(np.where(inside, difference, np.nan)) * score
            use = product != 0
            if use.sum() < FEWEST_MEASURE:
                left_out.setdefault(group, []).append(name)
                continue
            more = int((product > 0).sum())
            products.append(product)
            found.append({'measure': name, 'group': group, 'pairs': int(use.sum()), 'more_liked': more,
                          'share': more / int(use.sum()),
                          'median_difference_liked_minus_other':
                              float(np.median(difference[use] * np.sign(score[use])))})
    if found:
        table = np.array(products)
        scale = np.sqrt((table ** 2).sum(axis=1))
        z = table.sum(axis=1) / scale
        signs = rng.choice([-1.0, 1.0], size=(turns, len(records)))
        by_chance = np.abs(signs @ (table / scale[:, None]).T)
        largest = by_chance.max(axis=1)
        for at, row in enumerate(found):
            row['z'] = float(z[at])
            row['p_alone'] = rarity(abs(z[at]), by_chance[:, at])
            row['p'] = rarity(abs(z[at]), largest)
        found.sort(key=lambda row: -abs(row['z']))
    return {'pairs': {group: int(np.sum(inside)) for group, inside in groups.items()}, 'looked_at': len(found),
            'left_out': left_out, 'found': found}


def rarity(value, many):
    """The chance value of a number among those that chance made."""
    return float((1 + (many >= value - 1e-9).sum()) / (1 + len(many)))


def design_pairs(sources, count, rng):
    """All pairings about equally often, sides at random."""
    every = [(i, j) for i in range(len(sources)) for j in range(i + 1, len(sources))]
    picked = []
    while len(picked) < count:
        rng.shuffle(every)
        picked += every
    picked = np.array(picked[:count])
    turn = rng.random(count) < 0.5
    picked[turn] = picked[turn][:, ::-1]
    return picked


def draw_scores(strength, pairs, tie, rng):
    """Made-up answers: Davidson with these strengths (log odds), 'much' for a third of the choices."""
    half = (strength[pairs[:, 0]] - strength[pairs[:, 1]]) / 2
    weights = np.stack([np.exp(half), np.full(len(pairs), tie), np.exp(-half)], axis=1)
    edges = np.cumsum(weights / weights.sum(axis=1, keepdims=True), axis=1)
    sign = 1 - np.minimum(2, (rng.random((len(pairs), 1)) > edges).sum(axis=1))
    return sign * np.where(rng.random(len(pairs)) < 1 / 3, 2, 1)


def reach(shares, power):
    """The share at which the power passes 80 %, read off between the points; None if it never does."""
    for at in range(len(shares)):
        if power[at] >= WANTED_POWER:
            if at == 0:
                return shares[0]
            part = (WANTED_POWER - power[at - 1]) / (power[at] - power[at - 1])
            return shares[at - 1] + part * (shares[at] - shares[at - 1])
    return None


def power(size, persons, chosen, measures, rng, sets=400, sets_of_measures=80):
    """Smallest true preference that this many pairs find in 8 of 10 tests at the 5 % level. persons says of each source
    whether it is people; chosen and measures are how many measures are tested together before and after the fact."""
    count = len(persons)
    model = Model(list(range(count)))

    def fits(strength):
        counts = np.zeros((sets, len(model.x) * 3))
        for at in range(sets):
            pairs = design_pairs(range(count), size, rng)
            design, outcome = model.cells(pairs[:, 0], pairs[:, 1], draw_scores(strength, pairs, TIE, rng))
            np.add.at(counts[at], design * 3 + outcome, 1)
        total = counts.reshape(sets, len(model.x), 3)
        beta, fit, covariance = model.fit(total)
        # Against the fit without sources: the same model with all strengths 0.
        pooled = np.zeros_like(total)
        pooled[:, 0] = total.sum(axis=1)
        return fit - model.fit(pooled)[1], np.abs(model.contrasts(beta, covariance))

    grid = np.array([0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0])
    even = np.zeros(count)
    gain, contrast = fits(even)
    limit_any = np.quantile(gain, 1 - LEVEL)
    limit_two = np.quantile(contrast.max(axis=1), 1 - LEVEL)
    any_power, two_power, shares = [], [], []
    for value in grid:
        one, two = even.copy(), even.copy()
        # One source stands out from equal others; or two differ, and the others lie between.
        one[0] = value
        two[0], two[1] = value / 2, -value / 2
        any_power.append(float((fits(one)[0] > limit_any).mean()))
        two_power.append(float((fits(two)[1][:, 0] > limit_two).mean()))
        shares.append((math.exp(value / 2) + TIE / 2) / (math.exp(value / 2) + math.exp(-value / 2) + TIE))
    result = {'pairs': size, 'sources': count, 'one_from_the_rest': reach(shares, any_power),
              'two_sources': reach(shares, two_power), 'most': shares[-1]}

    kinds = np.array(persons, bool)
    if kinds.any() and not kinds.all():
        # Only the pairs where people meet bots, and a plain count of them.
        found = []
        for value in grid:
            strength = np.where(kinds, value / 2, -value / 2)
            good = 0
            for _ in range(sets):
                pairs = design_pairs(range(count), size, rng)
                pairs = pairs[kinds[pairs[:, 0]] != kinds[pairs[:, 1]]]
                score = draw_scores(strength, pairs, TIE, rng) * np.where(kinds[pairs[:, 0]], 1, -1)
                good += binomial(int((score > 0).sum()), int((score != 0).sum())) < LEVEL
            found.append(good / sets)
        result['people_and_bots'] = reach(shares, found)
    result['measures'] = [dict(zip(('looked_at', 'share', 'most'),
                                   (many, *measure_power(size, many, grid, sets_of_measures, rng))))
                          for many in (chosen, measures) if many]
    return result


def measure_power(size, measures, grid, sets, rng):
    """The preference follows one of the measures with a given strength; the others are noise."""
    hit, found = [], []
    for value in grid:
        good, agree = 0, []
        for _ in range(sets):
            x = rng.standard_normal((size, measures))
            score = draw_scores(np.zeros(1), np.zeros((size, 2), int), TIE, rng)
            follows = rng.random(size) < 1 / (1 + np.exp(-value * x[:, 0]))
            sign = np.where(score == 0, 0, np.where(follows, 1, -1))
            table = np.array([signed_ranks(column) for column in x.T]) * sign * np.maximum(1, np.abs(score))
            table /= np.sqrt((table ** 2).sum(axis=1, keepdims=True))
            turned = np.abs(rng.choice([-1.0, 1.0], size=(500, size)) @ table.T)
            good += abs(table[0].sum()) > np.quantile(turned.max(axis=1), 1 - LEVEL)
            agree.append((np.sign(x[:, 0]) == sign)[sign != 0].mean())
        found.append(good / sets)
        hit.append(float(np.mean(agree)))
    return reach(hit, found), hit[-1]
