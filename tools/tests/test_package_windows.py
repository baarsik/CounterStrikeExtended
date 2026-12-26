import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_windows  # noqa: E402

KNOWN = {hashlib.sha256(b'staged').digest()}


def image(imports=(), delayed=()):
    """A minimal x64 PE file with an import table and a table of imports that load on first use."""
    header = 0x80
    sections = header + 24 + 240
    section_start = 0x200
    address = 0x1000
    names = [name.encode() + b'\0' for name in (*imports, *delayed)]
    tables = (len(imports) + 1) * 20 + (len(delayed) + 1) * 32
    positions = [address + tables + sum(len(name) for name in names[:index]) for index in range(len(names))]
    body = b''.join(struct.pack('<5I', 0, 0, 0, position, 0) for position in positions[:len(imports)]) + bytes(20)
    delay_table = address + len(body)
    body += b''.join(struct.pack('<8I', 1, position, 0, 0, 0, 0, 0, 0) for position in positions[len(imports):])
    body += bytes(32) + b''.join(names)
    data = bytearray(section_start)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 0x3c, header)
    struct.pack_into('<4sHHIIIHH', data, header, b'PE\0\0', 0x8664, 1, 0, 0, 0, 240, 0x2022)
    struct.pack_into('<H', data, header + 24, 0x20b)
    struct.pack_into('<I', data, header + 24 + 108, 16)
    struct.pack_into('<II', data, header + 24 + 112 + 8, address, 20)
    struct.pack_into('<II', data, header + 24 + 112 + 13 * 8, delay_table, 32)
    struct.pack_into('<8sIIII', data, sections, b'.rdata', len(body), address, len(body), section_start)
    return bytes(data) + body


class PackageWindowsTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.build = self.root / 'build'
        self.runtime = self.build / 'runtime/Release'
        for name in package_windows.MODULES | package_windows.BROWSER_FILES:
            self.write(self.runtime / name, image(['KERNEL32.dll']))
        self.write(self.runtime / 'cstrike/titles.txt')
        self.write(self.runtime / 'locales/pl.pak', b'language')

    def write(self, path, contents=b'staged'):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents)
        return path

    def assemble(self, libraries):
        app = self.root / 'app'
        self.write(self.build / 'windows_app/Release' / package_windows.PROGRAM, image(['USER32.dll']))
        self.write(self.build / 'CMakeCache.txt', b'CSE_VERSION:STRING=202612.2\n')
        with mock.patch.object(package_windows, 'known_contents', return_value=KNOWN):
            package_windows.assemble(self.build, app, libraries)
        return app

    def test_only_files_of_the_build_are_accepted(self):
        self.assertIn(Path('cstrike/titles.txt'), package_windows.check_runtime(self.runtime, KNOWN))
        for name, reason in (('cstrike/maps/de_dust2.bsp', 'Valve game data'), ('cstrike/config.cfg', 'not produce'),
                             ('chromehtml.dll', 'not produce'), ('locales/x.exe', 'not produce')):
            with self.subTest(name):
                path = self.write(self.runtime / name, b'other')
                with self.assertRaisesRegex(package_windows.PackagingError, reason):
                    package_windows.check_runtime(self.runtime, KNOWN)
                path.unlink()
        (self.runtime / 'hw.dll').unlink()
        with self.assertRaisesRegex(package_windows.PackagingError, 'Missing: hw.dll'):
            package_windows.check_runtime(self.runtime, KNOWN)

    def test_imports_are_read(self):
        self.assertEqual(package_windows.imported_modules(image(['KERNEL32.dll', 'SDL3.dll'], ['d3d12.dll'])),
                         ['KERNEL32.dll', 'SDL3.dll', 'd3d12.dll'])
        self.assertEqual(package_windows.imported_modules(image()), [])

    def test_app_brings_the_compiler_libraries_it_needs(self):
        libraries = self.root / 'redist'
        self.write(libraries / 'MSVCP140.dll', image(['VCRUNTIME140_1.dll', 'api-ms-win-crt-heap-l1-1-0.dll']))
        self.write(libraries / 'VCRUNTIME140_1.dll', image())
        self.write(libraries / 'concrt140.dll', image())
        self.write(self.runtime / 'cstrike/dlls/mp.dll', image(['MSVCP140.dll', 'WS2_32.dll']))
        app = self.assemble(libraries)
        found = {path.name for path in (app / 'runtime').iterdir() if 'crt' in path.name or '140' in path.name}
        self.assertEqual(found, {'msvcp140.dll', 'vcruntime140_1.dll'})

    def test_missing_compiler_library_is_named(self):
        self.write(self.runtime / 'hw.dll', image(['VCRUNTIME140D.dll']))
        with self.assertRaisesRegex(package_windows.PackagingError, 'hw.dll needs VCRUNTIME140D.dll'):
            self.assemble(self.root / 'redist')

    def test_newest_compiler_libraries_are_found(self):
        toolchain = self.root / 'VC'
        for version in ('14.9.1', '14.44.35112', '14.44.35112/onecore'):
            (toolchain / 'Redist/MSVC' / version / 'x64/Microsoft.VC143.CRT').mkdir(parents=True)
        compiler = f'{toolchain.as_posix()}/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe'
        found = package_windows.compiler_libraries({'CMAKE_CXX_COMPILER': compiler})
        self.assertEqual(found.relative_to(toolchain), Path('Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT'))
        with self.assertRaisesRegex(package_windows.PackagingError, '--compiler-libraries'):
            package_windows.compiler_libraries({})

    def test_file_list_covers_the_app(self):
        app = self.assemble(self.root)
        lines = (app / package_windows.FILE_LIST).read_bytes().decode('utf-8').split('\n')
        self.assertEqual(lines[:2], ['cse-file-list 1', 'version\t202612.2'])
        self.assertEqual(lines[-1], '')
        files = {line.split('\t')[3]: line.split('\t')[:3] for line in lines[4:-1]}
        self.assertEqual(lines[3], f'files\t{len(files)}')
        self.assertEqual(files['runtime/cstrike/titles.txt'], [hashlib.sha256(b'staged').hexdigest(), '6', '0'])
        self.assertIn(package_windows.PROGRAM, files)
        self.assertIn('licenses/CounterStrikeExtended.txt', files)
        packaged = {path.relative_to(app).as_posix() for path in app.rglob('*') if path.is_file()}
        self.assertEqual(set(files), packaged - {package_windows.FILE_LIST})

    def test_versions_fit_windows(self):
        self.assertEqual(package_windows.file_version('202612.2'), '2026.12.2.0')
        self.assertEqual(package_windows.file_version('202601.15'), '2026.1.15.0')
        self.assertEqual(package_windows.file_version('devbuild'), '0.0.0.0')
        self.assertEqual(package_windows.file_version(''), '0.0.0.0')

    def test_installer_has_the_languages_of_the_game(self):
        script = package_windows.INSTALLER_SCRIPT.read_text(encoding='utf-8-sig')
        text = package_windows.INSTALLER_SCRIPT.with_name('installer_text.iss').read_text(encoding='utf-8-sig')
        manifest = package_windows.ROOT / 'src/deploy/localization/manifest.json'
        languages = json.loads(manifest.read_text(encoding='utf-8'))['languages']
        # The installer saves the name of its language as the game's language.
        self.assertCountEqual(re.findall(r'^Name: "(\w+)"; MessagesFile:', script, re.MULTILINE), languages)
        messages = {language: {} for language in languages}
        for language, name, value in re.findall(r'^(\w+)\.(\w+)=(.+)$', text, re.MULTILINE):
            self.assertNotIn(name, messages[language])
            messages[language][name] = value
        used = set(re.findall(r"CustomMessage\('(\w+)'\)", script)) | set(re.findall(r'\{cm:(Cse\w+)', script))
        self.assertTrue(used)
        for language, values in messages.items():
            with self.subTest(language):
                self.assertEqual(set(values), used)
                for name, value in values.items():
                    self.assertEqual(value.count('{#AppName}'), messages['english'][name].count('{#AppName}'))

    def test_nothing_is_replaced(self):
        output = self.root / 'out'
        output.mkdir()
        options = argparse.Namespace(build_dir=self.build, output=output, installer=True, compiler_libraries=None,
                                     inno_setup=None)
        for name in (package_windows.APP_NAME, package_windows.INSTALLER):
            with self.subTest(name), mock.patch.object(package_windows, 'assemble') as assemble:
                existing = output / name
                existing.mkdir()
                with self.assertRaisesRegex(package_windows.PackagingError, 'already exists'):
                    package_windows.package(options)
                assemble.assert_not_called()
                existing.rmdir()


if __name__ == '__main__':
    unittest.main()
