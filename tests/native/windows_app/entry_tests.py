"""Runs the real entry program in a stand-in app, with a stand-in Steam library and game."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import package_windows  # noqa: E402

# The Steam check ends after 10 seconds. The rest is room for a busy computer.
LIMIT = 20
WM_CLOSE = 0x10
# The buttons identify the state of the setup window. These are their names in the translations.
FOUND_NO_DATA = {'ImportAndPlay', 'OpenInSteam', 'ChooseFolder'}
DAMAGED = {'OpenDownloadPage', 'Quit'}
NOT_OWNED = {'ViewInStore', 'TryAgain'}
NOT_READY = {'OpenSteam', 'TryAgain'}
CLOSED = {'OpenSteam', 'GetSteam'}
IMPORT_AGAIN = {'ImportAgain', 'Play'}
BUTTONS = FOUND_NO_DATA | DAMAGED | NOT_OWNED | NOT_READY | CLOSED | IMPORT_AGAIN | {'Cancel'}
TRANSLATIONS = Path(__file__).resolve().parents[3] / 'src/game_app/translations'

user32 = ctypes.WinDLL('user32')
ENUMERATE = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows.argtypes = [ENUMERATE, wintypes.LPARAM]
user32.EnumChildWindows.argtypes = [wintypes.HWND, ENUMERATE, wintypes.LPARAM]
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.IsWindowVisible.argtypes = [wintypes.HWND]


def button_names():
    """The names of the buttons by their texts, for every language."""
    languages = []
    for path in sorted(TRANSLATIONS.glob('*.inc')):
        texts = re.findall(r'^CSE_TEXT\((\w+), "(.*)"\)$', path.read_text(encoding='utf-8'), re.MULTILINE)
        languages.append({text: name for name, text in texts if name in BUTTONS})
    return languages


LANGUAGES = button_names()


def named(buttons):
    """The program uses the language of Windows or of the game, so its texts can be in any language."""
    for names in LANGUAGES:
        if buttons <= names.keys():
            return {names[button] for button in buttons}
    return buttons


def text_of(window, function):
    buffer = ctypes.create_unicode_buffer(256)
    function(window, buffer, len(buffer))
    return buffer.value


def window_of(process):
    """The visible window of a process and the texts of its buttons."""
    windows = []
    buttons = set()

    def add_window(window, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value == process and user32.IsWindowVisible(window):
            windows.append(window)
        return True

    def add_button(window, _):
        if text_of(window, user32.GetClassNameW) == 'Button' and user32.IsWindowVisible(window):
            buttons.add(text_of(window, user32.GetWindowTextW))
        return True

    user32.EnumWindows(ENUMERATE(add_window), 0)
    for window in windows:
        user32.EnumChildWindows(window, ENUMERATE(add_button), 0)
    return (windows[0] if windows else None), named(buttons - {''})


def create_app(app, options):
    runtime = app / 'runtime'
    runtime.mkdir(parents=True)
    shutil.copyfile(options.entry, app / package_windows.PROGRAM)
    shutil.copyfile(options.game, runtime / 'hl.exe')
    shutil.copyfile(options.steam, runtime / 'steam_api64.dll')
    package_windows.write_file_list(app, '202612.2', 'test')
    return app


def main():
    parser = argparse.ArgumentParser()
    for name in ('root', 'entry', 'game', 'steam'):
        parser.add_argument(name, type=Path)
    options = parser.parse_args()
    shutil.rmtree(options.root, ignore_errors=True)
    options.root.mkdir(parents=True)
    root = options.root.resolve()
    app = create_app(root / 'Zoë 1', options)
    damaged = create_app(root / 'damaged', options)
    (damaged / 'runtime/hl.exe').write_bytes(b'x')
    foreign = create_app(root / 'ゲーム', options)

    def launch(index, steam, *arguments, bundle=app, data='D:\\game data'):
        output = root / f'output-{index}.txt'
        environment = {name: value for name, value in os.environ.items()
                       if not name.startswith('CSE_') and not name.startswith('Steam')}
        environment.update(CSE_STUB_STEAM=steam, CSE_USER_DATA_DIR='player', CSE_STUB_OUTPUT=str(output))
        if data:
            environment['CSE_GAME_DATA_DIR'] = data
        started = time.monotonic()
        process = subprocess.Popen([bundle / package_windows.PROGRAM, *arguments], env=environment, cwd=root)
        buttons = set()
        while time.monotonic() - started < LIMIT:
            if process.poll() is not None:
                break
            window, buttons = window_of(process.pid)
            # A window with only Cancel is still checking.
            if window and buttons - {'Cancel'}:
                # The page may still be changing.
                time.sleep(0.3)
                _, buttons = window_of(process.pid)
                user32.PostMessageW(window, WM_CLOSE, 0, 0)
                process.wait(LIMIT)
                return buttons, time.monotonic() - started
            time.sleep(0.02)
        else:
            process.kill()
            return 'still waiting', time.monotonic() - started
        # The entry program does not wait for the game.
        while not output.exists() and time.monotonic() - started < LIMIT:
            time.sleep(0.02)
        time.sleep(0.1)
        lines = output.read_text(encoding='mbcs').splitlines() if output.exists() else ['nothing']
        return lines, time.monotonic() - started

    def started(arguments, bundle=app):
        runtime = bundle / 'runtime'
        return [f'"{runtime}\\hl.exe" {arguments}', str(runtime), 'D:\\game data', str(root / 'player'), '10', '10']

    cases = {
        'ready': (dict(steam='owns-both'), started('-game cstrike')),
        'player arguments': (dict(steam='owns-both', arguments=['+connect', 'a b']),
                             started('-game cstrike +connect "a b"')),
        'Half-Life': (dict(steam='owns-both', arguments=['-game', 'valve']), started('-game valve')),
        'Half-Life not owned': (dict(steam='owns-cs', arguments=['-game', 'valve']), NOT_OWNED),
        'not owned': (dict(steam='owns-none'), NOT_OWNED),
        'no game data': (dict(steam='owns-both', data=None), FOUND_NO_DATA),
        'import again': (dict(steam='owns-both', arguments=['--cse-import-again', '-windowed']), IMPORT_AGAIN),
        'Steam closed': (dict(steam='closed'), CLOSED),
        'signed out': (dict(steam='signed-out'), NOT_READY),
        'Steam crashes': (dict(steam='crash'), NOT_READY),
        'Steam hangs': (dict(steam='hang'), NOT_READY),
        'damaged app': (dict(steam='owns-both', bundle=damaged), DAMAGED),
    }

    def run(numbered):
        index, (settings, _) = numbered
        settings = dict(settings)
        return launch(index, settings.pop('steam'), *settings.pop('arguments', []), **settings)

    failures = 0
    with ThreadPoolExecutor(len(cases)) as pool:
        results = pool.map(run, enumerate(cases.values()))
        for (name, (_, expected)), (output, seconds) in zip(cases.items(), results):
            passed = output <= expected if isinstance(output, set) and isinstance(expected, set) else output == expected
            failures += not passed
            print(f"{'PASS' if passed else 'FAIL'}: {name}: {output} ({seconds:.1f} s)")
    # The code page may lack these letters. The game then gets the short name, or the player an explanation.
    output, _ = launch('foreign', 'owns-both', bundle=foreign)
    # Windows names the only button of the explanation.
    explained = isinstance(output, set) and len(output) == 1 and not output & BUTTONS
    passed = explained or (isinstance(output, list) and output[-1] == '10' and '?' not in output[0])
    failures += not passed
    print(f"{'PASS' if passed else 'FAIL'}: folder with other letters: {output}")
    raise SystemExit(failures != 0)


if __name__ == '__main__':
    main()
