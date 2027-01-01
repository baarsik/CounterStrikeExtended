"""The programs that read recordings, film and show bots as a spectator sees people: how they are built, and where.

Nothing here changes the game that is played or its sources: the client that films is a patched copy.
"""
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

from botbrain_blind.settings import SettingsError

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / 'build/botbrain-blind'
CLIENT = OUT / 'client'
# What "build" names, and what each one makes.
PARTS = {'reader': ('hltvrows',), 'clips': ('clip', 'turn'), 'client': ('client',)}
PARSER_SOURCES = ('bit_reader', 'delta', 'demo_file', 'snapshot_builder', 'snapshot_file')
PARSER_PATCH = HERE / 'reader/parser.patch'
CLIENT_PATCH = HERE / 'film/client.patch'
SERVER_INCLUDES = ('dlls', 'common', 'engine', 'pm_shared', 'public', 'game_shared', '.')


def program(name):
    path = OUT / name
    if not path.is_file():
        part = next(part for part, made in PARTS.items() if name in made)
        raise SettingsError(f'{name} is not built: python3 tools/botbrain_blind.py build {part}')
    return path


def run(command, cwd=None, environment=None):
    done = subprocess.run([str(part) for part in command], cwd=cwd, env=environment)
    if done.returncode:
        raise SettingsError(f'failed with status {done.returncode}: {Path(str(command[0])).name}')


def apply_patch(patch, folder):
    """Applies a patch to a folder as if no repository were around it, which git would otherwise go by."""
    environment = {**os.environ, 'GIT_CEILING_DIRECTORIES': str(Path(folder).resolve().parent)}
    environment.pop('GIT_DIR', None)
    done = subprocess.run(['git', 'apply', '--whitespace=nowarn', str(patch)], cwd=folder, env=environment,
                          capture_output=True, text=True)
    if done.returncode:
        raise SettingsError(f'{patch.name} does not fit the sources any more; bring it up to date:\n'
                            + done.stderr.strip())


def copy_parser(folder):
    """The project's demo parser with parser.patch, which lets it tell shots, rounds and who a player is."""
    demo = folder / 'src/botbrain/demo'
    demo.mkdir(parents=True)
    source = ROOT / 'src/botbrain/demo'
    for path in [*source.glob('*.h'), *(source / f'{name}.cpp' for name in (*PARSER_SOURCES, 'message_parser'))]:
        shutil.copyfile(path, demo / path.name)
    apply_patch(PARSER_PATCH, folder)
    return demo


def build_reader():
    work = OUT / 'reader'
    shutil.rmtree(work, ignore_errors=True)
    demo = copy_parser(work)
    source = ROOT / 'src'
    # The patched parser's folder comes first, so that "demo/..." means the copy.
    run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-fno-exceptions', '-iquote', demo.parent, '-iquote', demo,
         '-iquote', source / 'botbrain', f'-I{source / "botbrain/include"}', f'-I{source}', '-o', OUT / 'hltvrows',
         HERE / 'reader/hltvrows.cpp', *sorted(demo.glob('*.cpp')), source / 'botbrain/map/bsp.cpp'])


def build_clips():
    need_macos('clips')
    for name in PARTS['clips']:
        run(['swiftc', '-O', '-suppress-warnings', '-o', OUT / name, HERE / f'film/{name}.swift'])


def build_client():
    """A patched copy of this checkout's last commit, built by its own tools/build.py."""
    need_macos('client')
    if not (CLIENT / '.git').exists():
        run(['git', 'worktree', 'add', '--detach', CLIENT, 'HEAD'], cwd=ROOT)
    if not (CLIENT / 'src/engine/film.cpp').exists():
        apply_patch(CLIENT_PATCH, CLIENT)
    run([sys.executable, 'tools/build.py'], cwd=CLIENT)


def build(parts):
    OUT.mkdir(parents=True, exist_ok=True)
    for part in parts:
        {'reader': build_reader, 'clips': build_clips, 'client': build_client}[part]()
        print(f'{part}: built in {OUT}')


def need_macos(what):
    if platform.system() != 'Darwin':
        raise SettingsError(f'{what}: only on macOS')


def install_spectator_view(server):
    """Puts spectator/view.cpp in front of a server folder's game module, which stays beside it as real.dylib."""
    need_macos('the spectator view')
    modules = server / 'cstrike/dlls'
    module, real, draft = modules / 'mp.dylib', modules / 'real.dylib', modules / 'view.part'
    if not real.exists():
        module.rename(real)
    includes = [f'-I{ROOT / "src" / name}' for name in SERVER_INCLUDES]
    # Loaded by the path beside it, wherever the folder lies.
    run(['clang++', '-std=c++17', '-O2', '-dynamiclib', '-w', '-D_LINUX', '-DOSX', '-D__OSX__', '-DPOSIX',
         '-fvisibility=hidden', *includes, '-install_name', '@rpath/view.dylib',
         f'-Wl,-reexport_library,{real}', '-o', draft, HERE / 'spectator/view.cpp'])
    names = subprocess.run(['otool', '-D', str(real)], capture_output=True, text=True, check=True).stdout
    run(['install_name_tool', '-change', names.split('\n')[1].strip(), '@loader_path/real.dylib', draft])
    run(['codesign', '-f', '-s', '-', draft])
    module.unlink(missing_ok=True)
    draft.replace(module)
