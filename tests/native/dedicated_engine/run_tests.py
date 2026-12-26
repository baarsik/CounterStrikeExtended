#!/usr/bin/env python3
"""Run the dedicated engine fixtures with the owning swds compile policy and its built SDL."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
root = Path(__file__).resolve().parents[3]
build = Path(sys.argv[1]).resolve()
entries = json.loads((build / 'compile_commands.json').read_text())
entry = next(e for e in entries if e['file'].endswith('/dedicated_render.cpp'))
args = shlex.split(entry['command'])
args = args[:args.index('-o')]
# The component tests replace external engine services and do not load Steam.
for flag in ('-include',):
    while flag in args:
        index = args.index(flag)
        del args[index:index+2]
args = [a for a in args if a not in ('-DNDEBUG', '-fno-exceptions')]
args += ['-fexceptions', '-Wl,-dead_strip']
sdl = next((build / 'dependencies/SDL3/lib').rglob('libSDL3.0.dylib'))
args += ['-Wl,-rpath,' + str(sdl.parent)]
out = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else build / 'dedicated-engine-tests'
out.mkdir(parents=True, exist_ok=True)
def run(command, env=None):
    print(shlex.join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), check=True, cwd=root, env=env)
# The image tests load the runtime's own Steam provider and modules beside swds.
os.environ['DYLD_LIBRARY_PATH'] = str(next((build / 'runtime').glob('*/swds.dylib')).parent)
run(args + [root / 'tests/native/dedicated_engine/studio_heap_tests.cpp', '-o', out / 'studio_heap_tests'])
run([out / 'studio_heap_tests', next((build / 'runtime').glob('*/swds.dylib'))])
print('PASS dedicated_checked_allocations (actual studio cache/heap generation)', flush=True)
run(args + [root / 'tests/native/dedicated_engine/dedicated_load_without_video.cpp',
            root / 'src/launcher/native/SocketImageOwner.cpp', sdl, '-Wl,-export_dynamic',
            '-o', out / 'dedicated_load_without_video'])
run(args + ['-dynamiclib', root / 'tests/native/dedicated_engine/forbid_video.cpp', sdl,
            '-o', out / 'forbid_video.dylib'])
# Compile the exact production function and declarations, substituting only its
# subsystem boundaries. No copy of the shutdown algorithm lives in the fixture.
source = (root / 'src/engine/host.cpp').read_text()
owned = source[:source.index('\nqboolean Host_FilterTime')]
fixture = out / 'host_shutdown_actual.cpp'
fixture.write_text(owned + '\n' + (root / 'tests/native/dedicated_engine/host_shutdown_fixture.cpp').read_text())
run(args + ['-Wno-unused-variable', '-Wno-unused-function', fixture, '-o', out / 'host_shutdown_test'])
run([out / 'host_shutdown_test'])
print('PASS native Host_Shutdown ordering, reentry, and staged GameUI/VGUI completion', flush=True)
video_forbidden = dict(os.environ, DYLD_INSERT_LIBRARIES=str(out / 'forbid_video.dylib'))
run([out / 'dedicated_load_without_video', next((build / 'runtime').glob('*/swds.dylib'))], env=video_forbidden)

run([sys.executable, root / "tests/native/dedicated_engine/run_dedicated_owner_test.py", out])
