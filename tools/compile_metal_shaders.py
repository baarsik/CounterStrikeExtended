"""Compile production Metal offline and emit a C++ byte array plus reproducible receipt."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess


def shader_sources(depfile, root):
    """Hashes the files below root that the compiler read, which excludes the toolchain's own headers."""
    rule = depfile.read_text().replace('\\\n', ' ')
    files = [Path(name).resolve() for name in shlex.split(rule.split(':', 1)[1])]
    return {path.relative_to(root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in files if path.is_relative_to(root)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--symbol', required=True, help='C++ array name; every embedded library needs its own')
    parser.add_argument('--compiler', type=Path, required=True)
    parser.add_argument('--linker', type=Path, required=True)
    parser.add_argument('--configuration', choices=['Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel'], required=True)
    parser.add_argument('--deployment-target', default='14.0')
    parser.add_argument('--fast-math', action='store_true',
                        help='for shaders that only approximate; infinities and NaN still work')
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    air = args.output.with_suffix('.air')
    depfile = args.output.with_suffix('.d')
    library = args.output.with_suffix('.metallib')
    version = subprocess.check_output([str(args.compiler), '--version'], text=True)
    math = (['-fmetal-math-fp32-functions=fast', '-fmetal-math-mode=relaxed'] if args.fast_math else
            ['-fno-fast-math', '-ffp-contract=off'])
    flags = ['-std=metal3.1', '-mmacosx-version-min=' + args.deployment_target, *math, '-Wall', '-Wextra', '-Werror']
    flags += ['-O0', '-gline-tables-only'] if args.configuration == 'Debug' else ['-O2']
    commands = [[str(args.compiler), *flags, '-MMD', '-MF', str(depfile), '-c', str(args.source), '-o', str(air)],
                [str(args.linker), str(air), '-o', str(library)]]
    for command in commands:
        subprocess.run(command, check=True)
    data = library.read_bytes()
    if data[:4] != b'MTLB':
        raise RuntimeError('Metal linker did not produce a metallib')
    lines = [', '.join('0x%02x' % byte for byte in data[index:index + 16])
             for index in range(0, len(data), 16)]
    args.output.write_text('#pragma once\n#include <cstddef>\nnamespace cse { namespace render {\n'
                           'static const unsigned char ' + args.symbol + '[] = {\n' +
                           ',\n'.join(lines) + '\n};\n} }\n')
    receipt = {'compiler_version': version.strip(), 'commands': commands,
               'sources_sha256': shader_sources(depfile, args.source.resolve().parent.parent),
               'metallib_sha256': hashlib.sha256(data).hexdigest(), 'configuration': args.configuration,
               'deployment_target': args.deployment_target}
    args.output.with_suffix('.json').write_text(json.dumps(receipt, indent=2) + '\n')


if __name__ == '__main__':
    main()
