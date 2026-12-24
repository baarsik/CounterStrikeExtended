"""Finds the built game and the original game data that a playtest session runs on."""
from pathlib import Path

from .session import PlaytestError

BUILD_PATTERN = 'runtime-macos-arm64-*'
# A build holds its game in runtime/<configuration>/.
GAME_PATTERN = 'runtime/*/hl'
PROGRAM_NAME = 'hl'
NOT_BUILT = 'Build the game first: python3 tools/build.py'
DATA_VARIABLE = 'CSE_GAME_DATA_DIR'
# The folders without which the game cannot start.
DATA_FOLDERS = ('cstrike', 'valve')
SUPPORT_FOLDER = Path('Library', 'Application Support')


def _games(build):
    return [program.parent for program in build.glob(GAME_PATTERN) if program.is_file()]


def _modified(game):
    """The newest of hl and the libraries, because a rebuild may leave hl as it was and replace only a library.

    Other files, such as .DS_Store, say nothing about the build.
    """
    programs = [game / PROGRAM_NAME, *game.glob('*.dylib')]
    return max(path.stat().st_mtime for path in programs if path.is_file())


def find_runtime(repository, explicit=None):
    """The folder of the newest built hl. explicit names that folder, or a build folder, instead."""
    if explicit:
        folder = Path(explicit).resolve()
        games = [folder] if (folder / PROGRAM_NAME).is_file() else _games(folder)
        missing = f'no game in {folder}: it needs {PROGRAM_NAME}, or {GAME_PATTERN}'
    else:
        builds = (Path(repository).resolve() / 'build').glob(BUILD_PATTERN)
        games = [game for build in builds for game in _games(build)]
        missing = NOT_BUILT
    if not games:
        raise PlaytestError(missing)
    return max(games, key=_modified)


def find_game_data(environment, home):
    """The first folder with the game data: the chosen one, the one the app imported, or Steam's."""
    support = Path(home) / SUPPORT_FOLDER
    chosen = environment.get(DATA_VARIABLE)
    places = [(DATA_VARIABLE, Path(chosen).resolve() if chosen else None),
              ('data imported by the app', support / 'CounterStrikeExtended' / 'GameData'),
              ('Steam', support / 'Steam' / 'steamapps' / 'common' / 'Half-Life')]
    checked = []
    for source, folder in places:
        if folder is None:
            checked.append(f'{source} is not set')
            continue
        missing = [name for name in DATA_FOLDERS if not (folder / name).is_dir()]
        if not missing:
            return folder
        checked.append(f'{source}: {folder} has no {" and no ".join(missing)}')
    raise PlaytestError('game data not found. Checked:\n  ' + '\n  '.join(checked))
