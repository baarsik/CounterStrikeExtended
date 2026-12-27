import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_macos  # noqa: E402
import package_runtime  # noqa: E402

MACHO = bytes.fromhex('cffaedfe0c000001')
KNOWN = {hashlib.sha256(contents).digest() for contents in (b'staged', MACHO)}


@unittest.skipIf(sys.platform == 'win32', 'the macOS app is packaged on a Mac')
class PackageMacosTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.runtime = self.root / 'runtime'
        for name in package_macos.REQUIRED_FILES:
            self.write(name, MACHO)
        self.write('cstrike/sound/radio/bot/affirmative.wav')
        self.write('cstrike/maps/de_dust2.nav', MACHO)
        self.write('valve_russian/titles.txt')
        self.write('licenses/SDL3/LICENSE')

    def write(self, name, contents=b'staged'):
        path = self.runtime / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents)
        return path

    def refuse(self, text):
        with self.assertRaisesRegex(package_macos.PackagingError, text):
            package_macos.check_runtime(self.runtime, KNOWN)

    def test_app_has_the_languages_of_the_game(self):
        # macOS shows the parts of its own dialogs in these.
        locales = {'english': 'en', 'french': 'fr', 'german': 'de', 'italian': 'it', 'spanish': 'es',
                   'schinese': 'zh-Hans', 'tchinese': 'zh-Hant', 'koreana': 'ko', 'russian': 'ru', 'polish': 'pl'}
        deploy = Path(package_macos.__file__).resolve().parents[1] / 'src/deploy'
        languages = json.loads((deploy / 'localization/manifest.json').read_text(encoding='utf-8'))['languages']
        info = plistlib.loads((deploy / 'macos/Info.plist.in').read_bytes())
        self.assertCountEqual(languages, locales)
        self.assertCountEqual(info['CFBundleLocalizations'], [locales[language] for language in languages])

    def test_complete_build_is_accepted(self):
        self.assertIn(Path('cstrike/sound/radio/bot/affirmative.wav'), package_macos.check_runtime(self.runtime, KNOWN))

    def test_game_data_is_refused_everywhere(self):
        for name in ('cstrike/maps/de_dust2.bsp', 'valve/HALFLIFE.WAD', 'cse_cef_host.app/Contents/x.wad'):
            with self.subTest(name):
                path = self.write(name)
                self.refuse('Valve game data')
                path.unlink()

    def test_files_from_a_run_are_refused(self):
        for name in ('cstrike/config.cfg', 'qconsole.log', 'cstrike/own.dem', 'steam_appid.txt', 'czero/titles.txt',
                     'cstrike_downloads/x.exe', 'cstrike/models/player.mdl', 'cstrike/LICENSE'):
            with self.subTest(name):
                path = self.write(name, b'written by the game')
                self.refuse('does not produce')
                path.unlink()

    def test_stock_files_of_staged_types_are_refused(self):
        for name in ('valve/sound/weapons/ak47-1.wav', 'cstrike/sound/weapons/ak47-1.wav', 'valve/resource/GameMenu.res',
                     'valve/sound/materials.txt', 'cstrike/maps/de_dust2.txt', 'valve_hd/titles.txt'):
            with self.subTest(name):
                path = self.write(name, b'stock')
                self.refuse('does not produce')
                path.unlink()

    def test_replaced_staged_file_is_refused(self):
        self.write('valve_russian/titles.txt', b'stock')
        self.refuse('valve_russian/titles.txt')

    def test_patched_delta_table_is_accepted_only_from_this_build(self):
        table = self.root / 'build' / package_runtime.DELTA_TABLE
        table.parent.mkdir(parents=True)
        table.write_bytes(b'patched table')
        with mock.patch.object(package_runtime, 'run', return_value=''):
            known = package_macos.known_contents(self.root / 'build', 'Release')
        self.write('cstrike/delta.lst', b'patched table')
        self.assertIn(Path('cstrike/delta.lst'), package_macos.check_runtime(self.runtime, KNOWN | known))
        self.write('cstrike/delta.lst', b'stock table')
        with self.assertRaisesRegex(package_macos.PackagingError, 'cstrike/delta.lst'):
            package_macos.check_runtime(self.runtime, KNOWN | known)

    def test_unknown_module_is_refused(self):
        for name in ('chromehtml.dylib', 'cstrike/dlls/other.dylib'):
            with self.subTest(name):
                path = self.write(name, MACHO)
                self.refuse('does not produce')
                path.unlink()

    def test_missing_file_is_named(self):
        (self.runtime / 'valve/dlls/hl.dylib').unlink()
        self.refuse('valve/dlls/hl.dylib')

    def test_links_must_stay_inside(self):
        (self.runtime / 'cstrike/dlls/cs.dylib').symlink_to('mp.dylib')
        package_macos.check_runtime(self.runtime, KNOWN)
        (self.runtime / 'cstrike/dlls/out.dylib').symlink_to('/usr/lib/libz.1.dylib')
        self.refuse('leave the runtime')

    def test_pinned_images_are_not_signed_again(self):
        app = self.root / 'Test.app'
        (app / 'Contents/MacOS').mkdir(parents=True)
        (app / 'Contents/Resources').mkdir()
        (app / 'Contents/Info.plist').write_bytes(
            package_macos.plistlib.dumps({'CFBundleExecutable': 'CSEGameEntry'}))
        for name in package_macos.PROGRAMS:
            (app / 'Contents/MacOS' / name).write_bytes(MACHO)
        package_macos.shutil.rmtree(self.runtime / 'cse_cef_host.app')
        self.runtime.rename(app / 'Contents/Resources/runtime')
        loose, bundles = package_macos.signing_order(app)
        names = {path.name for path in loose}
        self.assertFalse(names & package_macos.PINNED_IMAGES)
        self.assertLessEqual({'hl', 'hlds', 'mp.dylib', 'CSEGameSetup'}, names)
        self.assertNotIn('CSEGameEntry', names)
        self.assertNotIn('de_dust2.nav', names)
        self.assertEqual(bundles, [app.resolve()])

    def test_signing_arguments(self):
        local = package_macos.signing_command(Path('hl'), None, 'game')
        self.assertEqual(local[:5], ['codesign', '--force', '--sign', '-', '--timestamp=none'])
        self.assertNotIn('runtime', local)
        release = package_macos.signing_command(Path('x.dylib'), 'Developer ID', None)
        self.assertEqual(release, ['codesign', '--force', '--sign', 'Developer ID', '--timestamp', '--options',
                                   'runtime', 'x.dylib'])

    def test_entitlements(self):
        base = Path('Contents/Resources')
        self.assertEqual(package_macos.entitlements_for(base / 'runtime/hl'), 'game')
        self.assertEqual(package_macos.entitlements_for(base / 'runtime/hlds'), 'server')
        self.assertEqual(package_macos.entitlements_for(base / 'cse_cef_host.app/Contents/MacOS/cse_cef_host'), 'cef')
        self.assertIsNone(package_macos.entitlements_for(base / 'runtime/cstrike/dlls/mp.dylib'))
        for name in ('game', 'server', 'cef'):
            self.assertTrue((package_macos.RESOURCES / f'entitlements-{name}.plist').is_file())

    def test_notarization_uses_the_given_keychain(self):
        with mock.patch.object(package_macos, 'run', return_value='  id: 12-ab\n  status: Accepted\n') as run:
            package_macos.notarize(Path('x.dmg'), 'profile', None)
            package_macos.notarize(Path('x.dmg'), 'profile', 'ci.keychain-db')
        submit = ('xcrun', 'notarytool', 'submit', Path('x.dmg'), '--keychain-profile', 'profile')
        self.assertEqual(run.call_args_list, [mock.call(*submit, '--wait'),
                                              mock.call(*submit, '--keychain', 'ci.keychain-db', '--wait')])

    def test_refused_notarization_shows_apples_reasons(self):
        answers = ['  id: 12-ab\n  status: Invalid\n', '{"issues": "unsigned file"}']
        with mock.patch.object(package_macos, 'run', side_effect=answers) as run:
            with self.assertRaisesRegex(package_macos.PackagingError, 'unsigned file'):
                package_macos.notarize(Path('x.dmg'), 'profile', None)
        self.assertEqual(run.call_args_list[1],
                         mock.call('xcrun', 'notarytool', 'log', '12-ab', '--keychain-profile', 'profile'))

    def test_existing_app_is_never_replaced(self):
        app = self.root / 'out' / f'{package_macos.APP_NAME}.app'
        app.mkdir(parents=True)
        options = argparse.Namespace(build_dir=self.root, output=self.root / 'out', config='Release', identity=None,
                                     notary_profile=None, dmg=False)
        with mock.patch.object(package_macos, 'assemble') as assemble:
            with self.assertRaisesRegex(package_macos.PackagingError, 'already exists'):
                package_macos.package(options)
            assemble.assert_not_called()

    def test_existing_disk_image_is_never_replaced(self):
        output = self.root / 'out'
        output.mkdir()
        (output / 'Counter-Strike-Extended.dmg').touch()
        options = argparse.Namespace(build_dir=self.root, output=output, config='Release', identity=None,
                                     notary_profile=None, dmg=True)
        with mock.patch.object(package_macos, 'assemble') as assemble:
            with self.assertRaisesRegex(package_macos.PackagingError, 'already exists'):
                package_macos.package(options)
            assemble.assert_not_called()

    def test_app_version_is_numeric(self):
        self.assertEqual(package_macos.bundle_version({'CSE_VERSION': '202612.2'}), '202612.2')
        self.assertEqual(package_macos.bundle_version({'CSE_VERSION': 'devbuild'}), '0.0')
        self.assertEqual(package_macos.bundle_version({}), '0.0')


if __name__ == '__main__':
    unittest.main()
