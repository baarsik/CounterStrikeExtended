"""Run the actual studio/sprite loaders with controlled allocator/upload boundaries."""
from pathlib import Path
import argparse
import json
import os
import re
import shlex
import subprocess

root = Path(__file__).resolve().parents[3]
parser = argparse.ArgumentParser()
parser.add_argument('build', type=Path)
parser.add_argument('--baseline', action='store_true')
parser.add_argument('--heap-only', action='store_true')
parser.add_argument('--boundaries-only', action='store_true')
parser.add_argument('--source-revision', help='Read production loader bodies from a Git revision (for baseline RED).')
parser.add_argument('--case', default='all')
parser.add_argument('--assets', type=Path)
parser.add_argument('--studio-models-only', action='store_true')
parser.add_argument('--studio-case', help='Run one case of the studio model tests, or each on its own with "each".')
parser.add_argument('--mode', choices=['hardware', 'software', 'both'], default='both')
parser.add_argument('--output', type=Path, help='folder for generated files and programs (default: below the build)')
options = parser.parse_args()
build = options.build.resolve()
output = (options.output or build / 'model-loading-tests').resolve()
output.mkdir(parents=True, exist_ok=True)
def production(name):
    if options.source_revision:
        return subprocess.check_output(['git', 'show', options.source_revision + ':src/engine/' + name],
                                       cwd=root, text=True)
    return (root / 'src/engine' / name).read_text()

(output / 'studio_loader.inc').write_text(production('l_studio.cpp'))
(output / 'studio_renderer.inc').write_text(production('r_studio.cpp'))


def string_functions():
    # The renderer uses the engine's own string and memory functions, with their handling of null and of bad sizes.
    text = production('common.cpp')
    constants = ''.join(line + '\n' for line in text.splitlines()
                        if line.startswith('static constexpr') and line.split('=')[0].split()[-1] in
                        ('STRING_NOT_EQUAL', 'CASE_INSENSITIVE_COMPARE_LIMIT', 'MEMORY_WORD_BYTES',
                         'MEMORY_WORD_SHIFT', 'MEMORY_WORD_ALIGNMENT_MASK'))
    names = ('Q_memset', 'Q_memcpy', 'Q_strcpy', 'Q_strncpy', 'Q_strlen', 'Q_strcmp', 'Q_strncmp', 'Q_strcasecmp',
             'Q_strncasecmp', 'Q_strnicmp', 'Q_atoi', 'Q_memcmp', 'Q_strstr')
    bodies = []
    for name in names:
        match = re.search(r'^[a-z][^\n;=]*\b' + name + r'\([^;{]*\)\s*\{.*?^\}\n', text, re.M | re.S)
        assert match, name
        bodies.append(match.group(0))
    return constants + '\n'.join(bodies)


def studio_models(mode):
    entry = next(e for e in entries if e['file'].endswith('/src/engine/r_studio.cpp') and
                 ('-DCSE_DEDICATED_ENGINE' in e['command']) == (mode == 'software'))
    args = shlex.split(entry['command'])
    args = args[:args.index('-o')]
    args = [arg for arg in args if arg not in ('-DNDEBUG', '-fno-exceptions')]
    index = next(i for i, arg in enumerate(args) if arg.endswith('steam_module_initializer.h'))
    del args[index - 1:index + 1]
    (output / 'engine_strings.inc').write_text(string_functions())
    binary = output / (mode + '-studio-models')
    # Structures in a file have no alignment guarantee; the engine reads them in place on every platform. Damaged
    # triangle counts can overflow the statistics the renderer keeps, which nothing reads back.
    subprocess.run(args + ['-O1', '-g', '-w', '-fexceptions', '-fsanitize=address,undefined',
                   '-fno-sanitize=alignment,vptr,function,signed-integer-overflow', '-fno-sanitize-recover=all', '-I' + str(output),
                   str(root / 'tests/native/model_loading/studio_model_tests.cpp'),
                   str(root / 'src/engine/mathlib.cpp'), '-o', str(binary)],
                   cwd=root, check=True)
    print('RUN', binary, flush=True)
    if options.studio_case != 'each':
        subprocess.run([str(binary)] + ([options.studio_case] if options.studio_case else []), cwd=root, check=True)
        return
    names = subprocess.check_output([str(binary), 'list'], text=True).splitlines()
    failed = 0
    for name in names:
        # Only the kind of each error is shown, so do not start a symbolizer for it.
        result = subprocess.run([str(binary), name], cwd=root, capture_output=True, text=True,
                                env={**os.environ, 'ASAN_OPTIONS': 'symbolize=0', 'UBSAN_OPTIONS': 'symbolize=0'})
        reason = next((line for line in result.stderr.splitlines()
                       if 'ERROR' in line or 'runtime error' in line or 'Assertion' in line), result.stderr[-200:])
        print('PASS' if result.returncode == 0 else 'FAIL', name, '' if result.returncode == 0 else '- ' + reason)
        failed += result.returncode != 0
    print(failed, 'of', len(names), 'cases failed')
    if failed:
        raise SystemExit(1)


zone = production('zone.cpp')
hunk_start = zone.index('void* Hunk_AllocName(')
cache_start = zone.index('void* Cache_Alloc(')
hunk_expression = next(line.strip() for line in zone[hunk_start:].splitlines() if 'size = sizeof( hunk_t )' in line)
temp_start = zone.index('void* Hunk_TempAlloc(')
temp_expression = next(line.strip() for line in zone[temp_start:].splitlines() if 'size = ( size + 15 )' in line)
cache_expression = next(line.strip() for line in zone[cache_start:].splitlines() if 'size = ( size + sizeof( cache_system_t )' in line)
(output / 'allocator_expressions.inc').write_text(
    'static int ActualHunkTotal(int size) {\n    ' + hunk_expression + '\n    return size;\n}\n' +
    'static int ActualCacheTotal(int size) {\n    ' + cache_expression + '\n    return size;\n}\n' +
    'static int ActualTemporaryHunkPayload(int size) {\n    ' + temp_expression + '\n    return size;\n}\n')
entries = json.loads((build / 'compile_commands.json').read_text())
if not options.baseline and not options.heap_only and not options.boundaries_only:
    for mode in ('hardware', 'software'):
        if options.mode in ('both', mode):
            studio_models(mode)
if options.studio_models_only:
    raise SystemExit(0)
for mode, source in [('hardware', 'gl_model.cpp'), ('software', 'model.cpp')]:
    if options.heap_only or options.mode not in ('both', mode):
        continue
    entry = next(e for e in entries if e['file'].endswith('/src/engine/' + source))
    args = shlex.split(entry['command'])
    args = args[:args.index('-o')]
    while '-include' in args:
        index = args.index('-include')
        del args[index:index + 2]
    args = [arg for arg in args if arg not in ('-DNDEBUG', '-fno-exceptions')]
    if not options.baseline:
        boundary = output / (mode + '-allocation-boundaries')
        subprocess.run(args + ['-O1', '-g', '-fexceptions', '-fsanitize=address,undefined',
                       '-fno-sanitize-recover=all', '-I' + str(output),
                       str(root / 'tests/native/model_loading/allocation_boundary_tests.cpp'),
                       '-o', str(boundary)], cwd=root, check=True)
        subprocess.run([str(boundary)], cwd=root, check=True)
    if options.boundaries_only:
        continue
    text = production(source)
    start = text.index('static void* LoadSpriteFrame(') if mode == 'hardware' else text.index('void* Mod_LoadSpriteFrame(')
    end = text.index('/*\n=================\nMod_FloodFillSkin', start) if mode == 'hardware' else text.index('/*\n=================\nMod_LoadAliasFrame', start)
    (output / 'sprite_loader.inc').write_text(text[start:end])
    binary = output / mode
    command = args + ['-O1', '-g', '-fexceptions', '-fsanitize=address,undefined',
                      '-fno-sanitize-recover=all', '-I' + str(output)]
    if options.baseline:
        command += ['-DMODEL_LOADING_BASELINE']
    command += [str(root / 'tests/native/model_loading/model_loading_tests.cpp'), '-o', str(binary)]
    subprocess.run(command, cwd=root, check=True)
    command = [str(binary), options.case]
    if options.assets:
        command += [str(options.assets.resolve())]
    print('RUN', shlex.join(command), flush=True)
    subprocess.run(command, cwd=root, check=True)

if options.boundaries_only:
    raise SystemExit(0)

common = production('common.cpp')
start = common.index('enum\n{\n\tLOADFILE_ZONE')
end = common.index('byte* COM_LoadHunkFile(', start)
# Select the real legacy/native preprocessor branch while retaining the host ABI and sanitizers.
(output / 'heap_reader.inc').write_text(common[start:end].replace('INTPTR_MAX > INT32_MAX', 'MODEL_TEST_NATIVE'))
for native in (0, 1):
    binary = output / ('heap-reader-' + str(native))
    command = ['/usr/bin/c++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-DMODEL_TEST_NATIVE=' + str(native), '-I' + str(output),
               str(root / 'tests/native/model_loading/heap_reader_tests.cpp'), '-o', str(binary)]
    subprocess.run(command, cwd=root, check=True)
    print('RUN', binary, flush=True)
    subprocess.run([str(binary)], cwd=root, check=True)

if not options.baseline and not options.heap_only:
    entry = next(e for e in entries if e['file'].endswith('/src/engine/model.cpp'))
    consumer_args = shlex.split(entry['command'])
    consumer_args = consumer_args[:consumer_args.index('-o')]
    while '-include' in consumer_args:
        index = consumer_args.index('-include')
        del consumer_args[index:index + 2]
    consumer_args = [arg for arg in consumer_args if arg not in ('-DNDEBUG', '-fno-exceptions')]
    for name in ('studio_cache_tests.cpp', 'studio_heap_tests.cpp'):
        subprocess.run(consumer_args + ['-fexceptions', '-fsyntax-only',
                       str(root / 'tests/native/dedicated_engine' / name)], cwd=root, check=True)
        print('PASS direct loader consumer compilation:', name, flush=True)
