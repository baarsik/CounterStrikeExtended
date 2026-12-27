"""Evaluate target CPU policy without changing the retained source selections."""
from pathlib import Path
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from cmake_inventory import query_target


class NativeRuntimePolicyTests(unittest.TestCase):
    def test_native_base_replacements_preserve_semantic_policy(self):
        owners = ('hw_engine', 'swds', 'gameui', 'hltv', 'hltv_core', 'hltv_proxy', 'demoplayer')
        for target in owners:
            for configuration in ('Debug', 'Release'):
                reference = query_target(ROOT, target, configuration)
                reference_source = next(item for item in reference['sources']
                                        if item['language'] == 'CXX' and item['path'].endswith('/BaseSystemModule.cpp'))
                for target_os, architecture in (('windows', 'x64'), ('macos', 'arm64')):
                    with self.subTest(target=target, configuration=configuration, target_os=target_os):
                        native = query_target(ROOT, target, configuration, target_os, architecture)
                        selected = [item for item in native['sources']
                                    if item['language'] == 'CXX' and item['path'].endswith('/BaseSystemModule.cpp')]
                        self.assertEqual(len(selected), 1)
                        self.assertEqual(selected[0]['path'],
                                         (ROOT / 'src/common/native/BaseSystemModule.cpp').as_posix())
                        flags = selected[0]['compile_options']
                        if target_os == 'windows':
                            semantic = lambda options: [flag for flag in options
                                if flag.startswith(('/fp:', '/EH', '/GR'))]
                            self.assertEqual(semantic(flags), semantic(reference_source['compile_options']))
                            self.assertEqual(native['properties']['MSVC_RUNTIME_LIBRARY'],
                                             reference['properties']['MSVC_RUNTIME_LIBRARY'])
                            self.assertFalse(any(flag.startswith('/arch:') for flag in flags))
                        else:
                            self.assertIn('-ffp-model=precise', flags)
                            self.assertIn('-ffp-contract=off', flags)
                            self.assertIn('-fexceptions' if '/EHsc' in reference_source['compile_options']
                                          else '-fno-exceptions', flags)
                        self.assertEqual(native['properties']['CXX_STANDARD'],
                                         reference['properties']['CXX_STANDARD'] if target_os == 'windows' else '17')

    def test_machine_flags_follow_the_selected_target_without_x86_options(self):
        for architecture in ('x64', 'arm64'):
            for configuration in ('Debug', 'Release'):
                data = query_target(ROOT, 'hw_engine', configuration, 'windows', architecture)
                machine = query_target(ROOT, 'gameui', configuration, 'windows', architecture)
                self.assertIn('/MACHINE:' + architecture.upper(), machine['link_options'])
                preferred = query_target(ROOT, 'a3dapi', configuration, 'windows', architecture)
                self.assertFalse(any(flag.startswith('/BASE:') for flag in preferred['link_options']))
                for source in data['sources']:
                    if source['language'] not in ('C', 'CXX'):
                        continue
                    self.assertFalse(any(flag.startswith('/arch:') for flag in source['compile_options']))

    @unittest.skipIf(sys.platform == 'win32', 'requires the native Clang portable policy')
    def test_portable_compile_uses_the_owned_crt_boundary(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'ordinary.cpp').write_text('int main() { return _stricmp("CS", "cs"); }\n')
            for configuration in ('Release', 'Debug'):
                data = query_target(ROOT, 'hl_server', configuration, 'macos', 'arm64')
                source = next(item for item in data['sources'] if item['language'] == 'CXX')
                flags = source['compile_options']
                forced = flags.index('-include')
                header = flags[forced + 1]
                self.assertEqual(header, (ROOT / 'src/public/cse_posix_crt.h').as_posix())
                # Compile and execute a minimal consumer with the actual selected
                # boundary, independently of external game/link dependencies.
                (root / 'CMakeLists.txt').write_text(
                    'cmake_minimum_required(VERSION 3.25)\nproject(PortableCrtPolicy CXX)\n'
                    'add_executable(fixture ordinary.cpp)\n'
                    f'target_compile_options(fixture PRIVATE -include "{header}")\n')
                build = root / configuration
                for command in (['cmake', '-S', str(root), '-B', str(build), '-G', 'Ninja',
                                 '-DCMAKE_BUILD_TYPE=' + configuration],
                                ['cmake', '--build', str(build)], [str(build / 'fixture')]):
                    result = subprocess.run(command, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_native_vgui_keeps_native_exports_and_import_archive(self):
        reference = os.environ.get('CSE_TEST_POLICY_REFERENCE')
        def source(path):
            if reference:
                return subprocess.check_output(['git', 'show', reference + ':' + path], cwd=ROOT, text=True)
            return (ROOT / path).read_text()
        helpers = source('cmake/RuntimeTargets.cmake')
        definitions = source('cmake/targets/vgui/CMakeLists.txt')
        # Native VGUI1 consumers link the compiler-generated import archive; no Win32
        # module definition or librarian step remains in the build.
        self.assertNotIn('vgui.def', definitions)
        self.assertNotIn('vgui_imports.def', helpers + definitions)
        for name in ('cse_vgui_import_archive', 'cse_win32_module_definition'):
            self.assertNotIn(name, helpers + definitions)
        for config in ('Release', 'Debug'):
            # A line applies to a configuration when it is unguarded or guarded by that configuration.
            exports = [line for line in definitions.splitlines() if '/EXPORT:VguiEmptyString,@395,DATA' in line
                       and (f'$<$<CONFIG:{config}>:' in line or '$<' not in line)]
            self.assertEqual(len(exports), 1, 'VGUI empty-string DATA ordinal must survive native export selection')

    @unittest.skipIf(sys.platform == 'win32', 'MSVC has no such flag')
    def test_apple_runtime_keeps_inline_registries_local_to_their_module(self):
        helpers = (ROOT / 'cmake/RuntimeTargets.cmake').read_text()
        body = re.search(r'function\(cse_add_runtime\b.*?endfunction\(\)', helpers, re.S)[0]
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            (source / 'ordinary.cpp').write_text('int ordinary;\n')
            (source / 'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.25)\n'
                'project(InlineRegistryPolicy CXX)\nset(APPLE ${CSE_TEST_APPLE})\n' + body +
                '\ncse_add_runtime(fixture SHARED fixture)\ntarget_sources(fixture PRIVATE ordinary.cpp)\n')
            for apple in ('ON', 'OFF'):
                build = source / apple
                result = subprocess.run(['cmake', '-S', str(source), '-B', str(build), '-G', 'Ninja',
                    '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', f'-DCSE_TEST_APPLE={apple}'], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                command = json.loads((build / 'compile_commands.json').read_text())[0]['command']
                self.assertEqual('-fvisibility-inlines-hidden' in command, apple == 'ON')


    def test_macos_runtime_presets_keep_all_targets_and_isolated_outputs(self):
        presets = json.loads((ROOT / 'CMakePresets.json').read_text())
        configure = {item['name']: item for item in presets['configurePresets']}
        build = {item['name']: item for item in presets['buildPresets']}
        for configuration in ('Release', 'Debug'):
            name = 'runtime-macos-arm64-' + configuration.lower()
            item = configure[name]
            self.assertEqual(item['generator'], 'Ninja')
            self.assertEqual(item['binaryDir'], '${sourceDir}/build/' + name)
            self.assertEqual(build[name]['configurePreset'], name)
            values = item['cacheVariables']
            self.assertEqual(values['CSE_TARGET_ARCH'], 'arm64')
            self.assertEqual(values['CMAKE_OSX_ARCHITECTURES'], 'arm64')
            self.assertEqual(values['CMAKE_OSX_DEPLOYMENT_TARGET'], '14.0')
            self.assertEqual(values['CMAKE_BUILD_TYPE'], configuration)
            self.assertEqual(values['CSE_HARDWARE_ONLY'], 'OFF')
            for option in ('CSE_BUILD_DEDICATED', 'CSE_BUILD_BROADCASTING', 'CSE_BUILD_A3D'):
                self.assertEqual(values[option], 'ON')
            self.assertNotIn('CSE_OUTPUT_DIRECTORY', values)
            self.assertEqual(item['condition']['rhs'], 'Darwin')
        self.assertEqual(configure['default']['inherits'], 'runtime-windows-x64-release')
        workflows = {item['name']: item for item in presets['workflowPresets']}
        for name in ('default', 'runtime-windows-x64-release', 'runtime-macos-arm64-release'):
            self.assertEqual([step['name'] for step in workflows[name]['steps']], [name, name])
        runtime_presets = [item for item in presets['configurePresets']
                           if not item['name'].startswith('amxx-')]
        self.assertFalse(any('x86' in item['name'] or item.get('cacheVariables', {}).get('CSE_TARGET_ARCH') == 'x86'
                             for item in runtime_presets))


if __name__ == '__main__':
    unittest.main()
