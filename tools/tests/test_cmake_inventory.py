"""Inventory queries evaluate the production CMake compiler recipes on the host."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from cmake_inventory import query_target, query_targets


class CMakeInventoryTests(unittest.TestCase):
    def test_regamedll_upgrade_checks_only_overridden_declarations(self):
        upstream = ROOT / 'src/external/regamedll'
        original = subprocess.check_output(
            ['git', '-C', str(upstream), 'show', 'HEAD:regamedll/engine/eiface.h'], text=True)
        guard = ROOT / 'cmake/targets/cs_server/ReGameDLLContract.cmake'
        changes = (
            ('unrelated declaration', 'struct KeyValueData_s', 'struct RenamedKeyValueData_s', None),
            ('engine table', '(*pfnNumberOfEntities)', '(*pfnCountEntities)', 'engine callback table'),
            ('save fields', 'FIELD_INTEGER,', 'FIELD_NATIVE_INTEGER,', 'save field declarations'),
        )
        with tempfile.TemporaryDirectory() as directory:
            script = Path(directory) / 'check.cmake'
            script.write_text(f'include([=[{guard.as_posix()}]=])\n'
                              'file(READ "${HEADER}" source)\n'
                              'cse_check_regamedll_contract("${source}")\n')
            header = Path(directory) / 'eiface.h'
            for name, old, new, expected_error in changes:
                with self.subTest(name=name):
                    self.assertIn(old, original)
                    header.write_text(original.replace(old, new, 1))
                    result = subprocess.run(['cmake', f'-DHEADER={header}', '-P', str(script)],
                                            capture_output=True, text=True)
                    if expected_error:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn(expected_error, result.stderr)
                    else:
                        self.assertEqual(result.returncode, 0, result.stderr)

    def test_cs_server_reports_stable_regamedll_source_paths(self):
        upstream = ROOT / 'src/external/regamedll'
        integration = ROOT / 'src/cstrike/regamedll'
        for target_os, architecture in (('windows', 'x64'), ('windows', 'arm64'), ('macos', 'arm64'),
                                        ('linux', 'x64')):
            with self.subTest(target_os=target_os, architecture=architecture):
                data = query_target(ROOT, 'cs_server', target_os=target_os, architecture=architecture)
                self.assertEqual(data['source_overlay']['root'], upstream.as_posix())
                self.assertEqual(data['source_overlay']['patch'], (integration / 'cse.patch').as_posix())
                self.assertEqual(data['source_overlay']['revision'], '856e0d2361cf1f07bc004ad1c7f9aa3871030d33')
                compiled = {Path(item['path']): item for item in data['sources'] if item['language'] == 'CXX'}
                cbase = upstream / 'regamedll/dlls/cbase.cpp'
                self.assertIn(cbase, compiled)
                self.assertIn(cbase.parent.as_posix(), compiled[cbase]['include_directories'])
                self.assertEqual(compiled[cbase].get('generated'),
                                 {'source': cbase.as_posix(), 'registration': 'dlls_cbase'})
                self.assertIn({'source': (upstream / 'dist/delta.lst').as_posix(),
                               'destination': 'cstrike/delta.lst'}, data['runtime_resources'])
                airbox = upstream / 'regamedll/dlls/addons/item_airbox.cpp'
                self.assertEqual(compiled[airbox].get('generated'),
                                 {'source': airbox.as_posix(), 'registration': 'dlls_addons_item_airbox'})
                self.assertIn(integration / 'game_module_entry.cpp', compiled)
                self.assertEqual(len(compiled), sum(item['language'] == 'CXX' for item in data['sources']))
                self.assertTrue(all(path.is_file() for path in compiled))
                definitions = [item for item in data['sources'] if Path(item['path']).suffix == '.def']
                if target_os == 'windows':
                    self.assertEqual(len(definitions), 1)
                    definition = definitions[0]['generated']
                    self.assertEqual(definition['overlay_path'], 'regamedll/cse-exports.def')
                    self.assertEqual(definition['source'], (ROOT / 'cmake/exports/cs_server.def').as_posix())
                    dialog = upstream / 'regamedll/public/tier0/assert_dialog.rc'
                    resource = next(item for item in data['sources'] if item['language'] == 'RC')
                    self.assertEqual(resource['path'], dialog.as_posix())
                    self.assertIn(dialog.parent.as_posix(), resource['include_directories'])
                else:
                    self.assertFalse(definitions)

    def test_x86_runtime_metadata_is_rejected(self):
        for target_os in ('windows', 'linux'):
            with self.subTest(target_os=target_os), self.assertRaisesRegex(ValueError, 'architecture'):
                query_targets(ROOT, target_os=target_os, architecture='x86')

    def test_unsupported_cs_server_platforms_keep_client_inventory(self):
        for target_os, architecture in (('linux', 'arm64'), ('macos', 'x64')):
            with self.subTest(target_os=target_os, architecture=architecture):
                targets = {record['target'] for record in query_targets(ROOT, target_os=target_os,
                                                                         architecture=architecture)}
                self.assertIn('cs_client', targets)
                self.assertNotIn('cs_server', targets)

    def test_hw_engine_exposes_selected_sources_and_effective_float_policy(self):
        target = query_target(ROOT, 'hw_engine')
        self.assertEqual(target['target'], 'hw_engine')
        self.assertEqual(target['runtime']['kind'], 'SHARED')
        source = next(item for item in target['sources']
                      if item['path'].endswith('/engine/gl_vidnt.cpp'))
        self.assertEqual(source['language'], 'CXX')
        self.assertIn('/fp:precise', source['compile_options'])
        self.assertTrue(Path(source['path']).is_absolute())


    def test_a3d_generated_descriptors_retain_the_original_source_and_section(self):
        expected = {'A3D_GEOMETRY_OBJECTS', 'A3D_GEOMETRY_FINALIZE', 'A3D_GEOMETRY_ACOUSTICS',
                    'A3D_GEOMETRY_SUBMISSION', 'A3D_GEOMETRY_STATE'}
        for configuration in ('Debug', 'Release'):
            data = query_target(ROOT, 'a3dapi', configuration)
            generated = [item for item in data['sources'] if item.get('generated')]
            self.assertEqual(len(generated), 5)
            self.assertEqual({item['generated']['section'] for item in generated}, expected)
            for source in generated:
                self.assertEqual(source['language'], 'CXX')
                self.assertEqual(source['generated']['source'], (ROOT / 'src/a3dapi/A3dGeom.cpp').as_posix())
                self.assertTrue(Path(source['generated']['source']).is_file())

    def test_windows_recipes_exclude_host_compiler_default_flags(self):
        for configuration in ('Debug', 'Release'):
            for data in query_targets(ROOT, configuration):
                for source in data['sources']:
                    self.assertFalse(any(flag.startswith('-') for flag in source['compile_options']),
                                     data['target'] + '/' + source['path'])

    def test_resource_recipe_includes_its_source_directory_and_windows_definitions(self):
        for configuration in ('Debug', 'Release'):
            data = query_target(ROOT, 'a3dapi', configuration)
            resource = next(item for item in data['sources'] if item['language'] == 'RC')
            self.assertEqual(resource['path'], (ROOT / 'src/a3dapi/a3dapi.rc').as_posix())
            self.assertIn((ROOT / 'src/a3dapi').as_posix(), resource['include_directories'])
            self.assertIn('WIN32', resource['compile_definitions'])
            self.assertIn('_WINDOWS', resource['compile_definitions'])
            self.assertIn('_DEBUG' if configuration == 'Debug' else 'NDEBUG', resource['compile_definitions'])

    def test_runtime_output_directories_are_relative_to_the_runtime_root(self):
        for target_os, architecture in (('windows', 'x64'), ('macos', 'arm64')):
            for data in query_targets(ROOT, target_os=target_os, architecture=architecture):
                directory = data['runtime']['directory']
                self.assertFalse(Path(directory).is_absolute(), data['target'])
                self.assertNotIn('..', Path(directory).parts, data['target'])
                self.assertNotIn('\\', directory, data['target'])


if __name__ == '__main__':
    unittest.main()
