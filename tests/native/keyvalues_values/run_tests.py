"""Compile each production KeyValues copy with its owning target's flags, ASan/UBSan and a counting memory system."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess

root = Path(__file__).resolve().parents[3]
parser = argparse.ArgumentParser()
parser.add_argument('build', type=Path, help='configured macOS runtime build with compile_commands.json')
parser.add_argument('--source-revision', help='read the production KeyValues copies and their headers from this Git revision')
parser.add_argument('--case', default='all',
                    choices=['all', 'duplicate', 'reload', 'parent', 'tokens', 'findkey', 'sizes', 'depth'])
parser.add_argument('--output', type=Path, help='folder for objects and programs (default: below the build)')
args = parser.parse_args()
output = (args.output or args.build / 'keyvalues-value-tests').resolve()
output.mkdir(parents=True, exist_ok=True)

# (copy name, production source, owning target, public header, interface header, pure interface)
COPIES = [
    ('engine', 'src/engine/KeyValues.cpp', 'hw_engine', 'src/engine/vgui/KeyValues.h',
     'src/engine/IKeyValues.h', False),
    ('cstrike', 'src/cstrike/public/KeyValues.cpp', 'cs_client', 'src/cstrike/public/vgui/KeyValues.h',
     'src/engine/IKeyValues.h', False),
    ('vgui2', 'src/vgui2/src/public/KeyValues.cpp', 'vgui2', 'src/vgui2/src/public/KeyValues.h',
     'src/vgui2/src/IKeyValues.h', True),
]

entries = json.loads((args.build / 'compile_commands.json').read_text())


def owning_command(source, target):
    path = str(root / source)
    for entry in entries:
        if entry['file'] == path and f'/targets/{target}/' in entry['output']:
            command = shlex.split(entry['command'])
            command = command[:command.index('-o')]
            # Keep the POSIX CRT shims; drop the Steam module initializer, which needs the provider.
            for index in reversed([i for i, arg in enumerate(command) if arg == '-include']):
                if command[index + 1].endswith('steam_module_initializer.h'):
                    del command[index:index + 2]
            return [arg for arg in command if arg not in ('-DNDEBUG', '-fno-exceptions')]
    raise SystemExit(f'{source}: no compile command for target {target}')


def production(source):
    if not args.source_revision:
        return root / source
    copy = output / args.source_revision / source
    copy.parent.mkdir(parents=True, exist_ok=True)
    copy.write_bytes(subprocess.check_output(['git', 'show', f'{args.source_revision}:{source}'], cwd=root))
    return copy


sanitizers = ['-O1', '-g', '-fexceptions', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
failed = []
for name, source, target, header, interface, pure in COPIES:
    command = owning_command(source, target)
    # Copies read from Git keep resolving their relative includes from the original directories.
    includes = ['-I' + str((root / source).parent), '-I' + str((root / header).parent)]
    header = production(header)
    objects = []
    for unit, extra in [(production(source), []),
                        (root / 'tests/native/keyvalues_values/value_tests.cpp',
                         [f'-DKV_HEADER="{header}"', f'-DKV_INTERFACE_HEADER="{root / interface}"',
                          f'-DKV_COPY="{name}"'] + (['-DKV_PURE_INTERFACE'] if pure else []))]:
        obj = output / f'{name}-{unit.stem}.o'
        subprocess.run(command + sanitizers + includes + extra + ['-c', str(unit), '-o', str(obj)], cwd=root, check=True)
        objects.append(str(obj))
    binary = output / name
    # Save-path helpers (CUtlBuffer, wide formatting) are never called by these cases.
    subprocess.run(['c++', '-arch', 'arm64', '-fsanitize=address,undefined', '-Wl,-undefined,dynamic_lookup']
                   + objects + ['-o', str(binary)], cwd=root, check=True)
    print('RUN', binary, flush=True)
    if subprocess.run([str(binary), args.case], cwd=root).returncode != 0:
        failed.append(name)

if failed:
    raise SystemExit('FAILED: ' + ', '.join(failed))
