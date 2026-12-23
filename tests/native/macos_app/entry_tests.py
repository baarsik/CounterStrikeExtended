"""Runs the real entry program in a signed stand-in app, with a stand-in Steam library."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import time

GAME = 'hl -game cstrike'
SETUP = 'CSEGameSetup'
# The Steam check ends after 10 seconds. The rest is room for a busy computer.
LIMIT = 16


def create_app(root, options):
    app = root / 'Gra ż 1.app'
    programs = app / 'Contents/MacOS'
    runtime = app / 'Contents/Resources/runtime'
    programs.mkdir(parents=True)
    runtime.mkdir(parents=True)
    shutil.copy2(options.entry, programs / 'CSEGameEntry')
    shutil.copy2(options.program, programs / 'CSEGameSetup')
    shutil.copy2(options.program, runtime / 'hl')
    shutil.copy2(options.steam, runtime / 'libsteam_api.dylib')
    (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(
        {'CFBundleExecutable': 'CSEGameEntry', 'CFBundleIdentifier': 'org.example.entry-test'}))
    for path in (runtime / 'libsteam_api.dylib', runtime / 'hl', programs / 'CSEGameSetup', app):
        subprocess.run(['codesign', '--force', '--sign', '-', path], check=True, capture_output=True)
    return app


def main():
    parser = argparse.ArgumentParser()
    for name in ('root', 'entry', 'program', 'steam'):
        parser.add_argument(name, type=Path)
    options = parser.parse_args()
    shutil.rmtree(options.root, ignore_errors=True)
    options.root.mkdir(parents=True)
    app = create_app(options.root, options)
    damaged = options.root / 'damaged.app'
    shutil.copytree(app, damaged)
    (damaged / 'Contents/Resources/runtime/extra.txt').write_text('x')

    def launch(steam, *arguments, bundle=app, data='/game data'):
        environment = {name: value for name, value in os.environ.items() if not name.startswith('CSE_')}
        environment.update(CSE_STUB_STEAM=steam, CSE_USER_DATA_DIR='player', CSE_SETUP_DONE='1')
        if data:
            environment['CSE_GAME_DATA_DIR'] = data
        started = time.monotonic()
        try:
            result = subprocess.run([bundle / 'Contents/MacOS/CSEGameEntry', *arguments], env=environment,
                                    cwd=options.root, capture_output=True, text=True, timeout=LIMIT)
            output = result.stdout.strip() or f'nothing, exit code {result.returncode}'
        except subprocess.TimeoutExpired:
            output = 'nothing, still waiting'
        return output, time.monotonic() - started

    cases = {
        'ready': (dict(steam='owns-both'), GAME + '|/game data'),
        'player arguments': (dict(steam='owns-both', arguments=['+connect', 'a b']), GAME + ' +connect a b|/game data'),
        'Half-Life': (dict(steam='owns-both', arguments=['-game', 'valve']), 'hl -game valve|/game data'),
        'Half-Life not owned': (dict(steam='owns-cs', arguments=['-game', 'valve']), SETUP + ' -game valve|/game data'),
        'not owned': (dict(steam='owns-none'), SETUP + '|/game data'),
        'no game data': (dict(steam='owns-both', data=None), SETUP + '|'),
        'Steam closed': (dict(steam='closed'), SETUP + '|/game data'),
        'signed out': (dict(steam='signed-out'), SETUP + '|/game data'),
        'Steam crashes': (dict(steam='crash'), SETUP + '|/game data'),
        'Steam hangs': (dict(steam='hang'), SETUP + '|/game data'),
        'damaged app': (dict(steam='owns-both', bundle=damaged), SETUP + '|/game data'),
    }

    def run(case):
        settings = dict(case[0])
        return launch(settings.pop('steam'), *settings.pop('arguments', []), **settings)

    # The game and the reopened app run in other directories, so both need the absolute path.
    player = f"|{options.root.resolve() / 'player'}"
    failures = 0
    with ThreadPoolExecutor(len(cases)) as pool:
        for (name, case), (output, seconds) in zip(cases.items(), pool.map(run, cases.values())):
            passed = output == case[1] + player
            failures += not passed
            print(f"{'PASS' if passed else 'FAIL'}: {name}: {output} ({seconds:.1f} s)")
    remaining = subprocess.run(['pgrep', '-f', str(app)], capture_output=True, text=True).stdout.split()
    if remaining:
        failures += 1
        print('FAIL: processes left behind:', *remaining)
        subprocess.run(['kill', '-9', *remaining], check=False)
    raise SystemExit(failures != 0)


if __name__ == '__main__':
    main()
