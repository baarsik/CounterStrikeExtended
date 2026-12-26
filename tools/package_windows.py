#!/usr/bin/env python3
"""Assemble the Windows app from a runtime build, and optionally its installer.

Everything in the app comes from the build output, the repository or the compiler's redistributable libraries.
Valve's maps and texture archives are refused: the app imports them from the player's own Steam copy. The script
refuses to replace an existing app or installer.

The installer needs Inno Setup 6 (https://jrsoftware.org/isinfo.php).
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from binary_identity import require_architecture  # noqa: E402
import package_runtime  # noqa: E402
from package_runtime import (APP_NAME, PackagingError, is_native, known_contents, read_cache, run,  # noqa: E402
                             tree_files)

CONFIGURATION = 'Release'
PROGRAM = f'{APP_NAME}.exe'
INSTALLER = 'Counter-Strike-Extended-Setup.exe'
INSTALLER_SCRIPT = ROOT / 'src/deploy/windows/installer.iss'
# The app checks its files against this list on every start.
FILE_LIST = 'files.txt'

MODULES = {
    'hl.exe', 'hlds.exe', 'hltv.exe', 'hw.dll', 'swds.dll', 'vgui.dll', 'vgui2.dll', 'filesystem_stdio.dll',
    'tier0.dll', 'Core.dll', 'DemoPlayer.dll', 'proxy.dll', 'a3dapi.dll', 'steam_api64.dll', 'SDL3.dll', 'mpg123.dll',
    'cstrike/cl_dlls/client.dll', 'cstrike/dlls/mp.dll', 'valve/cl_dlls/client.dll', 'valve/cl_dlls/GameUI.dll',
    'valve/cl_dlls/particleman.dll', 'valve/dlls/hl.dll',
}
# The browser helper and the pinned CEF files it needs.
BROWSER_FILES = {
    'cse_cef_host.exe', 'cse_cef_host.dll', 'libcef.dll', 'chrome_elf.dll', 'd3dcompiler_47.dll', 'dxcompiler.dll',
    'vk_swiftshader.dll', 'vk_swiftshader_icd.json', 'vulkan-1.dll', 'icudtl.dat', 'v8_context_snapshot.bin',
    'resources.pak', 'chrome_100_percent.pak', 'chrome_200_percent.pak', 'locales/en-US.pak',
    'LICENSE.cef-host.txt', 'LICENSE.cef-provider.txt', 'NOTICE.cef-host.txt',
}
# Libraries of the compiler. Windows does not come with them.
COMPILER_LIBRARY = re.compile(r'(msvcp|vcruntime|concrt|vccorlib|vcomp|mfc)\d+.*\.dll', re.IGNORECASE)


def is_known_path(relative):
    name = relative.as_posix()
    return name in MODULES or name in BROWSER_FILES or (relative.parts[0] == 'locales' and relative.suffix == '.pak')


def check_runtime(runtime, known):
    return package_runtime.check_runtime(runtime, known, sorted(MODULES | BROWSER_FILES), is_known_path)


def imported_modules(data):
    """Names of the modules a 64-bit PE image imports, including those it loads on first use."""
    header, = struct.unpack_from('<I', data, 0x3c)
    section_count, = struct.unpack_from('<H', data, header + 6)
    optional_size, = struct.unpack_from('<H', data, header + 20)
    optional = header + 24
    directory_count, = struct.unpack_from('<I', data, optional + 108)
    first_section = optional + optional_size
    sections = [struct.unpack_from('<IIII', data, first_section + index * 40 + 8) for index in range(section_count)]

    def offset_of(address):
        for virtual_size, virtual_address, raw_size, raw_offset in sections:
            if virtual_address <= address < virtual_address + max(virtual_size, raw_size):
                return address - virtual_address + raw_offset
        raise PackagingError(f'Unreadable import table at {address:#x}')

    names = []
    # Directory index, size of one descriptor and position of the name in it.
    for index, descriptor_size, name_position in ((1, 20, 12), (13, 32, 4)):
        if index >= directory_count:
            continue
        table, = struct.unpack_from('<I', data, optional + 112 + index * 8)
        if not table:
            continue
        descriptor = offset_of(table)
        while address := struct.unpack_from('<I', data, descriptor + name_position)[0]:
            start = offset_of(address)
            names.append(data[start:data.index(b'\0', start)].decode('ascii'))
            descriptor += descriptor_size
    return names


def compiler_libraries(cache):
    """The directory with the redistributable x64 libraries of the compiler that made the build."""
    toolchain = re.match(r'(.*)/Tools/MSVC/', cache.get('CMAKE_CXX_COMPILER', '').replace('\\', '/'))
    found = list(Path(toolchain[1]).glob('Redist/MSVC/*/x64/Microsoft.VC*.CRT')) if toolchain else []
    if not found:
        raise PackagingError('The redistributable libraries of the compiler were not found. Name their directory with '
                             '--compiler-libraries, for example '
                             r'"C:\...\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT".')
    return max(found, key=lambda path: [int(part) for part in re.findall(r'\d+', path.parents[1].name)])


def add_compiler_libraries(app, source):
    """Copy the compiler's libraries that the modules import next to the programs, where every module finds them."""
    runtime = app / 'runtime'
    pending = [path for path in app.rglob('*') if is_native(path)]
    while pending:
        path = pending.pop()
        for name in filter(COMPILER_LIBRARY.fullmatch, imported_modules(path.read_bytes())):
            library = runtime / name.lower()
            if library.exists():
                continue
            if not (source / name).is_file():
                raise PackagingError(f'{path.name} needs {name}, which is not in {source}.')
            shutil.copyfile(source / name, library)
            pending.append(library)


def write_file_list(app, version, commit):
    lines = ['cse-file-list 1', f'version\t{version}', f'commit\t{commit}']
    files = tree_files(app)
    lines.append(f'files\t{len(files)}')
    for relative in files:
        contents = (app / relative).read_bytes()
        # The third field is the modification time, which only the game data uses.
        lines.append(f'{hashlib.sha256(contents).hexdigest()}\t{len(contents)}\t0\t{relative.as_posix()}')
    (app / FILE_LIST).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')


def assemble(build, app, libraries):
    """Create the app directory. Every file is copied from the build output, the repository or the compiler."""
    runtime = build / 'runtime' / CONFIGURATION
    files = check_runtime(runtime, known_contents(build, CONFIGURATION))
    program = build / 'windows_app' / CONFIGURATION / PROGRAM
    if not program.is_file():
        raise PackagingError(f'The build output is incomplete. Missing: {PROGRAM}')
    cache = read_cache(build)
    app.mkdir(parents=True)
    shutil.copyfile(program, app / PROGRAM)
    for relative in files:
        destination = app / 'runtime' / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(runtime / relative, destination)
    shutil.copytree(ROOT / 'LICENSES', app / 'licenses')
    shutil.copyfile(ROOT / 'LICENSE', app / 'licenses/CounterStrikeExtended.txt')
    add_compiler_libraries(app, libraries or compiler_libraries(cache))
    for path in app.rglob('*'):
        if is_native(path):
            require_architecture(path.read_bytes(), 'x64')
    write_file_list(app, cache.get('CSE_VERSION', ''), run('git', '-C', ROOT, 'rev-parse', 'HEAD').strip())
    return cache


def file_version(version):
    """The version for Windows, whose four fields end at 65535. A development build has none."""
    match = re.fullmatch(r'(\d{4})(\d{2})\.(\d+)', version)
    return f'{match[1]}.{int(match[2])}.{match[3]}.0' if match else '0.0.0.0'


def find_compiler():
    """The command-line compiler of Inno Setup."""
    found = shutil.which('ISCC')
    if found:
        return Path(found)
    for variable in ('ProgramFiles(x86)', 'ProgramFiles', 'LOCALAPPDATA'):
        directory = Path(os.environ.get(variable, '.')) / ('Programs' if variable == 'LOCALAPPDATA' else '')
        for candidate in sorted(directory.glob('Inno Setup */ISCC.exe'), reverse=True):
            return candidate
    raise PackagingError('Inno Setup was not found. Install it or name its ISCC.exe with --inno-setup.')


def create_installer(app, output, version, compiler):
    run(compiler or find_compiler(), '/Qp', f'/DSourceDir={app}', f'/DOutputDir={output}',
        f'/DAppVersion={version or "devbuild"}', f'/DFileVersion={file_version(version)}', INSTALLER_SCRIPT)


def package(options):
    build = options.build_dir.resolve()
    output = options.output.resolve()
    app = output / APP_NAME
    installer = output / INSTALLER
    for path in [app] + ([installer] if options.installer else []):
        if path.exists():
            raise PackagingError(f'{path} already exists. Move it away or choose another output directory.')
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as directory:
        staged = Path(directory) / 'app'
        cache = assemble(build, staged, options.compiler_libraries)
        staged.rename(app)
    print(app)
    if options.installer:
        create_installer(app, output, cache.get('CSE_VERSION', ''), options.inno_setup)
        print(installer)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build-dir', type=Path, default=ROOT / 'build/runtime-windows-x64-release')
    parser.add_argument('--output', type=Path, required=True, help='directory for the app and its installer')
    parser.add_argument('--compiler-libraries', type=Path,
                        help='directory with vcruntime140.dll; found next to the build\'s compiler without it')
    parser.add_argument('--installer', action='store_true', help='also create the installer')
    parser.add_argument('--inno-setup', type=Path, help='ISCC.exe of Inno Setup; found without it when installed')
    try:
        package(parser.parse_args())
    except PackagingError as error:
        sys.exit(f'error: {error}')


if __name__ == '__main__':
    main()
