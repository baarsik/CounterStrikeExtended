"""Run the engine's own polygon, decal, light and WAD functions on oversized and damaged input."""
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
parser.add_argument('--output', type=Path, help='Folder for the generated files (default: surface-limits-tests in the build).')
parser.add_argument('--source-revision', help='Run each case on the functions of a Git revision and list the failures.')
parser.add_argument('--compare-revision', help='Require the same vertices as a Git revision for valid polygons.')
options = parser.parse_args()
output = (options.output or options.build / 'surface-limits-tests').resolve()
output.mkdir(parents=True, exist_ok=True)


def production(name, revision=None):
    if revision:
        return subprocess.check_output(['git', 'show', revision + ':src/engine/' + name], cwd=root).decode('cp1252')
    return (root / 'src/engine' / name).read_bytes().decode('cp1252')


def functions(text, name):
    """All definitions of a function; decals.cpp has one for the dedicated server and one for the client."""
    masked = re.sub(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
                    lambda item: ' ' * len(item.group()), text)
    found = []
    for match in re.finditer(r'(?m)^[A-Za-z_][\w \t*]*\b' + name + r'\([^;{}]*\)\s*\{', masked):
        end = match.end()
        depth = 1
        while depth:
            depth += (masked[end] == '{') - (masked[end] == '}')
            end += 1
        found.append(text[match.start():end])
    return found


def bodies(source, names, revision):
    text = production(source, revision)
    result = []
    for name in names:
        found = functions(text, name)
        if found:
            result.append(found[-1])
        elif name != 'R_AddDecalSurface':
            raise ValueError('Missing production function: ' + name)
    return '\n\n'.join(result) + '\n'


def between(source, start, end, revision):
    text = production(source, revision)
    first = text.index(start)
    return text[first:text.index(end, first)] + '\n'


def polygons(revision):
    warp = bodies('gl_warp.cpp', ['BoundPoly', 'SubdividePolygon', 'ClipSkyPolygon'], revision)
    decals = bodies('gl_rsurf.cpp', ['Inside', 'Intersect', 'SHClip', 'R_DecalVertsClip'], revision)
    # The limits and the working buffers belong to the functions.
    text = production('gl_rsurf.cpp', revision)
    limits = ''.join(line + '\n' for line in text.splitlines() if re.match(
        r'#define (MAX_DECALFACEVERT|MAX_DECALCLIPVERT|DECAL_CACHEVERTS|MAX_DECALS|MAX_OVERLAP_DECALS) ', line))
    buffers = '\n'.join(re.findall(r'(?m)^static float (?:vert|outvert)\[.*', text)) + '\n'
    undefine = ''.join('#undef ' + line.split()[1] + '\n' for line in limits.splitlines())
    return undefine + limits + buffers + warp + decals


revision = options.source_revision
(output / 'polygons.inc').write_text(polygons(revision))
(output / 'decal_pool.inc').write_text(bodies('gl_rsurf.cpp', ['R_AddDecalSurface', 'R_DecalAlloc', 'R_DecalCreate'],
                                              revision))
(output / 'lights.inc').write_text(bodies('gl_rlight.cpp', ['R_MarkLights'], revision))
(output / 'lightmaps.inc').write_text(bodies('gl_rsurf.cpp', ['GL_BuildLightmaps'], revision))
(output / 'sprite_texture.inc').write_text(bodies('r_triangle.cpp', ['R_TriangleSpriteTexture'], revision))
(output / 'tracer.inc').write_text(between('r_part.cpp', 'color24 gTracerColors[', '};', revision) + '};\n' +
                                   bodies('r_part.cpp', ['R_UserTracerParticle'], revision))
(output / 'wads.inc').write_text(
    bodies('decals.cpp', ['Draw_AllocateCacheSpace', 'Draw_CacheIndex', 'Draw_CacheWadInitFromFile',
                          'Draw_CacheReload', 'Draw_CacheGet'], revision) + bodies('wad.cpp', ['W_CleanupName'], None))
if options.compare_revision:
    (output / 'previous_polygons.inc').write_text(polygons(options.compare_revision))

entries = json.loads((options.build / 'compile_commands.json').read_text())
entry = next(e for e in entries if e['file'].endswith('/gl_rsurf.cpp'))
command = shlex.split(entry['command'])
command = command[:command.index('-o')]
index = next(i for i, arg in enumerate(command) if arg.endswith('steam_module_initializer.h'))
del command[index - 1:index + 1]
command = [arg for arg in command if arg not in ('-DNDEBUG', '-fno-exceptions')]
binary = output / 'surface_limits_tests'
command += ['-O1', '-g', '-w', '-fexceptions', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-I' + str(output), str(root / 'tests/native/surface_limits/surface_limits_tests.cpp'), '-o', str(binary)]
if revision:
    command.append('-DSURFACE_LIMITS_BASELINE')
if options.compare_revision:
    command.append('-DSURFACE_LIMITS_COMPARE')
subprocess.run(command, cwd=root, check=True)
if not revision:
    subprocess.run([str(binary)], cwd=root, check=True)
    raise SystemExit(0)

failed = 0
names = subprocess.check_output([str(binary), 'list'], text=True).splitlines()
for name in names:
    # Only the kind of each error is shown, so do not start a symbolizer for it.
    result = subprocess.run([str(binary), name], cwd=root, capture_output=True, text=True, timeout=60,
                            env={**os.environ, 'ASAN_OPTIONS': 'symbolize=0', 'UBSAN_OPTIONS': 'symbolize=0'})
    reason = next((line for line in result.stderr.splitlines()
                   if 'ERROR' in line or 'runtime error' in line or 'Assertion' in line), result.stderr[-200:])
    print('PASS' if result.returncode == 0 else 'FAIL', name, '' if result.returncode == 0 else '- ' + reason)
    failed += result.returncode != 0
print(failed, 'of', len(names), 'cases failed')
raise SystemExit(failed != 0)
