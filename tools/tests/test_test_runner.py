"""Check how tools/test.py finds suites, reads their list and reports results."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
# Python has a package named test, so load the script by its path.
SPECIFICATION = importlib.util.spec_from_file_location('cse_test_runner', ROOT / 'tools/test.py')
runner = importlib.util.module_from_spec(SPECIFICATION)
sys.modules[SPECIFICATION.name] = runner
SPECIFICATION.loader.exec_module(runner)

PASSING = '''cmake_minimum_required(VERSION 3.25)
project(Probe NONE)
enable_testing()
add_test(NAME probe COMMAND "${CMAKE_COMMAND}" -E true)
'''


class SuiteListTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / 'tests/native').mkdir(parents=True)

    def suite(self, name, cmake=PASSING):
        directory = self.root / 'tests' / name
        directory.mkdir(parents=True)
        (directory / 'CMakeLists.txt').write_text(cmake)

    def script(self, name, text='pass\n'):
        directory = self.root / 'tests' / name
        directory.mkdir(parents=True)
        (directory / 'run.py').write_text(text)

    def load(self, entries, platform='macos'):
        path = self.root / 'tests/suites.json'
        path.write_text(json.dumps(entries))
        return runner.load_suites(self.root, path, platform)

    def run_all(self, entries, **options):
        settings = runner.Settings(root=self.root, platform='macos', architecture='arm64',
                                   output=self.root / 'out', build=self.root / 'missing-build', **options)
        return {result.name: result for result in runner.run_suites(self.load(entries), settings)}

    def test_unlisted_cmake_suites_run(self):
        self.suite('native/one')
        self.suite('native/one/nested')
        self.assertEqual([suite.name for suite in self.load({})], ['native/one', 'native/one/nested'])

    def test_a_suite_without_cmake_needs_a_command_or_an_exclusion(self):
        self.script('native/tool')
        with self.assertRaisesRegex(runner.ListError, 'native/tool'):
            self.load({})
        self.load({'native/tool': {'commands': [['{python}', '{suite}/run.py']]}})
        self.load({'native/tool': {'exclude': 'needs a Windows recording'}})

    def test_stale_and_misspelled_entries_are_errors(self):
        self.suite('native/one')
        with self.assertRaisesRegex(runner.ListError, 'native/gone'):
            self.load({'native/gone': {'exclude': 'reason'}})
        with self.assertRaisesRegex(runner.ListError, 'exlude'):
            self.load({'native/one': {'exlude': 'reason'}})
        with self.assertRaisesRegex(runner.ListError, 'reason'):
            self.load({'native/one': {'exclude': ' '}})

    def test_platform_entries_apply_to_their_platform(self):
        self.suite('native/one')
        entries = {'native/one': {'define': {'A': '1'}, 'windows': {'exclude': 'macOS service', 'define': {'B': '2'}}}}
        self.assertFalse(self.load(entries)[0].exclude)
        self.assertEqual(self.load(entries, 'windows')[0].exclude, 'macOS service')
        self.assertEqual(self.load(entries, 'windows')[0].define, {'A': '1', 'B': '2'})

    def test_results(self):
        self.suite('native/good')
        self.suite('native/bad', PASSING.replace('-E true', '-E false'))
        self.suite('native/empty', 'cmake_minimum_required(VERSION 3.25)\nproject(Probe NONE)\n')
        self.suite('native/broken', PASSING + 'message(FATAL_ERROR "no input")\n')
        self.suite('native/left-out')
        self.script('native/script')
        self.script('native/bad-script', 'raise SystemExit(3)\n')
        command = [['{python}', '{suite}/run.py']]
        results = self.run_all({'native/left-out': {'exclude': 'reason'}, 'native/script': {'commands': command},
                                'native/bad-script': {'commands': command}})
        states = {name: result.state for name, result in results.items()}
        self.assertEqual(states, {'native/good': 'passed', 'native/bad': 'failed', 'native/empty': 'failed',
                                  'native/broken': 'failed', 'native/left-out': 'excluded',
                                  'native/script': 'passed', 'native/bad-script': 'failed'})
        self.assertIn('no tests', results['native/empty'].detail)
        self.assertIn('no input', results['native/broken'].detail)

    def test_a_missing_build_fails_unless_left_out_on_request(self):
        self.script('native/tool')
        entries = {'native/tool': {'commands': [['{python}', '{suite}/run.py', '{build}']]}}
        result = self.run_all(entries)['native/tool']
        self.assertEqual(result.state, 'failed')
        self.assertIn('tools/build.py', result.detail)
        self.assertEqual(self.run_all(entries, without_build=True)['native/tool'].state, 'needs build')

    def test_excluded_cases_must_exist(self):
        self.suite('native/one', PASSING + 'add_test(NAME recorded COMMAND "${CMAKE_COMMAND}" -E false)\n')
        self.assertEqual(self.run_all({'native/one': {'exclude_tests': {'recorded': 'reason'}}})['native/one'].state,
                         'passed')
        result = self.run_all({'native/one': {'exclude_tests': {'recorded': 'reason', 'gone': 'reason'}}})
        self.assertIn('gone', result['native/one'].detail)

    def test_a_hanging_command_is_stopped(self):
        self.script('native/tool', 'import time\ntime.sleep(60)\n')
        result = self.run_all({'native/tool': {'commands': [['{python}', '{suite}/run.py']], 'timeout': 1}})
        self.assertIn('1 seconds', result['native/tool'].detail)

    def test_asserts_stay_in_a_release_build(self):
        self.suite('native/one', '''cmake_minimum_required(VERSION 3.25)
project(Probe CXX)
enable_testing()
add_executable(probe probe.cpp)
add_test(NAME probe COMMAND probe)
''')
        (self.root / 'tests/native/one/probe.cpp').write_text('#include <cassert>\nint main() { assert(false); }\n')
        result = self.run_all({}, environment=runner.create_settings(runner.parse_arguments([])).environment)
        self.assertEqual(result['native/one'].state, 'failed')
        self.assertNotIn('cmake failed', result['native/one'].detail)

    def test_the_configuration_is_that_of_the_game(self):
        self.assertEqual(runner.build_configuration(self.root), 'Release')
        (self.root / 'CMakeCache.txt').write_text('A:STRING=1\nCMAKE_BUILD_TYPE:STRING=Debug\nB:STRING=2\n')
        self.assertEqual(runner.build_configuration(self.root), 'Debug')

    def test_every_processor_is_used(self):
        settings = runner.Settings(root=self.root, platform='macos', architecture='arm64', output=self.root,
                                   build=self.root, jobs=2)
        self.assertEqual([runner.parallel_suites(settings, count) for count in (1, 3, 4)], [1, 2, 2])
        settings.fuzz = 60
        self.assertEqual(runner.parallel_suites(settings, 3), 3)

    def test_commands_get_their_own_player_directory(self):
        self.script('native/tool', 'import os\nassert os.path.isdir(os.environ["CSE_USER_DATA_DIR"])\n'
                                   'assert "SDL_AUDIO_DRIVER" not in os.environ\n')
        entries = {'native/tool': {'commands': [['{python}', '{suite}/run.py']], 'env': {'SDL_AUDIO_DRIVER': None}}}
        self.assertEqual(self.run_all(entries)['native/tool'].state, 'passed')

    def fuzz(self, program):
        """Run a stand-in for a fuzzer, which gets the options of libFuzzer and its two input folders."""
        self.suite('fuzz/probe', 'cmake_minimum_required(VERSION 3.25)\nproject(Probe NONE)\n'
                   'file(COPY "${CMAKE_SOURCE_DIR}/probe" DESTINATION "${CMAKE_BINARY_DIR}/fuzzers")\n')
        path = self.root / 'tests/fuzz/probe/probe'
        path.write_text(f'#!{sys.executable}\nimport pathlib, sys\n'
                        'options = dict(text[1:].split("=") for text in sys.argv[1:-2])\n'
                        'corpus = pathlib.Path(sys.argv[-2])\n' + program)
        path.chmod(0o755)
        (path.parent / 'inputs').mkdir()
        return self.run_all({}, fuzz=7, fuzzing_compiler=Path('clang++'))['fuzz/probe']

    @unittest.skipIf(sys.platform == 'win32', '--fuzz does not run on Windows')
    def test_a_fuzzer_gets_its_time_and_both_input_folders(self):
        result = self.fuzz('assert options["max_total_time"] == "7"\n'
                           'assert corpus.is_dir() and sys.argv[-1].endswith("fuzz/probe/inputs")\n')
        self.assertEqual((result.state, result.tests), ('passed', 1), result.detail)

    @unittest.skipIf(sys.platform == 'win32', '--fuzz does not run on Windows')
    def test_an_input_that_fails_is_named_and_kept_for_the_next_search(self):
        result = self.fuzz('pathlib.Path(options["artifact_prefix"] + "crash-1").write_text("bad")\nsys.exit(77)\n')
        self.assertEqual(result.state, 'failed')
        self.assertIn('probe-failure-crash-1', result.detail)
        kept = [path.read_text() for path in self.root.glob('out/**/corpus/*')]
        self.assertEqual(kept, ['bad'])


class RepositoryListTests(unittest.TestCase):
    def test_every_suite_of_the_repository_is_listed(self):
        for platform in runner.PLATFORMS:
            for sanitize in (False, True):
                with self.subTest(platform=platform, sanitize=sanitize):
                    self.assertTrue(runner.load_suites(ROOT, ROOT / 'tests/suites.json', platform, sanitize))


if __name__ == '__main__':
    unittest.main()
