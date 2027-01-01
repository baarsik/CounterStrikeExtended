"""What the answers of a test say. The report names sources, but only those of pairs that were answered.

unseal() is the only function that opens the key, the measures and the controls. It drops all that belongs to clips
without an answer at once, so nothing after it can tell of them: not the text, not the JSON, not an error. A pair that
is shown twice is known from the first time on; that it will come again is not said of any pair.
"""
import json
import math
from pathlib import Path

import numpy as np

from botbrain_blind import reckoning
from botbrain_blind.names import MEASURES
from botbrain_blind.programs import OUT
from botbrain_blind.reckoning import LEVEL, compare, relate, tally, wilson
from botbrain_blind.server import REASONS, read_answers, read_pairs
from botbrain_blind.settings import BOT, PERSON, SettingsError, read_json, write_json

SCORE = {'A2': 2, 'A1': 1, '0': 0, 'B1': -1, 'B2': -2}
FEWEST = 10                 # answers below which nothing is said about sources
SEED = 1
GAP, STALLED = 'update_gap_ms', 'stalled_share'
MOST_STALLED = 0.05         # share of a clip in long gaps from which it is left out when the sources are compared again
SAME_RHYTHM = 5.0           # milliseconds between updates that nobody could tell sources by
MOST_HINTS = 5
ALL, MIXED, BOTS = 'all pairs', 'people against bots', 'bots against bots'
WHERE = {MIXED: 'where people meet bots', BOTS: 'where bots meet bots', ALL: 'over all pairs'}
POWER_FILE = OUT / 'power.json'
# With answers at random, over 400 made-up tests of the default plan: see docs/botbrain-blind-test.md.
FALSE_REPORTS = 'about one report in five'


# ---------- reading ----------

def find(folder, name):
    """A file of the key, in sealed/ or beside the pairs, where the first test kept it."""
    path = getattr(folder, name)
    old = folder.root / path.name
    return old if not path.exists() and old.exists() else path


def answered_pairs(folder, answers, until):
    """(rows with a choice in the order shown, all pairs, stops, number skipped), of the first pairs only with until."""
    try:
        pairs, stops = read_pairs(folder.pairs)
    except FileNotFoundError as error:
        raise SettingsError(f'{folder.root}: no pairs yet; run "pick" first') from error
    except ValueError as error:
        raise SettingsError(f'{folder.pairs} cannot be used: {error}') from error
    if not Path(answers).exists():
        raise SettingsError(f'no answers at {answers}')
    newest = read_answers(answers, set(pairs))
    seen = pairs if until is None else pairs[:until]
    rows = [newest[number] for number, _, _ in seen if number in newest and newest[number]['choice'] is not None]
    return [row for row in rows if row['choice'] in SCORE], pairs, stops, sum(row['choice'] == 'skip' for row in rows)


def finite(entry):
    return {name: float(value) for name, value in entry.items()
            if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)}


def unseal(folder, rows, bots=None):
    """({clip: what is known of it} of the answered pairs, the measures named beforehand)."""
    shown = {row[side] for row in rows for side in 'ab'}
    try:
        key = read_json(find(folder, 'key'))
        measures = read_json(find(folder, 'measures'))
        controls = find(folder, 'controls')
        controls = read_json(controls) if controls.exists() else {}
    except OSError as error:
        raise SettingsError(f'{error.filename}: {error.strerror}') from error
    except ValueError as error:
        raise SettingsError('the key or the measures are not JSON') from error
    chosen = [name for name in key.get('chosen_measures', []) if name in MEASURES]
    measures = measures.get('clips', measures)
    if bots:
        refuse_bots(bots, key, shown)
    known = {}
    for name in sorted(shown & set(key['clips'])):
        clip = key['clips'][name]
        kinds = key.get('kinds') or {}
        kind = (BOT if clip['source'] in bots else PERSON) if bots else kinds.get(clip['source'])
        known[name] = {'source': clip['source'], 'kind': kind, 'situation': clip.get('situation', clip.get('kind')),
                       'demo': Path(clip['demo']).name if clip.get('demo') else None, 'start': clip.get('demo_start'),
                       'measures': finite(measures.get(name, {})), 'controls': finite(controls.get(name, {}))}
    return known, chosen


def refuse_bots(bots, key, shown):
    """Names of bots are for a key that does not know them. A source that comes only in pairs without an answer is
    refused in the same words as one that is not there."""
    if key.get('kinds'):
        raise SettingsError('--bots: the key of this test says itself who is a bot')
    there = {clip['source'] for name, clip in key['clips'].items() if name in shown}
    if wrong := [name for name in bots if name not in there]:
        raise SettingsError(f'--bots: no answered pair has a source {", ".join(map(repr, wrong))}; they have '
                            f'{", ".join(sorted(there)) or "none"}')


def join(rows, clips):
    """One flat record for each answered pair, and the numbers of pairs whose clips are not in the key."""
    records, unknown, seen = [], [], {}
    for row in rows:
        if row['a'] not in clips or row['b'] not in clips:
            unknown.append(row['pair'])
            continue
        sides = clips[row['a']], clips[row['b']]
        both = frozenset((row['a'], row['b']))
        record = {'pair': row['pair'], 'a': row['a'], 'source': tuple(side['source'] for side in sides),
                  'camps': tuple(side['kind'] for side in sides), 'score': SCORE[row['choice']],
                  'situation': sides[0]['situation'], 'demos': [(side['demo'], side['start']) for side in sides],
                  'measures': [side['measures'] for side in sides], 'controls': [side['controls'] for side in sides],
                  'first_played': row.get('first_played'), 'repeats': seen.get(both)}
        for name, empty in (('reasons', {}), ('marks', []), ('note', ''), ('frames', {}), ('dropped', {})):
            record[name] = row.get(name) or empty
        record['seconds'], record['choice_seconds'] = row.get('seconds'), row.get('choice_seconds')
        seen.setdefault(both, record)
        records.append(record)
    return records, unknown


# ---------- reckoning ----------

def lean(records):
    """Whether side A, or the clip played first, was liked more."""
    def count(scores):
        return tally(sum(s > 0 for s in scores), sum(s < 0 for s in scores), sum(s == 0 for s in scores))
    turned = [r['score'] if r['first_played'] == 'A' else -r['score'] for r in records
              if r['first_played'] in ('A', 'B')]
    return count([r['score'] for r in records]), count(turned)


def steadiness(records):
    out = {'same': 0, 'opposite': 0, 'one_tie': 0, 'pairs': []}
    for r in records:
        if r['repeats'] is None:
            continue
        before = r['repeats']['score']
        now = r['score'] if r['a'] == r['repeats']['a'] else -r['score']
        what = 'same' if np.sign(before) == np.sign(now) else 'opposite' if before * now < 0 else 'one_tie'
        out[what] += 1
        out['pairs'].append({'first': r['repeats']['pair'], 'again': r['pair'], 'before': before, 'now': now})
    return out


def people_and_bots(records):
    scores = [r['score'] if r['camps'][0] == PERSON else -r['score'] for r in records
              if set(r['camps']) == {BOT, PERSON}]
    return tally(sum(s > 0 for s in scores), sum(s < 0 for s in scores), sum(s == 0 for s in scores))


def groups_of(records):
    """The pairs that measures are tested in: all, and by who meets whom where that is not the same."""
    flags = {ALL: [True] * len(records), MIXED: [set(r['camps']) == {BOT, PERSON} for r in records],
             BOTS: [set(r['camps']) == {BOT} for r in records]}
    return {name: np.array(inside, bool) for name, inside in flags.items()
            if name == ALL or any(inside) and not all(inside)}


def playback(records, rng, turns):
    """Whether a clip that stuttered in the browser was liked less: that would say nothing about the player."""
    def share(row, side):
        frames = row['frames'].get(side) or 0
        return {'dropped': (row['dropped'].get(side) or 0) / frames} if frames else {}
    rows = [{'score': r['score'], 'measures': [share(r, side) for side in 'AB']} for r in records]
    known = [side['dropped'] for row in rows for side in row['measures'] if side]
    relation = relate(rows, {ALL: np.ones(len(rows), bool)}, ['dropped'], rng, turns)
    return {'mean': float(np.mean(known)) if known else None, 'worst': max(known) if known else None,
            'relation': relation['found'][0] if relation['found'] else None}


def present(records):
    """The sources of these pairs, bots first."""
    camps = {source: camp for r in records for source, camp in zip(r['source'], r['camps'])}
    return sorted(camps, key=lambda source: (camps[source] == PERSON, source)), camps


def recording(records, rng, draws, turns):
    """Whether the choices could come from how the recordings were made: from the rhythm of updates, or from stalls."""
    if not any(side for r in records for side in r['controls']):
        return None
    rows = [{**r, 'measures': r['controls']} for r in records]
    gaps = {}
    for r in rows:
        for source, side in zip(r['source'], r['measures']):
            if GAP in side:
                gaps.setdefault(source, []).append(side[GAP])
    out = {'gaps': {source: float(np.median(many)) for source, many in sorted(gaps.items())},
           'relation': relate(rows, {ALL: np.ones(len(rows), bool)}, [GAP, STALLED], rng, turns)}
    even = [r for r in rows if all(side.get(STALLED, 0) <= MOST_STALLED for side in r['measures'])]
    out['left_out'] = [r['pair'] for r in rows if r not in even]
    sources, _ = present(even)
    if out['left_out'] and len(even) >= 2 and len(sources) >= 2:
        out['without_stalled'] = compare(even, sources, rng, draws)
    return out


def analyse(records, chosen, draws=reckoning.DRAWS, turns=reckoning.TURNS, seed=SEED):
    """All numbers of the report. chosen are the measures named before the start; the others are looked at apart."""
    rng = np.random.default_rng(seed)
    fresh = [r for r in records if r['repeats'] is None]
    sources, camps = present(records)
    out = {'answers': len(records), 'new_pairs': len(fresh), 'sources': {source: camps[source] for source in sources}}
    if len(fresh) >= 2 and len(sources) >= 2:
        out['liking'] = compare(fresh, sources, rng, draws)
    out['by_situation'] = {}
    for situation in sorted({r['situation'] for r in fresh if r['situation']}):
        part = [r for r in fresh if r['situation'] == situation]
        names, _ = present(part)
        if len(part) >= 2 and len(names) >= 2:
            out['by_situation'][situation] = compare(part, names, rng, draws)
    out['people_against_bots'] = people_and_bots(fresh)
    out['steadiness'] = steadiness(records)
    # A repeat is no answer of its own: only steadiness, marks and notes hold it.
    out['side'], out['first_played'] = lean(fresh)
    measured = sorted({name for r in fresh for side in r['measures'] for name in side} & set(MEASURES))
    groups = groups_of(fresh) if fresh else {}
    out['chosen_measures'] = relate(fresh, groups, [name for name in chosen if name in measured], rng, turns)
    out['other_measures'] = relate(fresh, groups, [name for name in measured if name not in chosen], rng, turns)
    out['playback'] = playback(fresh, rng, turns)
    out['recording'] = recording(fresh, rng, draws, turns) if fresh else None
    for name in ('seconds', 'choice_seconds'):
        given = [r[name] for r in records if r[name]]
        out[f'median_{name}'] = float(np.median(given)) if given else None
    out.update(told(records))
    return out


def told(records):
    """What the person said: reasons by source, without those of repeats, and all marked moments and notes."""
    reasons, marks = {}, []
    for r in records:
        for at, side in enumerate('AB'):
            for name in REASONS if r['repeats'] is None else ():
                verdict = r['reasons'].get(name, {}).get(side)
                if verdict in ('good', 'bad'):
                    row = reasons.setdefault(r['source'][at], {}).setdefault(name, {'good': 0, 'bad': 0})
                    row[verdict] += 1
        for mark in r['marks']:
            for at, side in enumerate('AB'):
                if mark['clip'] in (side, None):
                    demo, start = r['demos'][at]
                    marks.append({'pair': r['pair'], 'side': side, 'source': r['source'][at],
                                  'situation': r['situation'], 'verdict': mark['verdict'], 't': mark['t'],
                                  'side_not_said': mark['clip'] is None, 'recording': demo,
                                  'recording_time': None if start is None else round(start + mark['t'], 2)})
    notes = [{'pair': r['pair'], 'sources': list(r['source']), 'score': r['score'], 'note': r['note']}
             for r in records if r['note'].strip()]
    return {'reasons': reasons, 'marks': marks, 'notes': notes}


def limits(sizes, persons, chosen, measures, path=None):
    """What numbers of pairs can show: some seconds each, so it is kept for the next time outside of the test."""
    path = path or POWER_FILE
    try:
        kept = read_json(path)
    except (OSError, ValueError):
        kept = {}
    result = []
    for size in sizes:
        name = f'{size} pairs, {len(persons)} sources, {sum(persons)} of people, {chosen} and {measures} measures'
        if name not in kept:
            kept[name] = reckoning.power(size, persons, chosen, measures, np.random.default_rng(SEED))
        result.append(kept[name])
    try:
        write_json(path, kept)
    except OSError:
        pass
    return result


# ---------- the report ----------

def percent(value):
    return '-' if value is None else f'{100 * value:.0f} %'


def chance(p):
    return 'p < 0.001' if p < 0.001 else f'p = {p:.3f}' if p < 0.1 else f'p = {p:.2f}'


def tell_power(row):
    def words(value, most):
        return f'not even {100 * most:.0f} of 100' if value is None else f'{100 * value:.0f} of 100'
    parts = [f'one of two given sources in {words(row["two_sources"], row["most"])}']
    if row['sources'] > 2:
        parts.insert(0, f'one source liked over {row["sources"] - 1} equal others in '
                        f'{words(row["one_from_the_rest"], row["most"])}')
    if 'people_and_bots' in row:
        parts.append(f'people over bots in {words(row["people_and_bots"], row["most"])}')
    parts += [f'the clip with more of one of {part["looked_at"]} measures in {words(part["share"], part["most"])}'
              for part in row['measures']]
    return f'  {row["pairs"]} pairs: ' + '; '.join(parts)


def tell_comparison(result, say, level=LEVEL):
    if result['pairs'] < FEWEST:
        say(f'  {result["pairs"]} answers: too few to tell.')
        return
    wide = max(6, *map(len, result['sources']))
    say(f'  {"source":<{wide}}  liked in (tie = half)   95 % interval    won-tied-lost   mean of -2..2')
    decided = any(row['won'] + row['lost'] for row in result['sources'].values())
    for source, row in sorted(result['sources'].items(), key=lambda item: -item[1]['share']):
        # With nothing but ties every resample is the same, and the interval would look like certainty.
        low, high = (percent(row['low']), percent(row['high'])) if decided else ('?', '?')
        say(f'  {source:<{wide}} {percent(row["share"]):>8}               {low:>5} to {high:>5}'
            f'     {row["won"]:>3}-{row["tied"]}-{row["lost"]:<3}       {row["mean_score"] or 0:+.2f}')
    if result['p'] < level:
        say(f'  The sources are not equally liked ({chance(result["p"])}).')
    else:
        say(f'  Not enough to tell whether the sources are liked differently ({chance(result["p"])}); the order above '
            'may be chance.')


def tell_differences(result, say):
    if result['pairs'] < FEWEST or len(result['sources']) < 3:
        return
    wide = max(len(source) for source in result['sources'])
    say('  Two at a time (the share of the first, reckoned from all pairs together; p corrected for all of them; in')
    say('  brackets the pairs in which the two met):')
    for row in result['differences']:
        better = row['one'] if row['chance'] > 0.5 else row['other']
        say(f'  {row["one"]:>{wide}} : {row["other"]:<{wide}} {percent(row["chance"]):>5}  ({percent(row["low"])} to '
            f'{percent(row["high"])}), {chance(row["p"])}  [{row["won"]}-{row["tied"]}-{row["lost"]}]'
            + (f'   {better} is liked more' if row['p'] < LEVEL else ''))
    if all(row['p'] >= LEVEL for row in result['differences']):
        say('  Not enough to tell any two sources apart.')


def tell_measures(result, title, say):
    say('')
    say(title)
    say('  ' + ', '.join(f'{many} {group}' for group, many in result['pairs'].items())
        + f'; p corrected for all {result["looked_at"]} looks')
    if not result['found']:
        say('  Too few answers to tell.')
        return
    sure = [row for row in result['found'] if row['p'] < LEVEL]
    if not sure:
        say('  None goes along with the choices more than the best of so many would by chance.')
    for row in sure:
        sign = 'MORE' if row['z'] > 0 else 'LESS'
        say(f'  {sign} {row["measure"]} is liked, {WHERE[row["group"]]}: the clip with more of it was liked in '
            f'{row["more_liked"]} of {row["pairs"]} ({chance(row["p"])})')
        say(f'       {MEASURES[row["measure"]]}')
    if sure and all(row['group'] == ALL for row in sure) and len(result['pairs']) > 1:
        say('  Over all pairs a measure may only mark the source: what the sources differ in goes along with their')
        say('  being liked. Bots against bots are the harder test.')
    rest = [row for row in result['found'] if row['p'] >= LEVEL][:MOST_HINTS]
    if rest:
        say('  Next in line, hints at most, not findings:')
    for row in rest:
        say(f'    {row["measure"]}, {row["group"]}: the clip with more of it liked in {row["more_liked"]} of '
            f'{row["pairs"]} ({chance(row["p"])}; {chance(row["p_alone"])} if it were the only look)')


def tell_recording(result, whole, say):
    say('')
    say('COULD IT BE THE RECORDING AND NOT THE PLAY?')
    if result is None:
        say('  Not known: "check" has not written controls for these clips.')
        return
    gaps = result['gaps']
    say('  Time between updates in the middle clip: ' + ', '.join(f'{name} {gap:.0f} ms' for name, gap in gaps.items()))
    if gaps and max(gaps.values()) - min(gaps.values()) > SAME_RHYTHM:
        say('  It goes along with the source, so it could be a reason as well as the play.')
    words = {GAP: 'the clip with longer times between updates', STALLED: 'the clip with more time in long gaps'}
    for row in result['relation']['found']:
        say(f'  {words[row["measure"]]} was liked in {row["more_liked"]} of {row["pairs"]} pairs ({chance(row["p"])})')
    again = result.get('without_stalled')
    if again and again['pairs'] >= FEWEST:
        same = (again['p'] < LEVEL) == (whole['p'] < LEVEL)
        order = sorted(again['sources'].items(), key=lambda item: -item[1]['share'])
        verdict = 'the same verdict.' if same else 'ANOTHER VERDICT, so do not rely on it.'
        say(f'  Without the pairs with stalled clips ({", ".join(map(str, result["left_out"]))}): '
            + ', '.join(f'{source} {percent(row["share"])}' for source, row in order)
            + f' ({chance(again["p"])}): {verdict}')


def tell_steadiness(out, say):
    say('')
    say('HOW STEADY, AND WHICH WAY IT LEANS (repeats count only for how steady)')
    row = out['steadiness']
    count = row['same'] + row['opposite'] + row['one_tie']
    if count:
        low, high = wilson(row['same'], count)
        say(f'  Pairs shown twice: {row["same"]} of {count} the same choice, {row["opposite"]} the opposite, '
            f'{row["one_tie"]} with "no difference" once. True steadiness lies somewhere from {percent(low)} to '
            f'{percent(high)}.' + (' Too few to tell steadiness from luck.' if low < 0.5 else ''))
    else:
        say('  No pair was shown twice yet.')
    for name, row in (('side A over side B', out['side']), ('the clip played first', out['first_played'])):
        if row['for'] + row['against'] < FEWEST:
            say(f'  Leaning to {name}: {row["for"]} to {row["against"]}, too few to tell.')
        else:
            say(f'  Leaning to {name}: {row["for"]} to {row["against"]} ({percent(row["low"])} to '
                f'{percent(row["high"])}, {chance(row["p"])}): ' + ('a leaning.' if row['p'] < LEVEL else 'none seen.'))
    row = out['playback']
    if row['mean'] is not None:
        relation = row['relation']
        say(f'  Frames the browser left out: {100 * row["mean"]:.1f} % on average, {100 * row["worst"]:.1f} % in the '
            'worst clip.' + (f' The clip with more of them was liked in {relation["more_liked"]} of '
                             f'{relation["pairs"]} ({chance(relation["p"])}).' if relation else ''))


def tell_said(out, say):
    wide = max(6, *map(len, out['sources'])) if out['sources'] else 6
    say('')
    say('REASONS GIVEN (good/bad by source; counts without repeats, no test)')
    if out['reasons']:
        say(f'  {"source":<{wide}}' + ''.join(f'{name:>13}' for name in REASONS))
        for source in out['sources']:
            given = out['reasons'].get(source, {})
            say(f'  {source:<{wide}}' + ''.join(f'{given[name]["good"]:>8}/{given[name]["bad"]:<4}' if name in given
                                                else f'{"-":>10}   ' for name in REASONS))
    else:
        say('  None.')
    say('')
    say('MARKED MOMENTS (people press about a second after what they saw)')
    for mark in out['marks']:
        say(f'  pair {mark["pair"]:>3} {mark["side"]}  {mark["source"]:<{wide}} {mark["situation"] or "":<6} '
            f'{mark["verdict"] or "not said":<8} {mark["t"]:5.1f} s in the clip'
            + (f', {mark["recording_time"]:.1f} s in {mark["recording"]}' if mark['recording_time'] is not None else '')
            + (' (which clip was not said)' if mark['side_not_said'] else ''))
    if not out['marks']:
        say('  None.')
    if out['notes']:
        say('')
        say('NOTES')
        for note in out['notes']:
            say(f'  pair {note["pair"]} (A {note["sources"][0]}, B {note["sources"][1]}, {note["score"]:+d} for A): '
                f'{note["note"]}')


def tell(out, say=print):
    say(f'{out["answers"]} answers: {out["new_pairs"]} pairs and {out["answers"] - out["new_pairs"]} repeats; '
        f'{out["skipped"]} skipped, {out["unanswered"]} of {out["shown"]} not looked at here and still sealed.')
    if out['median_choice_seconds']:
        say(f'Middle pair: {out["median_choice_seconds"]:.0f} s to the choice'
            + (f', {out["median_seconds"]:.0f} s in all.' if out['median_seconds'] else '.'))
    if not out['balanced']:
        say('NOTE: a block is not finished, so sources, sides and situations are not as even as they were planned.')
    if out['not_in_key']:
        say(f'LEFT OUT, clips not in the key: pairs {", ".join(map(str, out["not_in_key"]))}')
    if out['settings_changed']:
        say('NOTE: the settings name other measures now than when the pairs were drawn. Those of then are used.')
    if None in out['sources'].values():
        say('NOTE: who is a bot is not known here; "--bots NAMES" tells it.')
    say('')
    say('HOW MUCH THE SOURCES ARE LIKED')
    if 'liking' in out:
        tell_comparison(out['liking'], say)
        tell_differences(out['liking'], say)
    else:
        say('  Too few answers to tell.')
    row = out['people_against_bots']
    if row['for'] + row['against']:
        say(f'  Where people met bots: people liked more {row["for"]}, bots {row["against"]}, no difference '
            f'{row["ties"]} ({chance(row["p"])})' + (': not enough to tell.' if row['p'] >= LEVEL else '.'))
    if out['can_show']:
        say('')
        say('The smallest true preference that is found in 8 of 10 such tests (50 of 100 is no preference):')
        for row in out['can_show']:
            say(tell_power(row))
    parts = out['by_situation']
    for situation, result in parts.items():
        say('')
        say(f'ONLY {situation.upper()} PAIRS ({result["pairs"]}; a finding below p = {LEVEL / len(parts):.3f}, as '
            f'there are {len(parts)} such parts)')
        tell_comparison(result, say, LEVEL / len(parts))
    if out['chosen']:
        tell_measures(out['chosen_measures'], 'MEASURES NAMED BEFORE THE START', say)
    tell_measures(out['other_measures'], 'ALL OTHER MEASURES (looked at afterwards: ideas for a next test)', say)
    tell_recording(out['recording'], out.get('liking'), say)
    tell_steadiness(out, say)
    tell_said(out, say)
    say('')
    say('HOW FAR THIS GOES')
    say('  Going along is not causing: a measure found here is to be tried by changing a bot.')
    say('  Each part above is wrong in at most 5 of 100 tests, but there are several: with answers at random')
    say(f'  {FALSE_REPORTS} claims something somewhere. The first table and the measures named before are the')
    say('  main questions.')
    say('  Fine aim cannot be judged from these clips: between two updates of a recording the view goes in a straight')
    say('  line, so faster twitches are smoothed away.')


def analyze(folder, answers, until=None, bots=None, chosen=None, power=True, **counts):
    """The report's numbers for the answers in a file."""
    rows, pairs, stops, skipped = answered_pairs(folder, answers, until)
    clips, named = unseal(folder, rows, bots)
    for name in chosen or ():
        if name not in MEASURES:
            raise SettingsError(f'no measure {name!r}; "pick --measures" lists them')
    named = list(chosen) if chosen is not None else named
    records, unknown = join(rows, clips)
    out = analyse(records, named, **counts)
    decided = len(rows) + skipped
    first = {number for number, _, _ in pairs[:decided]}
    balanced = not stops or decided in stops and all(row['pair'] in first for row in rows)
    changed = chosen is None and settings_changed(folder, named)
    out.update(skipped=skipped, not_in_key=unknown, chosen=named, shown=len(pairs), unanswered=len(pairs) - decided,
               balanced=balanced, settings_changed=changed, can_show=[])
    if power and len(out['sources']) >= 2:
        planned = len({frozenset(pair[1:]) for pair in pairs})
        others = len({name for clip in clips.values() for name in clip['measures']} - set(named))
        out['can_show'] = limits(sorted({size for size in (out['new_pairs'], planned) if size >= FEWEST}),
                                 [camp == PERSON for camp in out['sources'].values()], len(named), others)
    return out


def settings_changed(folder, named):
    """Whether the settings file names other measures than the key does."""
    try:
        now = read_json(folder.settings).get('measures', [])
    except (OSError, ValueError, AttributeError):
        return False
    return now != named


def tell_plan(settings, say=print):
    """What a test can show, before it is made."""
    say('The smallest true preference that is found in 8 of 10 such tests (50 of 100 is no preference):')
    persons = [source.kind == PERSON for source in settings.sources]
    halves = sorted({settings.pairs, max(settings.block, settings.pairs // 2), 2 * settings.pairs})
    for row in limits(halves, persons, len(settings.measures), len(MEASURES) - len(settings.measures)):
        say(tell_power(row))


def write_report(out, path):
    Path(path).write_text(json.dumps(out, indent=1) + '\n', encoding='utf-8')
