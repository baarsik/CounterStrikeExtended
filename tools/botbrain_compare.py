#!/usr/bin/env python3
"""Compare bot brain models by their losses on the same recordings.

Recordings differ far more from each other than models do, so models are
compared recording by recording: the difference of every model from the first
one, in per cent, by map and over all, with its 95 % range over matches.
docs/bot-brain.md says how to read it.

    python3 tools/botbrain_compare.py --models a.bbmodel b.bbmodel --matches split.tsv -- valid/ test/
"""
import argparse
import csv
import math
from pathlib import Path
import sys
from typing import NamedTuple, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as trainer  # noqa: E402

np = trainer.np

RANGE_CHANCE = 0.95
BISECTIONS = 60
RECORDING_COLUMN = 'sha1'
MATCH_COLUMN = 'match'
MODES = ('with previous', 'without previous')
WITH, WITHOUT = range(len(MODES))


class Difference(NamedTuple):
    percent: float
    # Half of the 95 % range; none can be told from one match.
    half_range: Optional[float]
    matches: int


def student_quantile(freedom):
    """What a Student t of so many degrees of freedom stays within with RANGE_CHANCE."""
    def chance(angle):
        # Abramowitz and Stegun 26.7.3 and 26.7.4, with t = sqrt(freedom) tan(angle).
        cosine = math.cos(angle)
        term, total = (cosine, 0.0) if freedom % 2 else (1.0, 0.0)
        for power in range(freedom % 2, freedom - 1, 2):
            total += term
            term *= cosine * cosine * (power + 1) / (power + 2)
        total *= math.sin(angle)
        return 2.0 / math.pi * (angle + total) if freedom % 2 else total

    low, high = 0.0, math.pi / 2.0
    for _ in range(BISECTIONS):
        middle = (low + high) / 2.0
        low, high = (middle, high) if chance(middle) < RANGE_CHANCE else (low, middle)
    return math.sqrt(freedom) * math.tan(low)


def paired_difference(samples, base, other, matches):
    """How far the mean loss over all samples of other lies above that of base,
    in per cent, from the losses of each recording. Recordings of one match err
    together, so the range comes from the spread between matches."""
    samples, base, other = (np.asarray(values, np.float64) for values in (samples, base, other))
    _, group = np.unique(list(matches), return_inverse=True)
    count = int(group.max()) + 1
    whole = (samples * base).sum()
    ratio = (samples * (other - base)).sum() / whole
    half_range = None
    if count > 1:
        # What each match adds beyond the common ratio, as for any ratio of sums over clusters.
        beyond = np.bincount(group, samples * (other - base - ratio * base))
        error = math.sqrt(count / (count - 1) * (beyond * beyond).sum()) / whole
        half_range = 100.0 * student_quantile(count - 1) * error
    return Difference(100.0 * ratio, half_range, count)


def read_matches(path):
    """The match of each recording from a table with the columns sha1 and match, separated by tabs."""
    with open(path, encoding='utf-8', newline='') as stream:
        reader = csv.DictReader(stream, delimiter='\t')
        if not {RECORDING_COLUMN, MATCH_COLUMN} <= set(reader.fieldnames or ()):
            raise ValueError(f'{path}: needs the columns {RECORDING_COLUMN} and {MATCH_COLUMN}')
        return {row[RECORDING_COLUMN]: row[MATCH_COLUMN] for row in reader}


def score(models, files):
    """Mean losses of the models: an array of (model, file, mode)."""
    losses = np.zeros((len(models), len(files), len(MODES)))
    for index, (network, standardize) in enumerate(models):
        for number in range(len(files)):
            parts = trainer.report(network, standardize, files, trainer.file_blocks(files, [number]))
            losses[index, number] = [sum(part.values()) for part in parts]
    return losses


def describe(difference):
    half_range = '?' if difference.half_range is None else f'{difference.half_range:.2f}'
    return f'{difference.percent:+.2f} +- {half_range}'


def difference_table(samples, places, matches, base, other, chosen, maps):
    """Lines for the maps and for all chosen recordings, from the losses of two models."""
    width = max(map(len, [*places, 'all']))
    lines = [f'{"map":{width}} {"recordings":>10} {"matches":>7} {"hours":>7} {"first":>8} {"other":>8} '
             f'{"without previous %":>20} {"with previous %":>20}']
    for name in [*maps, 'all']:
        rows = np.array([index for index in chosen if name in (places[index], 'all')], np.int64)
        if not len(rows):
            continue
        weights = samples[rows]
        means = [np.average(losses[rows, WITHOUT], weights=weights) for losses in (base, other)]
        without, with_previous = (paired_difference(weights, base[rows, mode], other[rows, mode],
                                                    [matches[row] for row in rows]) for mode in (WITHOUT, WITH))
        hours = weights.sum() * trainer.DECISION_SECONDS / trainer.SECONDS_PER_HOUR
        lines.append(f'{name:{width}} {len(rows):10} {without.matches:7} {hours:7.2f} {means[0]:8.4f} {means[1]:8.4f} '
                     f'{describe(without):>20} {describe(with_previous):>20}')
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('inputs', nargs='+', help='.bbtrain files or directories of them')
    parser.add_argument('--models', nargs='+', required=True, metavar='MODEL',
                        help='two or more model files; the others are compared with the first')
    parser.add_argument('--matches', metavar='TABLE',
                        help='tab-separated table with the columns sha1 (the recording\'s file name) and match')
    parser.add_argument('--leave-out', nargs='+', default=[], metavar='RECORDING',
                        help='recordings, by the start of their names, to leave out of a second set of numbers')
    parser.add_argument('--table', metavar='FILE', help='write the losses of every recording to this file')
    parser.add_argument('--worst', type=int, default=5, help='how many recordings with the highest losses to name')
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    if len(args.models) < 2:
        parser.error('--models needs two or more models')

    paths = trainer.expand_paths(args.inputs)
    left_out = set()
    for start in args.leave_out:
        found = {path.stem for path in paths if path.stem.startswith(start)}
        if len(found) != 1:
            parser.error(f'--leave-out: {start} fits {len(found)} recordings')
        left_out |= found
    match_of = {path.stem: path.stem for path in paths}
    if args.matches:
        try:
            known = read_matches(args.matches)
        except ValueError as error:
            parser.error(str(error))
        missing = sorted(match_of.keys() - known.keys())
        if missing:
            parser.error(f'{args.matches}: no match for {len(missing)} recordings: {", ".join(missing)}')
        match_of = known
    else:
        print('no --matches: every recording counts as a match of its own, so ranges are too narrow '
              'where players of one match recorded it')
    files = trainer.open_files(paths)
    if not files:
        parser.error('no samples in the given files')

    models = [trainer.read_model(path) for path in args.models]
    contents = {}
    for number, path in enumerate(args.models, 1):
        same = contents.setdefault(Path(path).read_bytes(), number)
        print(f'model {number}: {path}' + (f' (the same contents as model {same})' if same != number else ''))
    losses = score(models, files)
    names = [training.path.stem for training in files]
    places = trainer.map_places(files)
    matches = [match_of[name] for name in names]
    samples = np.array([training.count for training in files])

    if args.table:
        with open(args.table, 'w', encoding='utf-8', newline='') as stream:
            writer = csv.writer(stream, delimiter='\t', lineterminator='\n')
            writer.writerow(['recording', 'map', 'match', 'samples',
                             *(f'{mode} {number}' for number in range(1, len(models) + 1) for mode in MODES)])
            for index, name in enumerate(names):
                writer.writerow([name, places[index], matches[index], samples[index],
                                 *(f'{value:.6f}' for value in losses[:, index].reshape(-1))])

    broken = ~np.isfinite(losses).all(axis=2)
    if broken.any():
        print('no comparison: these losses are not finite', file=sys.stderr)
        for index in np.flatnonzero(broken.any(axis=0)):
            models_of = ', '.join(f'model {number + 1}' for number in np.flatnonzero(broken[:, index]))
            print(f'  {names[index]}: {models_of}', file=sys.stderr)
        return 1

    everything = range(len(files))
    kept = [index for index in everything if names[index] not in left_out]
    touched = {places[index] for index in everything if names[index] in left_out}
    for number in range(1, len(models)):
        print(f'\nmodel {number + 1} against model 1: difference in per cent and its 95 % range over matches; '
              f'mean losses without the previous decision')
        print('\n'.join(difference_table(samples, places, matches, losses[0], losses[number], everything,
                                         sorted(set(places)))))
        if left_out:
            print('without ' + ', '.join(sorted(left_out)))
            print('\n'.join(difference_table(samples, places, matches, losses[0], losses[number], kept,
                                             sorted(touched))))

    print('\nrecordings with the highest losses of any model without the previous decision (with it in brackets)')
    width = max(map(len, names))
    place_width = max(map(len, places))
    print(f'{"recording":{width}} {"map":{place_width}} {"samples":>8} '
          + ' '.join(f'{f"model {number}":>17}' for number in range(1, len(models) + 1)))
    for index in np.argsort(-losses[:, :, WITHOUT].max(axis=0), kind='stable')[:args.worst]:
        print(f'{names[index]:{width}} {places[index]:{place_width}} {samples[index]:8} '
              + ' '.join(f'{f"{pair[WITHOUT]:.3f} ({pair[WITH]:.3f})":>17}' for pair in losses[:, index]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
