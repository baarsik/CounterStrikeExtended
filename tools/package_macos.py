#!/usr/bin/env python3
"""Assemble Counter-Strike Extended.app from a macOS runtime build, and optionally a disk image.

Everything in the app comes from the build output or the repository. Valve's maps and texture archives are
refused: the app imports them from the player's own Steam copy. The script never changes an installed app and
refuses to replace an existing one.

Without --identity the app gets ad hoc signatures and runs only on this Mac. For a release, configure the build
with the same identity in CSE_MACOS_CODESIGN_IDENTITY, because the build signs the images whose hashes the
launchers pin.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import hashlib
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from binary_identity import looks_native, require_architecture  # noqa: E402

APP_NAME = 'Counter-Strike Extended'
IMAGE_NAME = 'Counter-Strike-Extended.dmg'
RESOURCES = ROOT / 'src/deploy/macos'
BROWSER_HOST = 'cse_cef_host.app'
PROGRAMS = ('CSEGameEntry', 'CSEGameSetup')
SIGNING_JOBS = 6

# The launchers pin the SHA-256 of these images, so signing them again would stop the game from starting.
PINNED_IMAGES = {'hw.dylib', 'swds.dylib', 'vgui.dylib', 'vgui2.dylib', 'filesystem_stdio.dylib'}
REQUIRED_FILES = (
    'hl', 'hlds', 'hltv', 'hw.dylib', 'swds.dylib', 'vgui.dylib', 'vgui2.dylib', 'filesystem_stdio.dylib',
    'tier0.dylib', 'Core.dylib', 'DemoPlayer.dylib', 'proxy.dylib', 'a3dapi.dylib', 'libsteam_api.dylib',
    'libSDL3.0.dylib', 'cstrike/cl_dlls/client.dylib', 'cstrike/dlls/mp.dylib', 'valve/cl_dlls/client.dylib',
    'valve/cl_dlls/GameUI.dylib', 'valve/cl_dlls/particleman.dylib', 'valve/dlls/hl.dylib',
    f'{BROWSER_HOST}/Contents/MacOS/cse_cef_host',
    f'{BROWSER_HOST}/Contents/Resources/LICENSE.cef-provider.txt',
)
# Programs and modules differ in every build, so they are known by path. All other files are known by content.
MODULES = {name for name in REQUIRED_FILES if not name.startswith(BROWSER_HOST)} | {
    'libcse_font_registration.dylib', 'libmpg123.dylib', 'cstrike/dlls/cs.dylib'}
# cs_server stages this file as cstrike/delta.lst.
DELTA_TABLE = 'targets/cs_server/regamedll-source/dist/delta.lst'
GAME_DATA_SUFFIXES = {'.bsp', '.wad'}


class PackagingError(Exception):
    """A problem that stops packaging, with a message for the person who runs it."""


def is_browser_file(relative):
    return relative.parts[0].startswith('cse_cef_host')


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


def is_expected(runtime, relative, known):
    """Whether the build produces this runtime file."""
    if is_browser_file(relative) or relative.as_posix() in MODULES:
        return True
    # A tracked binary, such as a test sample, is still not a module of this build.
    path = runtime / relative
    return not path.is_symlink() and not is_macho(path) and digest(path) in known


def tree_files(root):
    """Relative paths of every file and symbolic link below a directory."""
    found = []
    for directory, names, files in os.walk(root):
        links = [name for name in names if (Path(directory) / name).is_symlink()]
        found += [(Path(directory) / name).relative_to(root) for name in files + links]
    return sorted(found)


def check_runtime(runtime, known):
    """Refuse a build output that is incomplete or holds files the build did not produce."""
    missing = [name for name in REQUIRED_FILES if not (runtime / name).is_file()]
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
    unexpected = [str(path) for path in files if not is_expected(runtime, path, known)]
    if unexpected:
        raise PackagingError('The build does not produce these files. Remove them from the runtime directory: '
                             + ', '.join(unexpected[:5]))
    return files


def is_macho(path):
    # Navigation files start with the same bytes as a 32-bit Mach-O image.
    if path.is_symlink() or not path.is_file() or path.suffix.lower() == '.nav':
        return False
    with path.open('rb') as stream:
        return looks_native(stream.read(8))


def run(*command):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True)
    if result.returncode != 0:
        raise PackagingError(f'{command[0]} failed: {(result.stderr or result.stdout).strip()}')
    return result.stdout + result.stderr


def clone(source, destination):
    run('cp', '-cRp', source, destination)


def read_cache(build):
    cache = {}
    for line in (build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines():
        match = re.match(r'([^#/][^:]*):[A-Z]+=(.*)', line)
        if match:
            cache[match[1]] = match[2]
    return cache


def bundle_version(cache):
    """The build's version for Info.plist, where macOS expects numbers. A development build has none."""
    version = cache.get('CSE_VERSION', '')
    return version if re.fullmatch(r'\d+(\.\d+){0,2}', version) else '0.0'


def bundle_information(cache, configuration, now):
    information = plistlib.loads((RESOURCES / 'Info.plist.in').read_bytes())

    def git(*arguments):
        return run('git', '-C', ROOT, *arguments).strip()

    information.update(
        CFBundleShortVersionString=bundle_version(cache),
        CFBundleVersion=now.strftime('%Y%m%d.%H%M%S'),
        CSESourceCommit=git('rev-parse', 'HEAD'),
        CSESourceDirty=bool(git('status', '--porcelain')),
        CSEBuildArchitecture='arm64',
        CSEBuildConfiguration=configuration,
        CSEEnableMetal=cache.get('CSE_ENABLE_GPU_RENDERER') == 'ON')
    return information


def assemble(build, configuration, app, now):
    """Create the unsigned app. Every file is copied from the build output or the repository."""
    runtime = build / 'runtime' / configuration
    files = check_runtime(runtime, known_contents(build, configuration))
    programs = build / 'macos_app' / configuration
    for name in PROGRAMS:
        if not (programs / name).is_file():
            raise PackagingError(f'The build output is incomplete. Missing: {name}')
    cache = read_cache(build)
    contents = app / 'Contents'
    resources = contents / 'Resources'
    (contents / 'MacOS').mkdir(parents=True)
    (resources / 'runtime').mkdir(parents=True)
    for name in PROGRAMS:
        clone(programs / name, contents / 'MacOS' / name)
    for child in sorted(runtime.iterdir()):
        if not is_browser_file(child.relative_to(runtime)):
            clone(child, resources / 'runtime' / child.name)
    clone(runtime / BROWSER_HOST, resources / BROWSER_HOST)
    (resources / 'runtime' / BROWSER_HOST).symlink_to(f'../{BROWSER_HOST}')
    shutil.copy2(RESOURCES / 'Game.icns', resources / 'Game.icns')
    licenses = resources / 'licenses'
    shutil.copytree(ROOT / 'LICENSES', licenses)
    shutil.copy2(ROOT / 'LICENSE', licenses / 'CounterStrikeExtended.txt')
    information = bundle_information(cache, configuration, now)
    (contents / 'Info.plist').write_bytes(plistlib.dumps(information))

    packaged = set(tree_files(resources / 'runtime')) - {Path(BROWSER_HOST)}
    expected = {path for path in files if not is_browser_file(path)}
    if packaged != expected:
        raise PackagingError('The packaged runtime differs from the build output.')
    for path in app.rglob('*'):
        if is_macho(path):
            require_architecture(path.read_bytes(), 'arm64', allow_universal=True, maximum_macos=(14, 0, 0))
    run('xattr', '-cr', app)


def entitlements_for(relative):
    if BROWSER_HOST in relative.parts:
        return 'cef'
    if relative.name in PROGRAMS or relative.name == 'hl':
        return 'game'
    if relative.name in ('hlds', 'hltv'):
        return 'server'
    return None


def signing_command(path, identity, entitlements):
    command = ['codesign', '--force', '--sign', identity or '-']
    command += ['--timestamp', '--options', 'runtime'] if identity else ['--timestamp=none']
    if entitlements:
        command += ['--entitlements', str(RESOURCES / f'entitlements-{entitlements}.plist')]
    return command + [str(path)]


def main_executable(bundle):
    if bundle.suffix == '.framework':
        return (bundle / bundle.stem).resolve()
    information = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
    return (bundle / 'Contents/MacOS' / information['CFBundleExecutable']).resolve()


def signing_order(app):
    """Loose images, which are independent, and the bundles that seal them, from the inside out."""
    app = app.resolve()
    bundles = {path.resolve() for path in app.rglob('*') if path.is_dir() and path.suffix in ('.app', '.framework')}
    bundles = sorted(bundles, key=lambda path: len(path.parts), reverse=True) + [app]
    executables = {main_executable(bundle) for bundle in bundles}
    runtime = app / 'Contents/Resources/runtime'
    images = {path.resolve() for path in app.rglob('*') if is_macho(path)}
    loose = sorted(path for path in images - executables
                   if not (path.parent == runtime and path.name in PINNED_IMAGES))
    return loose, bundles


def team_of(path):
    match = re.search(r'^TeamIdentifier=(.*)$', run('codesign', '-dv', path), re.MULTILINE)
    return match[1] if match else 'not set'


def sign(app, identity):
    app = app.resolve()
    loose, bundles = signing_order(app)
    with ThreadPoolExecutor(SIGNING_JOBS) as pool:
        list(pool.map(lambda path: run(*signing_command(path, identity, entitlements_for(path.relative_to(app)))),
                      loose))
    for bundle in bundles:
        run(*signing_command(bundle, identity, entitlements_for(main_executable(bundle).relative_to(app))))
    run('codesign', '--verify', '--deep', '--strict', app)
    if identity:
        team = team_of(app)
        for name in sorted(PINNED_IMAGES):
            if team_of(app / 'Contents/Resources/runtime' / name) != team:
                raise PackagingError(f'The build did not sign {name} with this identity. Configure the build with '
                                     'CSE_MACOS_CODESIGN_IDENTITY and build again.')


def notarize(path, profile, keychain):
    credentials = ['--keychain-profile', profile] + (['--keychain', keychain] if keychain else [])
    output = run('xcrun', 'notarytool', 'submit', path, *credentials, '--wait')
    if 'status: Accepted' not in output:
        submission = re.search(r'^\s*id: (\S+)', output, re.MULTILINE)
        if submission:
            output += run('xcrun', 'notarytool', 'log', submission[1], *credentials)
        raise PackagingError(f'Apple did not accept {path.name}:\n{output}')


def create_disk_image(app, image, identity):
    with tempfile.TemporaryDirectory(dir=image.parent) as directory:
        clone(app, Path(directory) / app.name)
        (Path(directory) / 'Applications').symlink_to('/Applications')
        run('hdiutil', 'create', '-quiet', '-volname', APP_NAME, '-srcfolder', directory, '-fs', 'APFS',
            '-format', 'ULFO', image)
    if identity:
        run('codesign', '--force', '--sign', identity, '--timestamp', image)


def package(options):
    build = options.build_dir.resolve()
    output = options.output.resolve()
    app = output / f'{APP_NAME}.app'
    image = output / IMAGE_NAME
    for path in [app] + ([image] if options.dmg else []):
        if path.exists():
            raise PackagingError(f'{path} already exists. Move it away or choose another output directory.')
    if options.notary_profile and not options.identity:
        raise PackagingError('Notarization needs --identity.')
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as directory:
        staged = Path(directory) / app.name
        assemble(build, options.config, staged, datetime.now(timezone.utc))
        sign(staged, options.identity)
        if options.notary_profile:
            archive = Path(directory) / 'app.zip'
            run('ditto', '-c', '-k', '--keepParent', staged, archive)
            notarize(archive, options.notary_profile, options.notary_keychain)
            run('xcrun', 'stapler', 'staple', staged)
        staged.rename(app)
    print(app)
    if options.dmg:
        create_disk_image(app, image, options.identity)
        if options.notary_profile:
            notarize(image, options.notary_profile, options.notary_keychain)
            run('xcrun', 'stapler', 'staple', image)
        print(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build-dir', type=Path, default=ROOT / 'build/runtime-macos-arm64-release')
    parser.add_argument('--config', default='Release', choices=('Release', 'Debug'))
    parser.add_argument('--output', type=Path, required=True, help='directory for the app and disk image')
    parser.add_argument('--identity', help='code signing identity; ad hoc signatures without it')
    parser.add_argument('--notary-profile', help='notarytool keychain profile; notarizes and staples the results')
    parser.add_argument('--notary-keychain', help='keychain that holds the profile; the default keychain without it')
    parser.add_argument('--dmg', action='store_true', help='also create a disk image')
    try:
        package(parser.parse_args())
    except PackagingError as error:
        sys.exit(f'error: {error}')


if __name__ == '__main__':
    main()
