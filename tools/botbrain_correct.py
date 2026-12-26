#!/usr/bin/env python3
"""Correct what a finished model makes of players whose weapon is not known.

No recording shows an enemy that a teammate called out, so a trained model
either ignores that such an enemy's weapon is not known, and misses a weapon it
always saw, or acts on noise. This writes a copy of the model that takes such a
player for one with a rifle, or that ignores the flag. All other decisions stay
as they are. docs/bot-brain.md compares the two ways.

    python3 tools/botbrain_correct.py policy.bbmodel corrected.bbmodel
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as trainer  # noqa: E402

np = trainer.np

# WeaponRifle of WeaponCategory in src/botbrain/features.cpp.
RIFLE = 5
LAYER_SIZES_BYTES = 8
# What becomes of a flag.
RIFLED = 'taken for a rifle'
IGNORED = 'ignored'
IGNORED_AS_RIFLE = 'ignored, as the rifle of the slot is'
LEFT = 'left ignored, as the rifle of the slot is'


def correct(data, ignore=False):
    """Corrects the bytes of a model in place. Returns the names of the flags by what became of them;
    flags that were corrected before are not among them."""
    mean, scale = np.frombuffer(data, '<f4', 2 * trainer.FEATURE_COUNT, trainer.MODEL_HEADER_BYTES).reshape(2, -1)
    sizes = trainer.MODEL_HEADER_BYTES + mean.nbytes + scale.nbytes
    inputs, outputs = map(int, np.frombuffer(data, '<u4', 2, sizes))
    first = sizes + LAYER_SIZES_BYTES
    weights = np.frombuffer(data, '<f4', inputs * outputs, first).reshape(outputs, inputs)
    bias = np.frombuffer(data, '<f4', outputs, first + weights.nbytes)

    names = trainer.feature_names()
    outcome = {}
    for flag in trainer.unknown_weapon_flags():
        rifle = names.index(names[flag].replace('.weapon0', f'.weapon{RIFLE}'))
        if ignore:
            result = IGNORED if scale[flag] != 0.0 else None
        elif scale[rifle] == 0.0:
            result = IGNORED_AS_RIFLE if scale[flag] != 0.0 else LEFT
        elif mean[flag] == 0.0 and scale[flag] == scale[rifle]:
            # Only this tool leaves a flag so: training gives one that is ever set a mean above 0. The
            # weights may differ by now, from learning by play.
            result = None
        else:
            result = RIFLED
        if result is None:
            continue
        outcome.setdefault(result, []).append(names[flag])
        if result == LEFT:
            continue

        # What the flag adds while it is 0 moves into the bias, so that nothing changes without it.
        # That is nothing for a flag that was ignored.
        bias -= weights[:, flag] * (mean[flag] * scale[flag])
        mean[flag] = 0.0
        if result == RIFLED:
            # With a mean of 0, setting this flag adds what setting the rifle's does, whatever the rifle's mean.
            scale[flag] = scale[rifle]
            weights[:, flag] = weights[:, rifle]
        else:
            scale[flag] = 0.0
    return outcome


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('model', help='model file to read; it stays as it is')
    parser.add_argument('output', help='model file to write; it must not exist yet')
    parser.add_argument('--ignore', action='store_true',
                        help='ignore that a weapon is not known, instead of taking it for a rifle')
    args = parser.parse_args(argv)
    if np is None:
        parser.error('numpy is required')
    try:
        trainer.read_model(args.model)  # Refuses what is not a whole model of these features.
    except (OSError, ValueError) as error:
        parser.error(str(error))
    data = bytearray(Path(args.model).read_bytes())
    outcome = correct(data, args.ignore)
    if not outcome.keys() - {LEFT}:
        parser.error(f'{args.model}: nothing to correct, '
                     + ('it ignores unknown weapons already' if args.ignore else
                        'its flags were corrected already or belong to slots whose rifle is ignored'))
    try:
        stream = open(args.output, 'xb')
        try:
            with stream:
                stream.write(data)
        except BaseException:
            Path(args.output).unlink()  # Half a model.
            raise
    except OSError as error:
        parser.error(str(error))
    for result, flags in outcome.items():
        print(f'{result}: {", ".join(flags)}')
    print(f'wrote {args.output}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
