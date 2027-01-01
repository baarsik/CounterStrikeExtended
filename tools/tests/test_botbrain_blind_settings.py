"""The settings file and the command line of the blind test."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from botbrain_blind import cli, server, settings  # noqa: E402
from botbrain_blind.names import MEASURES  # noqa: E402

BOTS = {'name': 'old', 'kind': 'bot', 'server': 'server', 'settings': {'bot_type': 'bbot', 'bot_brain_looks': 2}}
PEOPLE = {'name': 'people', 'kind': 'person', 'recordings': ['~/some', 'here']}


def good(**changes):
    return {'server': 'server', 'sources': [BOTS, PEOPLE], **changes}


class SettingsTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def read(self, **changes):
        return settings.Settings(good(**changes), self.root)

    def refuse(self, words, **changes):
        with self.assertRaisesRegex(settings.SettingsError, words):
            self.read(**changes)

    def test_the_defaults_fit_the_time_somebody_has(self):
        made = self.read()
        self.assertEqual((made.pairs, made.block, made.repeats, made.clip_seconds), (24, 8, 4, 20))
        self.assertTrue(24 <= made.pairs + made.repeats <= 30)

    def test_paths_are_taken_from_the_folder_of_the_test(self):
        made = self.read()
        self.assertEqual(made.bsp, self.root / 'server/cstrike/maps/de_dust2.bsp')
        self.assertEqual(made.sources[1].recordings, (Path.home().resolve() / 'some', self.root / 'here'))
        self.assertEqual(made.sources[0].settings, {'bot_type': 'bbot', 'bot_brain_looks': '2'})

    def test_what_cannot_be_balanced_or_shown_is_refused(self):
        self.refuse('multiple of 4', block=6)
        self.refuse('no multiple of 4', pairs=22)
        self.refuse('less than the block', pairs=4)
        self.assertEqual(self.read(pairs=20).pairs, 20)
        self.refuse('only one', pairs=8)
        self.refuse('more than pairs', repeats=17)
        self.refuse('repeat_gap', repeat_gap=9)
        self.refuse('from 8 to 60', clip_seconds=5)
        self.refuse('fewer than', pairs=4, block=4, repeats=0,
                    sources=[{**BOTS, 'name': f'bot{number}'} for number in range(4)])

    def test_sources_are_checked(self):
        self.refuse('2 to 6', sources=[BOTS])
        self.refuse('stands twice', sources=[BOTS, BOTS])
        self.refuse('small letters', sources=[{**BOTS, 'name': 'Old one'}, PEOPLE])
        self.refuse('kind is', sources=[{**BOTS, 'kind': 'robot'}, PEOPLE])
        self.refuse('unknown recordings', sources=[{**BOTS, 'recordings': []}, PEOPLE])
        self.refuse('"recordings"', sources=[BOTS, {**PEOPLE, 'recordings': []}])
        self.refuse('need a "server"', server=None, sources=[{**BOTS, 'server': None}, PEOPLE])

    def test_a_setting_cannot_bring_another_command(self):
        for name, value in (('bot_type', 'x"; quit'), ('bot_type', 'a\nquit'), ('bot type', '1'), ('a', None)):
            self.refuse('cannot be used', sources=[{**BOTS, 'settings': {name: value}}, PEOPLE])
        self.refuse('cannot be used', games={'settings': {'x': '1;quit'}})

    def test_unknown_words_and_measures_are_refused(self):
        self.refuse('unknown pair', pair=3)
        self.refuse('unknown fps', games={'fps': 3})
        self.refuse('no measure', measures=['view_twitches'])
        self.refuse('different names', measures=['go_stop_go'] * 2)
        self.refuse('different names', measures=[['go_stop_go']])
        self.assertEqual(self.read(measures=['go_stop_go']).measures, ['go_stop_go'])
        # Whoever knew the seed could reckon which source is on which side.
        self.refuse('unknown seed', seed=1)
        self.assertNotIn('seed', settings.TEMPLATE)

    def test_kinds_of_values_are_checked(self):
        self.refuse('true or false', games={'spectator_view': 'no'})
        self.refuse('from 5 to 30', games={'recorder_fps': 100})
        for wrong in (50, [50], [75, 50], ['50', 75]):
            self.refuse('update_ms', sources=[BOTS, {**PEOPLE, 'update_ms': wrong}])
        self.assertEqual(self.read(sources=[BOTS, {**PEOPLE, 'update_ms': [50, 75]}]).sources[1].update_ms, (50, 75))

    def test_ports_are_used_once(self):
        self.refuse('stands twice', ports={'page': 27304})
        self.refuse('as many recorders', ports={'games': [27304]})

    def test_a_new_folder_holds_settings_to_fill_in(self):
        folder = settings.Folder(self.root / 'spring')
        settings.create(folder)
        made = settings.load(folder)
        self.assertEqual(len(made.sources), 3)
        self.assertLessEqual(set(made.measures), set(MEASURES))
        with self.assertRaisesRegex(settings.SettingsError, 'not empty'):
            settings.create(folder)

    def test_nothing_changes_a_test_with_answers(self):
        folder = settings.Folder(self.root)
        folder.answers.mkdir()
        (folder.answers / 'first.jsonl').write_text('')
        folder.refuse_with_answers('draw pairs')
        (folder.answers / 'first.jsonl').write_text('{}\n')
        with self.assertRaisesRegex(settings.SettingsError, 'holds answers'):
            folder.refuse_with_answers('draw pairs')


class CommandTests(unittest.TestCase):
    def run_step(self, *arguments):
        said, wrong = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(wrong):
            status = cli.main(list(map(str, arguments)))
        return status, said.getvalue(), wrong.getvalue()

    def test_steps_say_what_is_missing(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root) / 'test'
            self.assertEqual(self.run_step('new', folder)[0], 0)
            status, _, wrong = self.run_step('serve', folder, '--check')
            self.assertEqual(status, 1)
            self.assertIn('pairs.json', wrong)
            for step in ('film', 'check', 'replace'):
                self.assertIn('run "pick" first', self.run_step(step, folder)[2])
            folder.joinpath('sealed').mkdir()
            folder.joinpath('sealed/key.json').write_text('{"pairs": [')
            self.assertIn('key.json: not JSON', self.run_step('film', folder, '--dry-run')[2])
            (folder / settings.SETTINGS_FILE).write_text(json.dumps(good(pairs='x')))
            status, _, wrong = self.run_step('serve', folder, '--check')
            self.assertEqual((status, wrong), (1, 'pairs: a whole number of at least 4\n'))

    def test_every_measure_is_explained(self):
        status, said, _ = self.run_step('pick', '--measures')
        self.assertEqual((status, len(said.splitlines())), (0, len(MEASURES)))

    def test_steps_load_without_fcntl(self):
        """Windows has none: there too every step says what is missing."""
        code = ('import sys; sys.modules["fcntl"] = None; sys.path.insert(0, sys.argv[1]); '
                'from botbrain_blind import check, film, pick, record')
        subprocess.run([sys.executable, '-B', '-c', code, str(TOOLS)], check=True, timeout=60)

    def test_answers_in_another_folder_count_too(self):
        with tempfile.TemporaryDirectory() as root:
            folder, elsewhere = settings.Folder(Path(root) / 'test'), Path(root).resolve() / 'other'
            settings.create(folder)
            folder.pairs.write_text('[]')
            for arguments in (('--check',), ('--trial',), ()):
                with mock.patch.object(server, 'serve', return_value=True) as serve:
                    self.assertEqual(self.run_step('serve', folder.root, '--port', 1, '--answers', elsewhere,
                                                   *arguments)[0], 0)
                    serve.assert_called_once()
                self.assertEqual(folder.elsewhere.exists(), not arguments, arguments)
            folder.refuse_with_answers('draw pairs')
            elsewhere.mkdir()
            (elsewhere / 'first.jsonl').write_text('{}\n')
            with self.assertRaisesRegex(settings.SettingsError, 'other holds answers'):
                folder.refuse_with_answers('draw pairs')

    def test_the_page_needs_no_numpy(self):
        code = ('import sys; sys.modules["numpy"] = None; sys.path.insert(0, sys.argv[1]); '
                'from botbrain_blind import cli, server')
        subprocess.run([sys.executable, '-B', '-c', code, str(TOOLS)], check=True, timeout=60)


if __name__ == '__main__':
    unittest.main()
