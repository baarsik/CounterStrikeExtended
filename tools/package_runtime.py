"""What the macOS and Windows packaging scripts share: knowing which files of a runtime build may be shipped."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from binary_identity import looks_native  # noqa: E402

APP_NAME = 'Counter-Strike Extended'
# cs_server stages this file as cstrike/delta.lst.
DELTA_TABLE = 'targets/cs_server/regamedll-source/dist/delta.lst'
GAME_DATA_SUFFIXES = {'.bsp', '.wad'}


class PackagingError(Exception):
    """A problem that stops packaging, with a message for the person who runs it."""


def run(*command):
    # Git and the tools write UTF-8, whatever the system's code page is.
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding='utf-8', errors='replace')
    if result.returncode != 0:
        raise PackagingError(f'{command[0]} failed: {(result.stderr or result.stdout).strip()}')
    return result.stdout + result.stderr


def digest(path):
    return hashlib.sha256(path.read_bytes()).digest()


def known_contents(build, configuration):
    """Digests of everything the build may stage: files tracked by the repository, generated translations and the
    patched ReGameDLL delta table."""
    listing = run('git', '-C', ROOT, 'ls-files', '-z', '--recurse-submodules')
    sources = [ROOT / name for name in listing.split('\0') if name]
    translations = build / 'localization' / configuration
    sources += [translations / name for name in tree_files(translations)]
    sources.append(build / DELTA_TABLE)
    return {digest(path) for path in sources if path.is_file() and not path.is_symlink()}


def tree_files(root):
    """Relative paths of every file and symbolic link below a directory."""
    found = []
    for directory, names, files in os.walk(root):
        links = [name for name in names if (Path(directory) / name).is_symlink()]
        found += [(Path(directory) / name).relative_to(root) for name in files + links]
    return sorted(found)


def is_native(path):
    # Navigation files start with the same bytes as a 32-bit Mach-O image.
    if path.is_symlink() or not path.is_file() or path.suffix.lower() == '.nav':
        return False
    with path.open('rb') as stream:
        return looks_native(stream.read(8))


def check_runtime(runtime, known, required, is_known_path):
    """Refuse a build output that is incomplete or holds files the build did not produce. Programs and modules differ
    in every build, so is_known_path accepts them by path. All other files are known by content."""

    def is_expected(relative):
        if is_known_path(relative):
            return True
        # A tracked binary, such as a test sample, is still not a module of this build.
        path = runtime / relative
        return not path.is_symlink() and not is_native(path) and digest(path) in known

    missing = [name for name in required if not (runtime / name).is_file()]
    if missing:
        raise PackagingError('The build output is incomplete. Missing: ' + ', '.join(missing))
    files = tree_files(runtime)
    game_data = [str(path) for path in files if path.suffix.lower() in GAME_DATA_SUFFIXES]
    if game_data:
        raise PackagingError('Valve game data must not be packaged: ' + ', '.join(game_data[:5]))
    outside = [str(path) for path in files if (runtime / path).is_symlink()
               and not (runtime / path).resolve().is_relative_to(runtime.resolve())]
    if outside:
        raise PackagingError('Links leave the runtime directory: ' + ', '.join(outside[:5]))
    unexpected = [str(path) for path in files if not is_expected(path)]
    if unexpected:
        raise PackagingError('The build does not produce these files. Remove them from the runtime directory: '
                             + ', '.join(unexpected[:5]))
    return files


def read_cache(build):
    cache = {}
    for line in (build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines():
        match = re.match(r'([^#/][^:]*):[A-Z]+=(.*)', line)
        if match:
            cache[match[1]] = match[2]
    return cache
