"""The learned bot is one tested whole: its files, the servers' defaults, a replay's and the documents must agree."""

import hashlib
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ZBOT = ROOT / 'src/deploy/zbot'
GAME = ROOT / 'src/cstrike/regamedll'
# What the shipped policy and looks were tested with. Change a value only together with a test of the whole.
TESTED = {
    'bot_type': 'zbot', 'bot_brain_onset': '1', 'bot_brain_odds_off': '15', 'bot_brain_sidestep': '0',
    'bot_brain_looks': '2', 'bot_brain_wall_looks': '1', 'bot_brain_stops': '1', 'bot_brain_way': '0',
    'bot_brain_hurry': '0', 'bot_brain_lookout': '0', 'bot_brain_place_costs': '0', 'bot_brain_beside_cost': '0.15',
    'bot_brain_temperature': '1', 'bot_brain_grenade_presence': '1', 'bot_brain_grenade_lead': '1',
    'bot_brain_grenade_places': '0', 'bot_brain_grenade_run': '0',
}
MAPS = ('de_dust2', 'de_inferno', 'de_nuke', 'de_train')


def server_defaults():
    defaults = {}
    for path in GAME.glob('bot_brain_*.cpp'):
        source = path.read_text(encoding='utf-8')
        texts = dict(re.findall(r'^char (\w+)\[\] = "([^"]*)";', source, re.M))
        for name, default in re.findall(r'cvar_t cv_\w+ = \{\s*(\w+),\s*(\w+),', source):
            defaults[texts[name]] = texts[default]
    return defaults


class BotDefaultsTests(unittest.TestCase):
    def test_servers_play_the_bot_that_was_tested(self):
        defaults = server_defaults()
        self.assertEqual({name: defaults.get(name) for name in TESTED}, TESTED)

    def test_the_readme_names_every_setting_and_its_default(self):
        rows = dict(re.findall(r'^\| `(\w+)` \| (\S+) \|', (ROOT / 'README.md').read_text(encoding='utf-8'), re.M))
        for name, default in server_defaults().items():
            with self.subTest(name):
                self.assertEqual(rows.get(name), f'`{default}`' if default else '*(empty)*')

    def test_a_replay_plays_as_servers_do(self):
        replay = (ROOT / 'src/botbrain/demo/replay.h').read_text(encoding='utf-8')
        library = (ROOT / 'src/botbrain/include/botbrain/botbrain.h').read_text(encoding='utf-8')
        defaults = server_defaults()

        def constant(name):
            return re.search(rf'\b{name} =\s*([^;]+);', replay).group(1)

        def value(name):
            return re.search(rf'\b{name} = (?:1u << )?(\d+),', library).group(1)

        for name in ('Temperature', 'Onset'):
            self.assertEqual(float(constant(f'Server{name}').rstrip('f')), float(defaults[f'bot_brain_{name.lower()}']))
        self.assertEqual(value(constant('ServerLooks')), defaults['bot_brain_looks'])
        self.assertEqual(constant('ServerStops'), defaults['bot_brain_stops'])
        self.assertEqual(constant('ServerWallLooks'), defaults['bot_brain_wall_looks'])
        rules = [int(value(rule)) for rule in constant('ServerOddsOff').split(' | ')]
        self.assertEqual(str(sum(1 << rule for rule in rules)), defaults['bot_brain_odds_off'])

    def test_the_shipped_files_are_those_the_readme_tells_of(self):
        text = (ZBOT / 'README.md').read_text(encoding='utf-8')
        for name in ('policy.bbmodel', 'looks.bbintent'):
            with self.subTest(name):
                digest = hashlib.sha256((ZBOT / 'cstrike/botbrain' / name).read_bytes()).hexdigest()
                start = text.index(f'`cstrike/botbrain/{name}` ')
                self.assertEqual(re.search(r'`([0-9a-f]{64})`', text[start:]).group(1), digest)
        for map_name in MAPS:
            for kind in ('nav', 'bbthreat', 'bbpresence', 'bbopen'):
                self.assertTrue((ZBOT / 'cstrike/maps' / f'{map_name}.{kind}').is_file(), f'{map_name}.{kind}')

    def test_git_keeps_the_bytes_of_the_binary_files(self):
        attributes = (ROOT / '.gitattributes').read_text(encoding='utf-8')
        for path in (*ZBOT.glob('cstrike/botbrain/*'), *ZBOT.glob('cstrike/maps/*')):
            if path.suffix.startswith('.bb'):
                self.assertIn(f'src/deploy/zbot/{path.parent.relative_to(ZBOT).as_posix()}/*{path.suffix} binary',
                              attributes)


if __name__ == '__main__':
    unittest.main()
