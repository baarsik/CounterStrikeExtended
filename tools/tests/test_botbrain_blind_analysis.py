"""The analysis of the blind test, with made-up answers of known strengths. Less than a minute."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))

try:
    import numpy as np

    from botbrain_blind import analyze, reckoning, settings
except ModuleNotFoundError as missing:
    if missing.name != 'numpy':
        raise
    raise unittest.SkipTest('numpy is not installed')

from blind_fixture import answer  # noqa: E402
from botbrain_blind.names import MEASURES  # noqa: E402

KINDS = {'one': 'bot', 'two': 'bot', 'people': 'person'}
SOURCES = list(KINDS)
NAMES = list(MEASURES)
LIKED, OTHER = 'view_twitch_bursts', 'go_stop_go'
FEW = {'draws': 200, 'turns': 300}


def made_up(size, strength, rng, measures=0, effect=0.0, leaning=0.0):
    """Records as join() makes them. The first measure adds "effect" log odds for each unit of its difference."""
    pairs = reckoning.design_pairs(range(len(strength)), size, rng)
    x = rng.standard_normal((size, 2, max(1, measures)))
    half = (strength[pairs[:, 0]] - strength[pairs[:, 1]] + effect * (x[:, 0, 0] - x[:, 1, 0]) + leaning) / 2
    weights = np.stack([np.exp(half), np.full(size, reckoning.TIE), np.exp(-half)], axis=1)
    edges = np.cumsum(weights / weights.sum(axis=1, keepdims=True), axis=1)
    sign = 1 - np.minimum(2, (rng.random((size, 1)) > edges).sum(axis=1))
    score = sign * np.where(rng.random(size) < 1 / 3, 2, 1)
    names = [(SOURCES[a], SOURCES[b]) for a, b in pairs]
    return [{'pair': at + 1, 'a': f'a{at}', 'source': names[at], 'camps': tuple(KINDS[name] for name in names[at]),
             'score': int(score[at]), 'situation': ('calm', 'fight')[at % 2], 'demos': [('x.dem', 100.0)] * 2,
             'measures': [{NAMES[k]: float(x[at, side, k]) for k in range(measures)} for side in (0, 1)],
             'controls': [{}, {}], 'first_played': 'AB'[rng.integers(2)], 'repeats': None, 'reasons': {}, 'marks': [],
             'note': '', 'frames': {}, 'dropped': {}, 'seconds': 110, 'choice_seconds': 50} for at in range(size)]


def true_shares(strength):
    model = reckoning.Model(SOURCES)
    return model.shares(np.concatenate([strength, [np.log(reckoning.TIE), 0]])[None])[0]


class ReckoningTests(unittest.TestCase):
    def test_many_answers_give_the_true_strengths(self):
        strength = np.array([-1.0, 0.0, 1.0])
        records = made_up(6000, strength, np.random.default_rng(1), leaning=0.6)
        result = reckoning.compare(records, SOURCES, np.random.default_rng(2), 100)
        shares = [result['sources'][source]['share'] for source in SOURCES]
        np.testing.assert_allclose(shares, true_shares(strength), atol=0.02)
        strengths = [result['sources'][source]['strength'] for source in SOURCES]
        np.testing.assert_allclose(strengths, strength, atol=0.12)
        self.assertLess(result['p'], 0.02)

    def test_strong_differences_are_found_in_24(self):
        strength = np.array([-2.5, 0.0, 2.5])
        found = right = 0
        for seed in range(20):
            records = made_up(24, strength, np.random.default_rng(seed))
            result = reckoning.compare(records, SOURCES, np.random.default_rng(seed), 300)
            found += result['p'] < 0.05
            ends = next(row for row in result['differences'] if (row['one'], row['other']) == ('one', 'people'))
            right += ends['p'] < 0.05 and ends['chance'] < 0.5
        self.assertGreaterEqual(found, 18)
        self.assertGreaterEqual(right, 18)

    def test_two_sources_are_told_apart_with_all_comparisons_in_mind(self):
        records = made_up(24, np.zeros(3), np.random.default_rng(7))
        rows = reckoning.compare(records, SOURCES, np.random.default_rng(7), 400)['differences']
        for row in rows:
            self.assertGreaterEqual(row['p'], row['p_alone'])
        # The chance that one of three is so far off is clearly above that of a given one.
        self.assertGreater(sum(row['p'] - row['p_alone'] for row in rows), 0.1)

    def test_random_answers_give_nothing(self):
        sources = two = measures = 0
        for seed in range(150):
            rng = np.random.default_rng(1000 + seed)
            records = made_up(24, np.zeros(3), rng, measures=30, leaning=0.5)
            result = reckoning.compare(records, SOURCES, rng, 200)
            sources += result['p'] < 0.05
            two += any(row['p'] < 0.05 for row in result['differences'])
            related = reckoning.relate(records, analyze.groups_of(records), NAMES[:30], rng, 300)
            self.assertEqual(len(related['pairs']), 3)
            measures += any(row['p'] < 0.05 for row in related['found'])
        for count in (sources, two, measures):
            self.assertLessEqual(count, 16)             # 7.5 expected; 16 or more has a chance of 0.4 %

    def test_intervals_hold_the_truth(self):
        for strength in (np.zeros(3), np.array([-1.5, 0.0, 1.5])):
            truth, inside = true_shares(strength), 0
            for seed in range(80):
                rng = np.random.default_rng(5000 + seed)
                result = reckoning.compare(made_up(24, strength, rng), SOURCES, rng, 200)
                inside += sum(result['sources'][source]['low'] <= share <= result['sources'][source]['high']
                              for source, share in zip(SOURCES, truth))
            self.assertGreaterEqual(inside / (3 * 80), 0.90)

    def test_a_measure_that_matters_is_found(self):
        found = wrong = 0
        for seed in range(20):
            rng = np.random.default_rng(300 + seed)
            records = made_up(48, np.zeros(3), rng, measures=30, effect=2.5)
            everything = {analyze.ALL: np.ones(48, bool)}
            sure = [row for row in reckoning.relate(records, everything, NAMES[:30], rng, 600)['found']
                    if row['p'] < 0.05]
            found += any(row['measure'] == NAMES[0] and row['z'] > 0 for row in sure)
            wrong += any(row['measure'] != NAMES[0] for row in sure)
        self.assertGreaterEqual(found, 16)
        self.assertLessEqual(wrong, 5)

    def test_exact_counts(self):
        self.assertAlmostEqual(reckoning.binomial(6, 6), 2 / 64)
        self.assertEqual(reckoning.binomial(3, 6), 1.0)
        np.testing.assert_allclose(reckoning.signed_ranks(np.array([3.0, -1, 0, np.nan, 3])),
                                   [2.5 / 3, -1 / 3, 0, 0, 2.5 / 3])

    def test_more_pairs_show_smaller_preferences(self):
        few, many = (reckoning.power(size, [False, False, True], 3, 38, np.random.default_rng(1), 100, 20)
                     for size in (24, 96))
        for name in ('one_from_the_rest', 'two_sources', 'people_and_bots'):
            self.assertLess(many[name], few[name] or 1.0)
        # Fewer measures named beforehand find what many looked at afterwards would not.
        self.assertEqual([part['looked_at'] for part in few['measures']], [3, 38])
        self.assertLess(many['measures'][0]['share'], many['measures'][1]['share'] + 0.02)


class ReportTests(unittest.TestCase):
    """Whole reports from files: 24 pairs and 2 repeats, of which some are answered."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = settings.Folder(folder.name)
        self.path = self.folder.answers / 'first.jsonl'
        kept = mock.patch.object(analyze, 'POWER_FILE', self.folder.root / 'power.json')
        kept.start()
        self.addCleanup(kept.stop)
        rng = np.random.default_rng(4)
        self.key = {'sources': SOURCES, 'kinds': KINDS, 'chosen_measures': [LIKED], 'clips': {}, 'pairs': []}
        self.measures, self.controls, self.shown = {}, {}, []
        pairings = [('one', 'two'), ('people', 'one'), ('two', 'people')]
        for number in range(1, 25):
            names = [f'{number:03x}{side}{rng.integers(1 << 32):08x}' for side in 'ab']
            for name, source in zip(names, pairings[number % 3]):
                self.key['clips'][name] = {'source': source, 'situation': ('calm', 'fight')[number % 2],
                                           'demo': f'/secret/place/{source}-{number}.dem', 'demo_start': 1000.0,
                                           'slot': number, 'person': 'abc'}
                self.measures[name] = {LIKED: float(rng.random() + 3 * (source != 'people')),
                                       OTHER: float(rng.random()), 'not_a_measure': 1.0, 'shots': None}
                self.controls[name] = {'update_gap_ms': 60.0 + 8 * (source == 'people'), 'stalled_share': 0.0}
            self.shown.append({'pair': number, 'a': names[0], 'b': names[1]})
        # Repeats as pairs 25 and 26, of pairs 1 and 20, their sides swapped.
        for number, old in ((25, 0), (26, 19)):
            self.shown.append({'pair': number, 'a': self.shown[old]['b'], 'b': self.shown[old]['a']})
        self.stops = [8, 16, 26]
        self.write()

    def write(self):
        for path, value in ((self.folder.key, self.key), (self.folder.measures, {'clips': self.measures}),
                            (self.folder.controls, self.controls),
                            (self.folder.pairs, {'pairs': self.shown, 'stops': self.stops})):
            settings.write_json(path, value)

    def source(self, name):
        return self.key['clips'][name]['source']

    def give(self, numbers, choose=None):
        """Answers these pairs; without a choice of their own people are liked more, and else the first bot."""
        self.folder.answers.mkdir(exist_ok=True)
        order = ['two', 'one', 'people']
        with open(self.path, 'a', encoding='utf-8') as file:
            for number in numbers:
                pair = self.shown[number - 1]
                ranks = [order.index(self.source(pair[side])) for side in 'ab']
                choice = choose or ('A2' if ranks[0] > ranks[1] else 'B1')
                row = answer(pair, choice, note=f'note {number}', reasons={'aim': {'A': 'good'}},
                             marks=[{'clip': 'B', 't': 12.5, 'verdict': 'bad', 'together': False, 'rate': 1}])
                file.write(json.dumps(row) + '\n')

    def report(self, **options):
        options = {'power': False, **FEW, **options}
        out = analyze.analyze(self.folder, self.path, **options)
        said = []
        analyze.tell(out, said.append)
        return out, '\n'.join(said)

    def test_a_whole_report(self):
        self.give(range(1, 27))
        out, text = self.report()
        self.assertEqual((out['answers'], out['new_pairs'], out['unanswered']), (26, 24, 0))
        self.assertEqual((out['people_against_bots']['for'], out['people_against_bots']['against']), (16, 0))
        self.assertLess(out['liking']['p'], 0.05)
        self.assertEqual((out['steadiness']['same'], out['steadiness']['opposite']), (2, 0))
        found = out['chosen_measures']['found']
        self.assertEqual({row['measure'] for row in found}, {LIKED})
        self.assertEqual({row['group'] for row in found}, {analyze.ALL, analyze.MIXED, analyze.BOTS})
        self.assertIn(f'LESS {LIKED} is liked', text)
        self.assertEqual({row['measure'] for row in out['other_measures']['found']}, {OTHER})
        self.assertEqual(out['marks'][0]['recording_time'], 1012.5)
        self.assertEqual(out['marks'][0]['recording'], f'{self.source(self.shown[0]["b"])}-1.dem')
        self.assertIn('It goes along with the source', text)
        self.assertIn('Middle pair: 50 s to the choice, 110 s in all', text)
        self.assertTrue(out['balanced'])
        json.dumps(out, allow_nan=False)

    def test_nothing_is_told_of_pairs_without_an_answer(self):
        """Whatever stands in the key, measures and controls of clips without an answer, the report is the same."""
        self.give(range(1, 13))
        self.give([14], 'skip')
        with open(self.path, 'a', encoding='utf-8') as file:
            file.write(json.dumps({**answer(self.shown[14], None), 'note': 'only a draft'}) + '\n')
        before = self.report(power=True)
        answered = {self.shown[number][side] for number in range(12) for side in 'ab'}
        for name, clip in self.key['clips'].items():
            if name not in answered:
                clip.update(source='hidden', situation='hidden', demo='hidden', demo_start=5e5)
                self.measures[name] = {LIKED: 1e6, 'hidden': 1.0, 'view_reversals': 4.0}
                self.controls[name] = {'update_gap_ms': 1e6, 'stalled_share': 1.0}
        self.key.update(sources=['hidden', 'hidden2'], kinds={**KINDS, 'hidden': 'person'}, seed=77, pairs=[{'x': 1}])
        self.write()
        after = self.report(power=True)
        self.assertEqual(before, after)
        for words in (after[1], json.dumps(after[0])):
            self.assertNotIn('hidden', words)
            self.assertNotIn('only a draft', words)
            self.assertNotIn('secret', words)
            for name in self.key['clips']:
                self.assertNotIn(name, words)
        self.assertEqual({mark['pair'] for mark in after[0]['marks']}, set(range(1, 13)))
        # Sealed clips may even be gone from the key: nothing asks for them.
        self.key['clips'] = {name: clip for name, clip in self.key['clips'].items() if name in answered}
        self.write()
        self.assertEqual(self.report(power=True), after)

    def test_a_part_of_the_pairs_is_as_sealed(self):
        """--pairs-until says what a test that stopped there would have said."""
        self.give(range(1, 9))
        alone = self.report()
        self.give(range(9, 27))
        until = self.report(until=8)
        self.assertEqual(alone, until)
        self.assertIn('18 of 26 not looked at here and still sealed', until[1])
        self.assertTrue(until[0]['balanced'])
        self.assertFalse(self.report(until=10)[0]['balanced'])
        self.assertNotIn('note 9', until[1])

    def test_a_repeat_counts_once_the_first_is_answered(self):
        self.give(range(1, 21))
        self.assertIn('No pair was shown twice yet', self.report()[1])
        self.give([25], 'B2')
        self.assertEqual(sum(self.report()[0]['steadiness'][name] for name in ('same', 'opposite', 'one_tie')), 1)

    def test_a_repeat_is_no_answer_of_its_own(self):
        self.give(range(1, 25))
        before = self.report()[0]
        self.give([25, 26], 'A2')
        after = self.report()[0]
        self.assertEqual((before['answers'], after['answers']), (24, 26))
        for part in ('liking', 'people_against_bots', 'side', 'first_played', 'playback', 'reasons', 'recording'):
            self.assertEqual(before[part], after[part], part)
        self.assertEqual(len(after['notes']), 26)

    def test_measures_are_those_named_before_the_start(self):
        self.folder.settings.write_text(json.dumps({'measures': [OTHER]}))
        self.give(range(1, 27))
        out, text = self.report()
        self.assertEqual(out['chosen'], [LIKED])
        self.assertIn('the settings name other measures now', text)

    def test_the_first_test_kept_all_beside_the_pairs(self):
        """Its key named no kinds and no measures, and its pairs were a plain list."""
        del self.key['kinds'], self.key['chosen_measures']
        settings.write_json(self.folder.root / 'key.json', self.key)
        settings.write_json(self.folder.root / 'measures.json', {'names': {}, 'clips': self.measures})
        settings.write_json(self.folder.root / 'controls.json', self.controls)
        settings.write_json(self.folder.pairs, self.shown)
        for path in (self.folder.key, self.folder.measures, self.folder.controls):
            path.unlink()
        self.give(range(1, 13))
        out, text = self.report()
        self.assertIn('"--bots NAMES" tells it', text)
        self.assertEqual(out['people_against_bots']['for'], 0)
        out, text = self.report(bots=['one', 'two'], chosen=[LIKED])
        self.assertEqual((out['people_against_bots']['for'], out['chosen']), (8, [LIKED]))
        with self.assertRaisesRegex(settings.SettingsError, "no answered pair has a source 'on'; they have one,"):
            self.report(bots=['on', 'two'])

    def test_names_of_bots_tell_nothing_of_sealed_pairs(self):
        """A source that comes only in pairs without an answer is refused as one that is nowhere."""
        del self.key['kinds']
        self.give([1])
        met = {self.source(self.shown[0][side]) for side in 'ab'}
        sealed, = set(SOURCES) - met
        self.write()
        said = []
        for name in (sealed, 'nowhere'):
            with self.assertRaises(settings.SettingsError) as raised:
                self.report(bots=[name])
            said.append(str(raised.exception).replace(name, '?'))
        self.assertEqual(said[0], said[1])

    def test_a_key_that_knows_the_bots_is_not_overruled(self):
        self.give(range(1, 13))
        with self.assertRaisesRegex(settings.SettingsError, 'says itself who is a bot'):
            self.report(bots=['one'])

    def test_nothing_is_claimed_from_noise_or_little(self):
        self.give(range(1, 6))
        text = self.report()[1]
        self.assertIn('5 answers: too few to tell', text)
        for words in ('is liked more', 'not equally', 'is liked,'):
            self.assertNotIn(words, text)

    def test_only_ties(self):
        self.give(range(1, 25), '0')
        text = self.report()[1]
        self.assertIn('? to     ?', text)
        self.assertNotIn('50 % to  50 %', text)

    def test_stalled_recordings_are_told_apart(self):
        self.controls[self.shown[4]['a']]['stalled_share'] = 0.4
        self.write()
        self.give(range(1, 25))
        out, text = self.report()
        self.assertEqual((out['recording']['left_out'], out['recording']['without_stalled']['pairs']), ([5], 23))
        self.assertIn('Without the pairs with stalled clips (5)', text)

    def test_missing_files_are_named(self):
        with self.assertRaisesRegex(settings.SettingsError, 'no answers at'):
            self.report()
        pairs = self.folder.pairs.read_bytes()
        self.folder.pairs.unlink()
        with self.assertRaisesRegex(settings.SettingsError, 'run "pick" first'):
            self.report()
        self.folder.pairs.write_bytes(pairs)
        self.give([1])
        self.folder.key.unlink()
        with self.assertRaisesRegex(settings.SettingsError, 'key.json'):
            self.report()


class PowerFileTests(unittest.TestCase):
    def test_power_is_kept_outside_of_the_test(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / 'deep/power.json'
            first = analyze.limits([12], [False, True], 0, 2, path)
            path.write_text(path.read_text().replace('"pairs": 12', '"pairs": 13'))
            self.assertEqual(analyze.limits([12], [False, True], 0, 2, path)[0]['pairs'], 13)
            self.assertIn('12 pairs: one of two given sources', analyze.tell_power(first[0]))


if __name__ == '__main__':
    unittest.main()
