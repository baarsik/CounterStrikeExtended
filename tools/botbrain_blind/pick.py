"""Reads the recordings, finds the moments, draws the pairs and measures the clips."""
import collections
import copy
import json
import re
import secrets
import subprocess

import numpy as np

from botbrain_blind import measures, moments, pairing, programs, rows
from botbrain_blind.names import MEASURES
from botbrain_blind.settings import BOT, PERSON, SettingsError, read_json, stamp, write_json

# What moments.py finds changes with this; a recording's moments made by another one are found anew.
MOMENTS_VERSION = 2
SEED_BYTES = 16
# Milliseconds between updates that recordings may differ by before they look different by that alone.
MOST_RHYTHM_APART = 5.0
RHYTHM_STEP = 10            # milliseconds, by which recordings are counted for the one who reads
NOT_FILMED = ['not filmed']
# For confirm(): seconds over which it takes a speed, which from one update to the next is mere noise where updates
# come every 10 ms, and by which the round's clock may be off when a server sends it again.
SPEED_SECONDS, CLOCK_OFF = 0.2, 2.5
# moments.py looks every 0.05 s, so a glimpse of an enemy between two looks, or a shot at the very edge, may escape it.
GLIMPSE, EDGE = 0.1, 0.05
CLIP_ID = re.compile(r'[0-9a-f]{16}')
# How the reader begins what it says of the map or of the file it writes, not of the recording.
READER_FAILED = ('map:', 'cannot write')


class Unreadable(Exception):
    """A recording that is cut short or broken."""


def recordings_of(source, folder, settings, left_out):
    """The demos of a source that the client can play on the map: its games, or the people's recordings. left_out
    counts the others by why."""
    if source.kind == BOT:
        found = sorted(folder.games.glob(f'{source.name}-*.dem'))
        if not found:
            raise SettingsError(f'{source.name}: no recorded games; run "record" first')
    else:
        found = []
        for path in source.recordings:
            if path.is_dir():
                found += sorted(path.glob('*.dem'))
            elif path.is_file():
                found.append(path)
            else:
                raise SettingsError(f'{source.name}: {path} is not there')
    plays = []
    for path in found:
        if rows.map_of(path) != settings.map:
            left_out['not on this map'] += 1
        elif rows.protocol_of(path) != rows.PROTOCOL:
            left_out[f'not of protocol {rows.PROTOCOL}'] += 1
        else:
            plays.append(path)
    if len({path.stem for path in plays}) < len(plays):
        raise SettingsError(f'{source.name}: two recordings have one name')
    return plays


def read_recording(demo, source, folder, settings):
    """(rows file, moments, people, seconds between updates) of a recording, each step only if it is not done yet for
    this very file and map."""
    made = folder.rows / source.name / f'{demo.stem}.rows'
    made_of = made.with_suffix('.json')
    files = [stamp(demo), stamp(settings.bsp)]
    if not made.exists() or not made_of.exists() or read_json(made_of) != files:
        made.parent.mkdir(parents=True, exist_ok=True)
        draft = made.with_suffix('.part')
        done = subprocess.run([str(programs.program('hltvrows')), str(demo), str(draft), str(settings.bsp)],
                              capture_output=True, text=True, errors='replace')
        if done.returncode:
            draft.unlink(missing_ok=True)
            why = done.stderr.strip()[-200:]
            if why.startswith(READER_FAILED):
                raise SettingsError(why)
            raise Unreadable(why or f'the reader ended with status {done.returncode}')
        draft.replace(made)
        write_json(made_of, files)

    kept = folder.moments / source.name / f'{demo.stem}.npz'
    wanted = {'version': MOMENTS_VERSION, 'seconds': settings.clip_seconds, 'files': files}
    if kept.exists():
        with np.load(kept) as data:
            about = json.loads(str(data['about']))
            if all(about.get(name) == value for name, value in wanted.items()):
                return made, data['moments'], about['people'], about['update_seconds']
    players, marks = rows.read(made)
    if not len(players):
        raise Unreadable('no players in it')
    found, people = moments.moments_of(0, players, marks, float(settings.clip_seconds))
    about = {**wanted, 'people': people, 'update_seconds': rows.update_seconds(players)}
    kept.parent.mkdir(parents=True, exist_ok=True)
    np.savez(kept, moments=found, about=json.dumps(about))
    return made, found, people, about['update_seconds']


def read_source(source, folder, settings, say):
    """The eligible moments of a source with their kinds, its recordings, and the milliseconds between the updates of
    each. Recordings that cannot be used are left out and counted."""
    recordings, all_moments, all_people, rhythms = [], [], [], []
    left_out = collections.Counter()
    for demo in recordings_of(source, folder, settings, left_out):
        try:
            made, found, people, seconds = read_recording(demo, source, folder, settings)
        except Unreadable as error:
            say(f'{source.name}: {demo.name} cannot be read: {error}')
            left_out['unreadable'] += 1
            continue
        rhythm = 1000 * (seconds or 0)
        if source.update_ms and not source.update_ms[0] <= rhythm <= source.update_ms[1]:
            left_out['with other times between updates than "update_ms"'] += 1
            continue
        number = len(recordings)
        found = found.copy()
        found['recording'] = number
        recordings.append({'demo': str(demo), 'rows': str(made.relative_to(folder.sealed)), 'file': stamp(demo)[1:]})
        all_moments.append(found)
        all_people += [{**one, 'recording': number} for one in people]
        rhythms.append(rhythm)
    if left_out:
        many = sum(left_out.values())
        say(f'{source.name}: {many} of {many + len(recordings)} recordings left out: '
            + ', '.join(f'{many} {why}' for why, many in left_out.items()))
    if not recordings:
        raise SettingsError(f'{source.name}: no recording that can be used')
    kept, kinds, reasons = pairing.eligible(source.kind, np.concatenate(all_moments), all_people, settings.clip_seconds)
    say(f'{source.name}: {len(recordings)} recordings, {len(all_people)} players, {int((kinds == 0).sum())} calm and '
        f'{int((kinds == 1).sum())} fight moments; left out '
        + (', '.join(f'{why} {many}' for why, many in reasons.items()) or 'none'))
    steps = collections.Counter(round(rhythm) // RHYTHM_STEP * RHYTHM_STEP for rhythm in rhythms)
    say(f'{source.name}: time between updates ' + ', '.join(
        f'{step} to {step + RHYTHM_STEP - 1} ms in {many}' for step, many in sorted(steps.items())))
    return kept, kinds, recordings, rhythms


def tell_rhythm(sources, rhythms, say):
    """The time between updates is the one trace of the source in a clip that is not play."""
    every = [rhythm for many in rhythms for rhythm in many]
    of_bots = [rhythm for source, many in zip(sources, rhythms) if source.kind == BOT for rhythm in many]
    middle = float(np.median(of_bots or every))
    apart = sum(abs(rhythm - middle) > MOST_RHYTHM_APART for rhythm in every)
    if apart:
        say(f'NOTE: {apart} of {len(every)} recordings have times between updates more than {MOST_RHYTHM_APART:.0f} ms '
            f'off the {middle:.0f} ms of the middle {"game of the bots" if of_bots else "recording"}. That is a trace '
            'of the source that is not play. "update_ms" of a source of people leaves out what is far off, for example '
            f'"update_ms": [{middle - RHYTHM_STEP:.0f}, {middle + RHYTHM_STEP:.0f}].')


def refuse_filmed(folder):
    """Hours of filming shall not be lost by a word typed twice."""
    clips = folder.read_key()['clips'] if folder.key.exists() else {}
    if filmed := sum((folder.clips / f'{name}.mp4').exists() for name in clips):
        raise SettingsError(f'{filmed} clips are filmed for the pairs that were drawn before. "pick --again" draws new '
                            'pairs and deletes those clips.')


def forget(folder, clips):
    """Deletes what was made of the clips of an earlier choice: all under an id that is none of these."""
    for place, kind in ((folder.clips, 'mp4'), (folder.replaced, 'mp4'), (folder.logs, 'log'), (folder.moved, 'npz')):
        for path in place.glob(f'*.{kind}'):
            if CLIP_ID.fullmatch(path.stem) and path.stem not in clips:
                path.unlink()
    for path in (folder.checks, folder.controls):
        path.unlink(missing_ok=True)


def draft_of(folder):
    """The same folder with other files for the key and what the page shows, which are not in force yet."""
    draft = copy.copy(folder)
    draft.key, draft.pairs = folder.sealed / 'draft-key.json', folder.sealed / 'draft-pairs.json'
    return draft


def put_in_force(folder, key):
    """Writes the key and what the page shows, if confirm() finds nothing wrong with them. Otherwise all stays."""
    draft = draft_of(folder)
    write_json(draft.key, key)
    write_json(draft.pairs, pairing.shown_pairs(key))
    try:
        confirm(draft)
    except AssertionError as error:
        for path in (draft.key, draft.pairs):
            path.unlink()
        raise SettingsError(f'The choice does not hold against the recordings: {error}. Nothing was changed. Run the '
                            'step again; if it comes back, the tool has a fault.') from error
    draft.key.replace(folder.key)
    draft.pairs.replace(folder.pairs)


def pick(folder, settings, again=False, say=print, seed=None):
    """Draws the pairs and writes the key, the measures and what the page shows.

    The seed is made anew each time and stands in the key alone. The plan of sources and sides comes from it before any
    recording does, so whoever knew it would know the sources, and an id never stands for two moments."""
    folder.refuse_with_answers('draw pairs')
    if not again:
        refuse_filmed(folder)
    if settings.bsp is None or not settings.bsp.is_file():
        raise SettingsError(f'bsp: no map file at {settings.bsp}')
    read = [read_source(source, folder, settings, say) for source in settings.sources]
    tell_rhythm(settings.sources, [rhythms for *_, rhythms in read], say)

    def demo_time(path, start):
        players, _ = rows.read(folder.sealed / path)
        return float(players['demo'][np.searchsorted(players['server'].astype(float), start)])

    plan = pairing.Plan(settings.pairs, settings.block, settings.repeats, settings.repeat_gap)
    try:
        key = pairing.make_key(settings.sources, [(kept, kinds) for kept, kinds, *_ in read],
                               [recordings for _, _, recordings, _ in read], plan, float(settings.clip_seconds),
                               seed or secrets.token_hex(SEED_BYTES), demo_time)
    except RuntimeError as error:
        raise SettingsError(str(error)) from error
    # Named here, before anybody has answered; what the settings say later does not count.
    key['chosen_measures'] = settings.measures
    measured = measure_clips(folder, key)
    put_in_force(folder, key)
    write_json(folder.measures, {'names': MEASURES, 'clips': measured})
    forget(folder, key['clips'])
    stops = pairing.shown_pairs(key)['stops']
    say(f'{len(key["pairs"])} pairs to show, {settings.repeats} of them repeats; blocks end after '
        f'{", ".join(map(str, stops))}. {len(key["clips"])} clips to film, '
        f'{2 * len(key["spare_pairs"])} of them spare.')


def by_recording(clips):
    """(rows, marks, {id: clip}) for each recording of the clips, one at a time."""
    groups = {}
    for name, clip in clips.items():
        groups.setdefault(clip['rows'], {})[name] = clip
    return sorted(groups.items())


def measure_clips(folder, key):
    result = {}
    for path, clips in by_recording(key['clips']):
        players, _ = rows.read(folder.sealed / path)
        for name, clip in clips.items():
            result[name] = measures.of_clip(players, clip)
    return dict(sorted(result.items()))


def confirm(folder):
    """Looks at the choice anew: the page's file, the key, and every clip in its recording, by code that shares none
    with moments.py. Raises AssertionError with what is wrong, in ids and pair numbers only."""
    key, shown = read_json(folder.key), read_json(folder.pairs)
    clips, pairs = key['clips'], key['pairs']
    plan = pairing.Plan(**key['plan'])

    def hold(true, what):
        if not true:
            raise AssertionError(what)

    hold(set(shown) == {'pairs', 'stops'} and all(set(row) == {'pair', 'a', 'b'} for row in shown['pairs']),
         'pairs.json holds more than numbers and ids')
    hold([tuple(row[name] for name in ('pair', 'a', 'b')) for row in shown['pairs']]
         == [tuple(row[name] for name in ('pair', 'a', 'b')) for row in pairs], 'pairs.json is not that of the key')
    hold(all(CLIP_ID.fullmatch(name) for name in clips), 'an id is not 16 random digits')
    first = [pair for pair in pairs if pair['repeat_of'] is None]
    hold(len(first) == plan.pairs and len(pairs) == plan.pairs + plan.repeats == plan.stops()[-1],
         'the number of pairs')
    sources = key['sources']
    # A pair that was replaced can be of the other team, so the plan is held only before that.
    if not key.get('replaced'):
        places = [(*(sources.index(one) for one in pair['sources']), pairing.KINDS.index(pair['situation']),
                   1 if pair['team'] == 'T' else 2) for pair in first]
        hold(pairing.even(places, len(sources), plan), 'the blocks are not even')
    by_number = {pair['pair']: pair for pair in pairs}
    for pair in pairs:
        old = by_number.get(pair['repeat_of'])
        hold(old is None or (pair['a'], pair['b']) == (old['b'], old['a']) and pair['pair'] - old['pair'] >= plan.gap,
             f'pair {pair["pair"]}: not the repeat it should be')
    used = [pair[side] for pair in first + key['spare_pairs'] for side in 'ab']
    hold(len(set(used)) == len(used) and set(used) == set(clips), 'a clip stands in two pairs or in none')
    seen = set()
    for name, clip in clips.items():
        who = clip['person'] if key['kinds'][clip['source']] == PERSON else (clip['rows'], clip['person'])
        hold(who not in seen and (clip['rows'], clip['slot']) not in seen, f'clip {name}: a player comes twice')
        seen |= {who, (clip['rows'], clip['slot'])}
    for path, group in by_recording(clips):
        players, marks = rows.read(folder.sealed / path)
        for name, clip in group.items():
            confirm_clip(players, marks, name, clip, hold)


def same_round(marks, begin, end):
    """Whether nobody wins and no other round begins between two times. Some servers send the time that is left again in
    the middle of a round, which then agrees with the time sent before."""
    before = marks[marks['server'] < end]
    if ((before['server'] > begin) & (before['kind'] == rows.ROUND_END)).any():
        return False
    clock = before[before['kind'] == rows.ROUND_TIME]
    left = clock['value'] + clock['server'].astype(float)
    again = np.flatnonzero(clock['server'] > begin)
    return all(at > 0 and abs(left[at] - left[at - 1]) <= CLOCK_OFF for at in again)


def confirm_clip(players, marks, name, clip, hold):
    """Whether a clip shows one living player in one round, calm or in a fight as the key says."""
    begin, seconds = clip['start'], clip['seconds']
    end = begin + seconds
    inside = players[(players['entity'] == clip['slot']) & (players['server'] >= begin - 0.1)
                     & (players['server'] <= end + 0.1)]
    times = inside['server'].astype(float)
    hold(len(times) and times[0] <= begin and times[-1] >= end and np.diff(times).max() < moments.MAX_GAP + 1e-3,
         f'clip {name}: gaps in the recording')
    hold((inside['alive'] == 1).all() and {f'{who:08x}' for who in inside['person'].tolist()} == {clip['person']}
         and set(inside['team'].tolist()) == {1 if clip['team'] == 'T' else 2}, f'clip {name}: not one living player')
    way = np.hypot(np.diff(inside['x'].astype(float)), np.diff(inside['y'].astype(float)))
    hold(way.max() <= moments.MAX_STEP, f'clip {name}: a leap')
    hold(same_round(marks, begin, end), f'clip {name}: a round ends')
    shots, seen = int(inside['shots'].sum()), float((inside['inView'] > 0).mean() * seconds)
    if clip['situation'] == 'calm':
        at = np.arange(begin, end, SPEED_SECONDS)
        x, y = (np.interp(at, times, inside[axis].astype(float)) for axis in 'xy')
        fast = float((np.hypot(np.diff(x), np.diff(y)) / SPEED_SECONDS > moments.MOVING).mean())
        shots = inside['shots'][(times > begin + EDGE) & (times < end - EDGE)].any()
        hold(not shots and seen < GLIMPSE and fast > 0.8 * pairing.CALM_MOVING, f'clip {name}: not calm')
    else:
        hold(shots > 0 or seen > 0.8 * pairing.FIGHT_VIEW, f'clip {name}: no fight')


def bad_clips(key, checks):
    """Every clip of the key with a fault, or that was not looked at, and why."""
    return {name: checks[name]['faults'] if name in checks else NOT_FILMED for name in key['clips']
            if name not in checks or checks[name]['faults']}


def replace(folder, say=print):
    """Puts a spare pair in the place of every pair with a faulty clip: one of the same two sources and situation, drawn
    with the pairs, and of the same team if there is one. Nobody looks at the clips for it."""
    folder.refuse_with_answers('replace pairs')
    key = folder.read_key()
    if not folder.checks.exists():
        raise SettingsError('nothing is checked yet; run "check" first')
    bad = bad_clips(key, read_json(folder.checks))
    clips, spares = key['clips'], key['spare_pairs']
    log = key.setdefault('replaced', [])
    for pair in [pair for pair in key['pairs'] if pair['repeat_of'] is None]:
        old = pair['a'], pair['b']
        why = {name: bad[name] for name in old if name in bad}
        if not why:
            continue
        fit = [spare for spare in spares if set(spare['sources']) == set(pair['sources'])
               and spare['situation'] == pair['situation'] and spare['a'] not in bad and spare['b'] not in bad]
        fit.sort(key=lambda spare: spare['team'] != pair['team'])
        if not fit:
            raise SettingsError(f'no spare for pair {pair["pair"]}: film it again, or draw new pairs with '
                                '"pick --again"')
        new = fit[0]
        spares.remove(new)
        a, b = (new['a'], new['b']) if new['sources'] == pair['sources'] else (new['b'], new['a'])
        for shown in key['pairs']:
            if {shown['a'], shown['b']} == set(old):
                shown['a'], shown['b'] = (a, b) if shown['repeat_of'] is None else (b, a)
                shown['team'] = new['team']
        clips[a]['spare'] = clips[b]['spare'] = False
        log.append({'pair': pair['pair'], 'in': [a, b],
                    'out': {name: {**clips.pop(name), 'faults': why.get(name, [])} for name in old}})
        say(f'pair {pair["pair"]}: a spare pair in its place ('
            + '; '.join(', '.join(faults) for faults in why.values()) + ')')
    # Faulty spares are of no use either; those that were not filmed may still be.
    faulty = {name for name in bad if bad[name] != NOT_FILMED}
    for spare in [spare for spare in spares if faulty & {spare['a'], spare['b']}]:
        spares.remove(spare)
        log.append({'spare': True, 'out': {name: {**clips.pop(name), 'faults': bad.get(name, [])}
                                           for name in (spare['a'], spare['b'])}})
    if not log:
        say('Every clip is in order.')
        return
    put_in_force(folder, key)
    # What is not shown shall not lie beside what is.
    folder.replaced.mkdir(parents=True, exist_ok=True)
    for name in {name for entry in log for name in entry['out']}:
        if (left := folder.clips / f'{name}.mp4').exists():
            left.replace(folder.replaced / left.name)
    say(f'{len(spares)} spare pairs are left.')
