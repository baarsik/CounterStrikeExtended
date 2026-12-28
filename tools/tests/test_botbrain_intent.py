"""Check the looks cut from views, the networks that learn them and the replay, on synthetic play."""
from contextlib import redirect_stdout
import gc
import io
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_train as trainer  # noqa: E402

if trainer.np is None:
    raise unittest.SkipTest('numpy is required')

import botbrain_hand as hands  # noqa: E402
import botbrain_intent as intent  # noqa: E402
from test_botbrain_rl import rollout_bytes  # noqa: E402
from test_botbrain_train import training_bytes  # noqa: E402

np = trainer.np

GAP = 0.04
PLACE_YAWS = (0.0, 40.0)


def write_recording(path, yaw, pitch=0.0, sight_from=None, places=(), enemy=0.0):
    """A recording of somebody standing still whose view goes as told, with an enemy in this direction from a row on,
    and threat places in these."""
    count = len(yaw)
    pitch = np.broadcast_to(np.asarray(pitch, np.float64), count)
    samples = np.zeros(count, trainer.sample_dtype(trainer.FEATURE_COUNT))
    features = np.zeros((count, trainer.FEATURE_COUNT), np.float32)
    features[:, intent.YAW_SIN], features[:, intent.YAW_COS] = np.sin(np.radians(yaw)), np.cos(np.radians(yaw))
    features[:, intent.PITCH] = pitch / intent.PITCH_DEGREES
    for place, direction in enumerate(places):
        base = intent.THREATS + intent.THREAT_FEATURES * place
        features[:, base] = 0.4
        features[:, base + 1] = intent.wrap(direction - yaw) / intent.YAW_DEGREES
        features[:, base + 2] = -pitch / intent.PITCH_DEGREES
    if sight_from is not None:
        slot = intent.SLOTS[0]
        features[sight_from:, [slot, slot + 1]] = 1.0
        features[sight_from:, slot + 8] = intent.wrap(enemy - yaw[sight_from:]) / intent.YAW_DEGREES
    features[:, intent.SPEED] = 0.1  # slow, but not standing since the round began
    samples['features'] = features
    samples['yaw_bin'] = samples['pitch_bin'] = trainer.RATE_ZERO_BIN
    samples['forward'] = samples['side'] = 1
    samples['time'] = np.arange(count) * GAP
    Path(path).write_bytes(training_bytes(samples))


class Fixed:
    """A network whose outputs are the same whatever it is given; keeps what it was given."""
    law = intent.TurnLaw(np.array([0.0, 0.0, np.log(0.2)]), np.linspace(-0.01, 0.01, intent.TURN_BINS - 1))

    def __init__(self, outputs):
        self.row, self.given = np.asarray(outputs, np.float64), []

    def outputs(self, features, rows):
        return np.tile(self.row, (len(rows), 1))

    def forward(self, inputs):
        self.given.append(inputs)
        return [np.tile(self.row, (len(inputs), 1))]


def look_outputs(log_rate, favoured=None):
    """Outputs that leave looks at a rate, and go anywhere alike or nearly always to one component."""
    outputs = np.zeros(intent.OUTPUTS)
    outputs[-1] = log_rate
    if favoured is not None:
        outputs[favoured] = 30.0
    return outputs


NEVER = -12.0
AT_ONCE = 4.0


def alternating_view(rng, looks, places=PLACE_YAWS):
    """A view that holds each place for about a second, by turns."""
    parts = []
    for index in range(looks):
        here, there = places[index % 2], places[(index + 1) % 2]
        parts += [np.full(10 + rng.geometric(GAP / 0.6), here), np.linspace(here, there, 7)[1:-1]]
    return np.concatenate(parts)


def write_game(path, recording):
    """Two bots' decisions, by turns as in a file of self-play, both those of a recording."""
    samples = trainer.TrainingFile(recording).samples
    records = np.zeros(len(samples), intent.rl.rollout_dtype())
    for name in ('time', 'episode', 'features'):
        records[name] = samples[name]
    second = records.copy()
    second['episode'] += 1
    path.write_bytes(rollout_bytes(np.stack([records, second], axis=1).ravel()))


class IntentTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        # Windows keeps files that are still mapped.
        self.addCleanup(gc.collect)
        self.directory = Path(directory.name)

    def recordings(self, count, looks=60, sight=True):
        rng = np.random.default_rng(3)
        paths = []
        for index in range(count):
            yaw = alternating_view(rng, looks)
            paths.append(self.directory / f'{index}.bbtrain')
            write_recording(paths[-1], yaw, sight_from=len(yaw) - 3 if sight else None, places=PLACE_YAWS)
        return [trainer.TrainingFile(path) for path in paths]

    def test_looks_are_held_views_between_turns(self):
        yaw = np.concatenate([np.zeros(30), np.linspace(0.0, 60.0, 11)[1:-1], np.full(40, 60.0)])
        yaw[10:20] += 1.5  # a small correction
        first, second = intent.find_looks(yaw, np.zeros(len(yaw)), np.arange(len(yaw)) * GAP)
        self.assertEqual((first.arrive, first.leave), (0, 29))
        self.assertEqual((second.arrive, second.leave), (39, len(yaw)))
        self.assertAlmostEqual(first.yaw, 0.0)
        self.assertAlmostEqual(second.yaw, 60.0)

    def test_a_steady_turn_is_no_look(self):
        yaw = np.arange(100) * 2.0
        self.assertEqual(intent.find_looks(yaw, np.zeros(100), np.arange(100) * GAP), [])

    def test_turned_features_are_those_of_the_turned_view(self):
        rng = np.random.default_rng(1)
        yaws, turns = rng.uniform(-180.0, 180.0, 50), rng.uniform(-180.0, 180.0, 50)
        write_recording(self.directory / 'a.bbtrain', yaws, places=PLACE_YAWS, sight_from=0)
        write_recording(self.directory / 'b.bbtrain', intent.wrap(yaws + turns), 10.0, places=PLACE_YAWS, sight_from=0)
        before, after = (trainer.TrainingFile(self.directory / name).samples['features'].astype(np.float32)
                         for name in ('a.bbtrain', 'b.bbtrain'))
        result = intent.turned(before, turns, np.full(50, 10.0))
        columns = [intent.YAW_SIN, intent.YAW_COS, intent.PITCH, intent.THREATS + 1, intent.THREATS + 2,
                   intent.THREATS + 9, intent.SLOTS[0] + 8]
        np.testing.assert_allclose(result[:, columns], after[:, columns], atol=2e-3)

    def test_rays_turn_with_the_view(self):
        features = np.zeros((1, trainer.FEATURE_COUNT), np.float32)
        start, count = intent.EYE_RAYS
        features[0, start:start + count] = np.arange(count)
        result = intent.turned(features, np.array([360.0 / count]), np.zeros(1))
        np.testing.assert_allclose(result[0, start:start + count], np.roll(np.arange(count), -1))

    def rows(self, count, rng):
        rows = np.zeros(count, intent.ROW)
        rows['present'] = rng.random(rows['present'].shape) < 0.5
        rows['yaws'] = rng.uniform(-180.0, 180.0, rows['yaws'].shape)
        rows['pitches'] = rng.uniform(-20.0, 20.0, rows['pitches'].shape)
        rows['yaw'], rows['pitch'] = rng.uniform(-180.0, 180.0, count), rng.uniform(-60.0, 60.0, count)
        rows['turn'], rows['gap'] = rng.uniform(0.1, 1.0, count), GAP
        rows['goes'] = rows['turns'] = rows['leaves'] = rng.random(count) < 0.6
        rows['stays'] = rng.uniform(0.03, 0.5, count)
        return rows

    def test_the_components_cover_the_circle_once(self):
        rng = np.random.default_rng(2)
        rows = self.rows(20, rng)
        middles = -180.0 + 10.0 * (np.arange(36) + 0.5)
        total = sum(intent.mass_around(rows, np.full(20, middle), 5.0) for middle in middles)
        np.testing.assert_allclose(total, 1.0, atol=1e-6)
        # So do windows narrower than a bin.
        total = sum(intent.mass_around(rows, np.full(20, middle), 1.0) for middle in np.arange(-179.0, 180.0, 2.0))
        np.testing.assert_allclose(total, 1.0, atol=1e-6)

    def test_the_gradient_is_that_of_the_losses(self):
        rng = np.random.default_rng(4)
        rows = self.rows(6, rng)
        law = intent.TurnLaw.fit(self.rows(500, rng))
        outputs = rng.standard_normal((6, intent.OUTPUTS))

        def total(outputs):
            _, losses = intent.look_losses(outputs, rows, law)
            return (losses['where'].sum() + losses['fast'].sum() + losses['leave'].sum()) / len(rows)

        gradient, _ = intent.look_losses(outputs, rows, law)
        step = 1e-5
        for column in (0, 7, intent.YAW_BINS + 2, intent.COMPONENTS - 1, intent.COMPONENTS + 4,
                       intent.OUTPUTS - 5, intent.OUTPUTS - 1):
            for row in range(len(rows)):
                moved = outputs.copy()
                moved[row, column] += step
                back = outputs.copy()
                back[row, column] -= step
                self.assertAlmostEqual((total(moved) - total(back)) / (2.0 * step), gradient[row, column], places=5)

    def test_groups_count_by_their_weights(self):
        rng = np.random.default_rng(5)
        groups = [(np.zeros((count, 1)), self.rows(count, rng), weight) for count, weight in ((50, 1.0), (400, 2.0))]
        _, rows = intent.balanced(groups)
        self.assertAlmostEqual(rows['leaves'][50:].sum() / rows['leaves'][:50].sum(), 2.0, places=4)
        # Leaving is as likely a second as before.
        self.assertAlmostEqual(rows['leaves'][:50].sum() / rows['stays'][:50].sum(),
                               groups[0][1]['leaves'].sum() / groups[0][1]['stays'].sum(), places=4)

    def test_learns_to_look_at_the_other_place(self):
        files = self.recordings(40, looks=10)
        looker, expecter = intent.train(files, [], [], 1, intent.Training((32,), 40, 16, 3e-3), 20, 1,
                                        log=lambda *_: None)
        rng = np.random.default_rng(6)
        tracks = intent.Tracks(files, 20, rng)
        settings = intent.Settings(temperature=0.5, expect=0.0, expect_leaving=0.0, pull=0.0)
        yaws, pitches = intent.replay(tracks, rng, intent.Looks(tracks, looker, expecter, settings, 0.0, rng))
        looks = [look for yaw, pitch, times, length in zip(yaws, pitches, tracks.times, tracks.lengths)
                 for look in intent.find_looks(yaw[:length], pitch[:length], times[:length])]
        near = [min(abs(intent.wrap(look.yaw - place)) for place in PLACE_YAWS) < 10.0 for look in looks]
        self.assertGreater(len(looks), 20)
        self.assertGreater(np.mean(near), 0.7)
        # Enemies come into sight straight ahead of the first place.
        features = tracks.features[:, 0].astype(np.float32)
        rows = intent.Looks(tracks, looker, expecter, settings, 0.0, rng).rows(0, tracks.yaw[:, 0], tracks.pitch[:, 0])
        shares = intent.component_shares(expecter.outputs(features, rows), rows)
        masses = [(shares * intent.mass_around(rows, intent.wrap(place - tracks.yaw[:, 0]), 10.0)).sum(axis=1).mean()
                  for place in PLACE_YAWS]
        self.assertGreater(masses[0], 2.0 * masses[1])

    def test_where_enemies_are_expected_is_learned_from_bots_too(self):
        # In people's recordings enemies come out at the first place, in bots' games at the second.
        people = self.recordings(20, looks=4)
        demo, games = self.directory / 'bot.bbtrain', []
        for index in range(10):
            yaw = alternating_view(np.random.default_rng(20 + index), 4)
            write_recording(demo, yaw, sight_from=len(yaw) - 3, places=PLACE_YAWS, enemy=PLACE_YAWS[1])
            games.append(intent.Rollout(self.directory / f'{index}.bbroll'))
            write_game(games[-1].path, demo)
        features, rows = intent.sight_rows(people, 6, np.random.default_rng(1))
        at = np.degrees(np.arctan2(features[:, intent.YAW_SIN], features[:, intent.YAW_COS]))
        for bots, least, most in (([], 0.0, 0.2), (games, 0.45, 0.75)):
            _, expecter = intent.train(people, [], bots, 0, intent.Training((32,), 40, 16, 3e-3), 20, 1,
                                       log=lambda *_: None)
            shares = intent.component_shares(expecter.outputs(features, rows), rows)
            first, second = ((shares * intent.mass_around(rows, intent.wrap(place - at), 10.0)).sum(axis=1).mean()
                             for place in PLACE_YAWS)
            # Bots' games count 1.5 times as much as professionals' recordings.
            self.assertTrue(least <= second / (first + second) <= most, (first, second))
            self.assertGreater(first + second, 0.7)

    def test_model_files_come_back_the_same_and_damaged_ones_are_refused(self):
        rng = np.random.default_rng(7)
        law = intent.TurnLaw.fit(self.rows(300, rng))
        models = [intent.LookModel(trainer.Network([intent.INPUTS, 8, intent.OUTPUTS], rng), trainer.Standardizer(
            rng.standard_normal(intent.INPUTS), rng.random(intent.INPUTS)), law) for _ in range(2)]
        path = self.directory / 'looks.bbintent'
        # Numbers that an f32 holds as they are.
        settings = intent.Settings(temperature=0.75, spread=0.25, expect=2.0, near_yaw=4.0, near_pitch=6.0, pull=9.0,
                                   draws=16)
        intent.write_intent(path, intent.Intent(*models, settings))
        rows = self.rows(5, rng)
        features = rng.standard_normal((5, trainer.FEATURE_COUNT))

        def check(read, settings):
            for written, found in zip(models, read[:2]):
                np.testing.assert_array_equal(written.outputs(features, rows), found.outputs(features, rows))
            self.assertEqual(read.settings, settings)
            self.assertIsNone(read.hand)

        check(intent.read_intent(path), settings)
        data = path.read_bytes()
        # Without a hand there is nothing in it that a game from before hands could not read.
        self.assertEqual(struct.unpack_from('<I', data, 8), (2,))
        # A file of version 1 has no settings and gives the looks it gave.
        header, law = 40, 4 * (3 + intent.TURN_BINS - 1)
        uses = header + law
        path.write_bytes(data[:8] + struct.pack('<I', 1) + data[12:uses]
                         + data[uses + 4 * len(intent.OLD_FILE_SETTINGS):])
        check(intent.read_intent(path), intent.FIRST_SETTINGS)
        for index, name in enumerate(intent.OLD_FILE_SETTINGS):
            for bad in (-1.0, 1e6, float('nan')):
                path.write_bytes(data[:uses + 4 * index] + struct.pack('<f', bad) + data[uses + 4 * index + 4:])
                with self.assertRaises(ValueError, msg=name):
                    intent.read_intent(path)
        # Nor is there a part of a draw.
        path.write_bytes(data[:uses + 4 * index] + struct.pack('<f', 5.5) + data[uses + 4 * index + 4:])
        with self.assertRaises(ValueError):
            intent.read_intent(path)
        for damaged in (data[:-4], data + b'\0' * 4, b'X' + data[1:], data[:8] + b'\x09' + data[9:]):
            path.write_bytes(damaged)
            with self.assertRaises(ValueError):
                intent.read_intent(path)

    def test_a_file_keeps_its_hand(self):
        rng = np.random.default_rng(8)

        def part(inputs, outputs):
            network = trainer.Network([inputs, 8, outputs], rng)
            return network, trainer.Standardizer(rng.standard_normal(inputs), rng.random(inputs))

        law = intent.TurnLaw.fit(self.rows(300, rng))
        models = [intent.LookModel(*part(intent.INPUTS, intent.OUTPUTS), law) for _ in range(2)]
        hand = hands.HandModel(part(hands.INPUTS, hands.BINS), part(hands.INPUTS + hands.BINS, hands.BINS))
        path = self.directory / 'looks.bbintent'
        intent.write_intent(path, intent.Intent(*models, intent.Settings(), hand))
        read = intent.read_intent(path)
        for index, inputs in enumerate((hands.INPUTS, hands.INPUTS + hands.BINS)):
            told = rng.standard_normal((5, inputs)).astype(np.float32)
            np.testing.assert_allclose(read.hand.logits(index, told), hand.logits(index, told), rtol=1e-5, atol=1e-5)
        data = path.read_bytes()
        self.assertEqual(struct.unpack_from('<I', data, 8), (3,))
        # Cut short within the hand, too long, and of a version that has none.
        for damaged in (data[:-4], data[:-4000], data + b'\0' * 4, data[:8] + struct.pack('<I', 2) + data[12:]):
            path.write_bytes(damaged)
            with self.assertRaises(ValueError):
                intent.read_intent(path)
        # With a chance from which on enemies count in full it is of the version that has a place for it.
        settings = intent.Settings(sure=0.25)
        intent.write_intent(path, intent.Intent(*models, settings, hand))
        self.assertEqual(intent.read_intent(path).settings._replace(temperature=0.7), settings)
        data = path.read_bytes()
        self.assertEqual(struct.unpack_from('<I', data, 8), (4,))
        at = 40 + 4 * (3 + intent.TURN_BINS - 1) + 4 * len(intent.OLD_FILE_SETTINGS)
        for bad in (-0.1, 1.1, float('nan')):
            path.write_bytes(data[:at] + struct.pack('<f', bad) + data[at + 4:])
            with self.assertRaises(ValueError):
                intent.read_intent(path)

    def test_an_enemy_who_hardly_comes_counts_little(self):
        tracks = self.still_track()
        shares = []
        # The chance that one comes: even, a tenth of what counts in full, and none.
        for logit in (0.0, np.log(0.01 / 0.99), -30.0):
            expected = look_outputs(logit, 27)
            looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), Fixed(expected), intent.Settings(sure=0.1), 0.0,
                                 np.random.default_rng(1))
            count, there = 0, 0
            for _ in range(4000):
                looks.elapsed[:], looks.target[:], looks.past[:] = 9.0, 0.0, np.nan
                looks.followed[:] = -1
                looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                count += looks.elapsed[0] < 1.0
            looks.looker = Fixed(look_outputs(AT_ONCE))
            for _ in range(500):
                looks.elapsed[:], looks.target[:], looks.past[:] = 9.0, 0.0, np.nan
                looks.followed[:] = -1
                looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                there += 90.0 <= looks.target[0, 0] <= 100.0
            shares.append((count / 4000, there / 500))
        (sure, sure_there), (hardly, _), (never, never_there) = shares
        self.assertAlmostEqual(sure, 1.0 - np.exp(-12.0 * GAP), delta=0.03)
        self.assertAlmostEqual(hardly, 1.0 - np.exp(-1.2 * GAP), delta=0.015)
        self.assertEqual(never, 0.0)
        # Nor does it say where to look: that is one of 36 bins or so again.
        self.assertGreater(sure_there, 0.4)
        self.assertLess(never_there, 0.1)

    def test_how_likely_an_enemy_comes_is_learned_beside_where(self):
        rng = np.random.default_rng(4)
        near, far = self.directory / 'near.bbtrain', self.directory / 'far.bbtrain'
        # Whoever sees threat places meets an enemy within 3 s, whoever sees none never does.
        yaw = np.zeros(120)
        write_recording(near, yaw, sight_from=70, places=PLACE_YAWS)
        write_recording(far, yaw)
        files = [trainer.TrainingFile(path) for path in (near, far)]
        features, rows = intent.chance_rows(files, 1.0, rng)
        with_enemy = rows['file'] == 0
        self.assertTrue(rows['leaves'][with_enemy].all())
        self.assertFalse(rows['leaves'][~with_enemy].any())
        self.assertEqual(features[:, intent.SLOTS[0] + 1].max(), 0.0)
        # The last 3 s of a life in which none came tell nothing, nor does what follows a sight that lasts to its end.
        self.assertEqual(with_enemy.sum(), 70)
        self.assertAlmostEqual((~with_enemy).sum(), 120 - intent.EXPECT_SECONDS / GAP, delta=2)
        law = intent.TurnLaw.fit(self.rows(300, rng))
        network = trainer.Network([intent.INPUTS, 8, intent.OUTPUTS], rng)
        model = intent.LookModel(network, trainer.Standardizer(np.zeros(intent.INPUTS, np.float32),
                                                               np.ones(intent.INPUTS, np.float32)), law)
        before = model.outputs(features, rows)
        with mock.patch.object(intent, 'CHANCE_SHARES', (1.0, 1.0, 1.0)):
            intent.learn_chance(model, files * 400, [], [], rng, log=lambda *_: None)
        after = model.outputs(features, rows)
        np.testing.assert_allclose(after[:, :-1], before[:, :-1], atol=1e-5)
        chances = intent.sigmoid(after[:, -1])
        self.assertGreater(chances[with_enemy].min(), 0.75)
        self.assertLess(chances[~with_enemy].max(), 0.25)

    def test_the_next_enemy_to_come_counts(self):
        path = self.directory / 'twice.bbtrain'
        write_recording(path, np.zeros(250), sight_from=0)
        samples = np.array(trainer.TrainingFile(path).samples)
        # Out of sight before the first sight and between the two.
        samples['features'][np.r_[0:20, 25:200], intent.SLOTS[0] + 1] = 0.0
        path.write_bytes(training_bytes(samples))
        _, rows = intent.chance_rows([trainer.TrainingFile(path)], 1.0, np.random.default_rng(1))
        soon = int(intent.EXPECT_SECONDS / GAP)
        self.assertEqual(len(rows), 20 + 175)
        self.assertTrue(rows['leaves'][:20].all())
        self.assertFalse(rows['leaves'][20:-soon - 1].any())
        self.assertTrue(rows['leaves'][-soon + 1:].all())

    def test_every_group_teaches_the_chance_alike(self):
        meets, waits = self.directory / 'meets.bbtrain', self.directory / 'waits.bbtrain'
        # Views that tell nothing apart, before an enemy comes and where none does.
        write_recording(meets, np.zeros(60), sight_from=50)
        write_recording(waits, np.zeros(125))
        meets, waits = ([trainer.TrainingFile(path)] for path in (meets, waits))
        rng = np.random.default_rng(5)
        law = intent.TurnLaw.fit(self.rows(300, rng))
        # An enemy comes in one of three groups, whichever it is and though the others have ten times the decisions.
        for groups in ((meets * 20, waits * 200, waits * 200), (waits * 200, meets * 20, waits * 200),
                       (waits * 200, waits * 200, meets * 20)):
            model = intent.LookModel(trainer.Network([intent.INPUTS, 8, intent.OUTPUTS], rng),
                                     trainer.Standardizer(np.zeros(intent.INPUTS), np.ones(intent.INPUTS)), law)
            with mock.patch.object(intent, 'CHANCE_SHARES', (1.0, 1.0, 1.0)):
                intent.learn_chance(model, *groups, rng, log=lambda *_: None)
            chance = intent.sigmoid(model.outputs(*intent.chance_rows(waits, 1.0, rng))[:, -1])
            np.testing.assert_allclose(chance, 1.0 / 3.0, atol=0.03)

    def test_the_chance_takes_the_place_of_what_was_said_there(self):
        rng = np.random.default_rng(6)
        network, chance = (trainer.Network([10, *hidden], rng) for hidden in ((8, 6, 4), (5, 3, 1)))
        for one in (network, chance):
            one.biases = [rng.standard_normal(len(bias)).astype(np.float32) for bias in one.biases]
        inputs = rng.standard_normal((20, 10)).astype(np.float32)
        said, own, comes = (one.forward(inputs)[-1] for one in (intent.say_chance(network, chance), network, chance))
        np.testing.assert_allclose(said, np.concatenate([own[:, :-1], comes], axis=1), atol=1e-5)

    def test_an_enemy_who_hardly_comes_holds_no_look(self):
        tracks, view = self.still_track(), (np.zeros(1), np.zeros(1))
        rate = 25.0
        # An enemy is expected where the view is, which makes leaving four times rarer. The chance that one comes: even,
        # half of what counts in full, and none.
        for logit, slower in ((0.0, 0.25), (np.log(0.05 / 0.95), 0.5), (-30.0, 1.0)):
            looks = intent.Looks(tracks, Fixed(look_outputs(np.log(rate))), Fixed(look_outputs(logit, 18)),
                                 intent.Settings(expect=0.0, pull=0.0, sure=0.1), 0.0, None)
            leaves = -np.expm1(-rate * slower * GAP)
            for drawn, left in ((leaves - 0.01, True), (leaves + 0.01, False)):
                looks.rng = SimpleNamespace(random=lambda count, drawn=drawn: np.full(count, drawn))
                looks.elapsed[:] = 9.0
                with mock.patch.object(looks, '_go') as go:
                    looks.advance(0, None, looks.rows(0, *view), *view)
                self.assertEqual(go.called, left, (logit, drawn))

    def test_a_hand_turns_the_view_of_a_replay_to_the_looks(self):
        class Steady:
            """Goes a tenth of the way left in a step."""
            def draw(self, inputs, rng):
                way = np.arctanh(np.clip(inputs[:, [2, 5]].astype(np.float64), -0.999999, 0.999999)) * 50.0
                return 0.1 * way / GAP

        files = self.recordings(1, looks=6)
        tracks = intent.Tracks(files, 1, np.random.default_rng(1))
        looker = Fixed(look_outputs(NEVER))
        looks = intent.Looks(tracks, looker, None, intent.Settings(expect=0.0, expect_leaving=0.0, pull=0.0), 0.0,
                             np.random.default_rng(2))
        looks.target = looks.target + np.array([[30.0, -10.0]])
        yaws, pitches = intent.replay(tracks, np.random.default_rng(3), looks, hand=Steady())
        way = 0.9 ** np.arange(40)
        np.testing.assert_allclose(yaws[0, :40], looks.target[0, 0] - 30.0 * way, atol=0.05)
        np.testing.assert_allclose(pitches[0, :40], looks.target[0, 1] + 10.0 * way, atol=0.05)

    def test_a_hand_is_told_of_the_turn_as_it_began(self):
        class Told:
            """Turns to the left at a steady rate and keeps what it was told."""
            def __init__(self):
                self.inputs = []

            def draw(self, inputs, rng):
                self.inputs.append(inputs.astype(np.float64))
                return np.tile([30.0, 0.0], (len(inputs), 1))

        timing = 2 * len(hands.WAY_DEGREES) + 2 * hands.BACK
        hand = Told()
        tracks = intent.Tracks(self.recordings(1, looks=6), 1, np.random.default_rng(1))
        looks = intent.Looks(tracks, Fixed(look_outputs(AT_ONCE)), None,
                             intent.Settings(expect=0.0, expect_leaving=0.0, pull=0.0), 0.0, np.random.default_rng(2))
        yaws, pitches = intent.replay(tracks, np.random.default_rng(3), looks, hand=hand)
        told = np.stack(hand.inputs)[:, 0]
        since, sizes = -np.log(told[:, timing + 1]), np.expm1(5.0 * told[:, timing + 6])
        begun = np.flatnonzero(since < 1e-6)
        self.assertGreater(len(begun), 3)
        for first, end in zip(begun, [*begun[1:], len(told)]):
            # A look just left was left now. The next decisions come after it, and the turn's size stays.
            times = np.concatenate([[0.0], np.cumsum(tracks.gaps[0, first:end - 1])])
            np.testing.assert_allclose(since[first:end], times, atol=1e-5)
            np.testing.assert_allclose(sizes[first:end], sizes[first], rtol=1e-5)
        # The way left as the last turn began is all of it.
        way = looks.target[0] - np.array([yaws[0, begun[-1]], pitches[0, begun[-1]]])
        self.assertAlmostEqual(sizes[begun[-1]], np.hypot(*way), delta=0.01)

    def test_a_hand_is_told_the_side_on_which_the_look_began(self):
        """A view half a turn past the end was told of the shorter way, and went on all the way round."""
        count = 4
        starts, sides = np.array([10.0, 170.0, -170.0, 0.0]), np.array([90.0, 90.0, -90.0, 90.0])
        past = np.array([20.0, 150.0, 150.0, 200.0])
        looks = SimpleNamespace(elapsed=np.full(count, 0.5), duration=np.full(count, 0.3),
                                start=np.stack([starts, np.zeros(count)], axis=1),
                                target=np.stack([starts + sides, np.zeros(count)], axis=1))
        features = np.zeros((count, trainer.FEATURE_COUNT), np.float32)
        yaw = looks.target[:, 0] + np.sign(sides) * past
        told = intent.turning_to(looks, features, GAP, yaw, np.zeros(count))
        np.testing.assert_allclose(told.way[:, 0], -np.sign(sides) * past)
        # So far beyond it is the same place again, which is nearer the other way.
        yaw = looks.target[:, 0] + np.sign(sides) * 300.0
        told = intent.turning_to(looks, features, GAP, yaw, np.zeros(count))
        np.testing.assert_allclose(told.way[:, 0], np.sign(sides) * 60.0)

    def test_when_looks_are_left_is_learned_again_alone(self):
        rng = np.random.default_rng(13)
        rows = self.rows(600, rng)
        features = rng.normal(size=(len(rows), trainer.FEATURE_COUNT)).astype(np.float32)
        inputs = intent.network_inputs(features, rows).shape[1]
        network = trainer.Network([inputs, 8, intent.OUTPUTS], rng)
        model = intent.LookModel(network, trainer.Standardizer(np.zeros(inputs), np.ones(inputs)), Fixed.law)
        before = [weights.copy() for weights in (*network.weights, *network.biases)]
        stays = intent.find_stays(model, features, rows)
        # Two kinds of people count alike, however many there are of each.
        few = intent.Stays(stays.known[:100], stays.leaves[:100], stays.stays[:100])
        for groups in ([[stays]], [[stays], [few, few]]):
            first, last = intent.fit_leaving(model, groups)
            self.assertLess(last, first)
            # Where it is best, as often is left as is expected.
            rate = np.exp(stays.known @ np.append(network.weights[-1][-1], network.biases[-1][-1]))
            left = expected = 0.0
            for parts in groups:
                share = 1.0 / sum(part.leaves.sum() for part in parts)
                left += share * sum(part.leaves.sum() for part in parts)
                expected += share * sum((rate[:len(part.leaves)] * part.stays).sum() for part in parts)
            self.assertAlmostEqual(expected / left, 1.0, delta=0.01)
        after = [*network.weights, *network.biases]
        for index, (old, new) in enumerate(zip(before, after)):
            if index in (len(network.weights) - 1, len(after) - 1):
                self.assertFalse(np.allclose(old[-1], new[-1]))
                old, new = old[:-1], new[:-1]
            np.testing.assert_array_equal(old, new)

    def test_the_hand_is_learned_from_professionals_if_there_are_any(self):
        paths = {name: self.directory / name for name in ('professional', 'public')}
        for index, path in enumerate(paths.values()):
            path.mkdir()
            write_recording(path / 'a.bbtrain', np.full(40, 10.0 * index))
        for given, wanted in ((('professional', 'public'), 'professional'), (('public',), 'public')):
            options = [text for name in given
                       for text in (('--professionals' if name == 'professional' else '--public'), str(paths[name]))]
            with mock.patch.object(intent, 'train', return_value=(None, None)), \
                    mock.patch.object(intent, 'train_hand') as learned, \
                    mock.patch.object(intent, 'write_intent'), redirect_stdout(io.StringIO()):
                intent.main(['train', '--output', 'none', *options])
            (file,) = learned.call_args.args[0]
            self.assertEqual(Path(file.path).parent.name, wanted)

    def odds_kept(self, error, gap=GAP, rein=0.3):
        """What a rein leaves of the odds of every rate, for a view so many degrees from the look."""
        logits = np.zeros((1, trainer.RATE_BIN_COUNT))
        intent.rein_in(logits, np.array([5.0]), np.array([5.0 + error]), np.array([gap]), rein)
        return np.exp(logits[0])

    def test_a_rein_far_from_the_look_costs_only_turns_away(self):
        zero = trainer.RATE_ZERO_BIN
        # Every turn toward a goal 100 degrees off is free, however slow; none can pass it in one decision by 3.
        kept = self.odds_kept(100.0)
        np.testing.assert_allclose(kept[zero:], 1.0)
        np.testing.assert_allclose(kept[:zero], 0.3)
        np.testing.assert_allclose(self.odds_kept(-100.0), kept[::-1])

    def test_a_rein_costs_turns_past_the_look(self):
        zero = trainer.RATE_ZERO_BIN
        # 12 degrees off, over 0.04 s: more than 15 degrees takes over 375 degrees a second.
        kept = self.odds_kept(12.0)
        slowest = np.concatenate([[0.0], trainer.RATE_EDGES])
        np.testing.assert_allclose(kept[zero:], np.where(slowest > 375.0, 0.3, 1.0))
        np.testing.assert_allclose(kept[:zero], 0.3)

    def test_a_rein_at_the_look_leaves_small_turns_and_rest(self):
        zero = trainer.RATE_ZERO_BIN
        # At the look 4 degrees either way, 100 degrees a second, are free.
        slowest = np.concatenate([[0.0], trainer.RATE_EDGES])
        free = np.where(slowest > 100.0, 0.3, 1.0)
        np.testing.assert_allclose(self.odds_kept(0.0)[zero:], free)
        np.testing.assert_allclose(self.odds_kept(0.0)[:zero + 1], free[::-1])
        # 3 degrees off: 1 more away, 6 toward it.
        kept = self.odds_kept(3.0)
        np.testing.assert_allclose(kept[zero:], np.where(slowest > 150.0, 0.3, 1.0))
        np.testing.assert_allclose(kept[:zero + 1], np.where(slowest > 25.0, 0.3, 1.0)[::-1])

    def test_a_rein_goes_the_short_way_round(self):
        np.testing.assert_allclose(self.odds_kept(-350.0), self.odds_kept(10.0))
        np.testing.assert_allclose(self.odds_kept(360.0), self.odds_kept(0.0))

    def test_a_replay_shows_the_policy_what_its_own_view_sees(self):
        path = self.directory / 'place.bbtrain'
        write_recording(path, np.zeros(200), places=(40.0,))
        tracks = intent.Tracks([trainer.TrainingFile(path)], 1, np.random.default_rng(1))
        outputs = np.full(trainer.OUTPUT_COUNT, -50.0)
        # Always 20 to 35 degrees a second to the left.
        outputs[trainer.RATE_ZERO_BIN + 1 + trainer.RATE_EDGES.index(20.0)] = 50.0
        outputs[trainer.RATE_BIN_COUNT + trainer.RATE_ZERO_BIN] = 50.0
        network = Fixed(outputs)
        yaws, _ = intent.replay(tracks, np.random.default_rng(1), None, intent.Policy(network, np.array, False))
        given = np.concatenate(network.given)
        np.testing.assert_allclose(given[:, intent.THREATS + 1] * 180.0, intent.wrap(40.0 - yaws[0]), atol=0.1)

    def test_a_new_look_keeps_the_last_ones_and_starts_from_the_view(self):
        tracks = self.still_track()
        looks = intent.Looks(tracks, Fixed(look_outputs(AT_ONCE)), None, intent.Settings(), 0.0,
                             np.random.default_rng(1))
        looks.target[:], looks.past[:], looks.age[:] = (1.0, 2.0), ((30.0, 3.0), (50.0, 5.0)), 1.5
        view = np.full(1, 2.0), np.full(1, 1.0)
        # While the turn still lasts no other begins.
        looks.elapsed[:], looks.duration[:] = 0.1, 5.0
        for _ in range(50):
            looks.elapsed[:] = 0.1
            looks.advance(0, None, looks.rows(0, *view), *view)
        np.testing.assert_allclose(looks.target[0], (1.0, 2.0))
        looks.elapsed[:], looks.age[:] = 9.0, 1.5
        while looks.elapsed[0] >= 9.0:
            looks.age[:] = 1.5
            looks.advance(0, None, looks.rows(0, *view), *view)
        np.testing.assert_allclose(looks.past[0], ((1.0, 2.0), (30.0, 3.0)))
        self.assertAlmostEqual(looks.lengths[0, 0], 1.5)
        np.testing.assert_allclose(looks.start[0], (2.0, 1.0))
        self.assertLess(looks.age[0], 0.1)

    def test_a_look_at_a_place_moves_with_it(self):
        tracks = self.still_track()
        tracks.present[0, :, 0], tracks.yaws[0, :, 0] = True, 20.0 + 0.5 * np.arange(tracks.length)
        looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), None, intent.Settings(), 0.0,
                             np.random.default_rng(1))
        looks.target[:], looks.followed[:], looks.last_direction[:] = (21.0, 0.0), 0, 20.0
        for step in range(11):
            looks.follow(step)
        self.assertAlmostEqual(looks.target[0, 0], 26.0, places=4)

    def still_track(self, seconds=8.0):
        path = self.directory / 'still.bbtrain'
        write_recording(path, np.zeros(int(seconds / GAP)))
        return intent.Tracks([trainer.TrainingFile(path)], 1, np.random.default_rng(1))

    def test_a_reined_policy_goes_to_the_end_of_the_look(self):
        tracks = self.still_track()
        for goal in (40.0, -40.0):
            rng = np.random.default_rng(2)
            looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), None, intent.Settings(), 0.0, rng)
            # A turn that would take the looks themselves far longer than the replay.
            looks.target[:] = goal, goal / 4.0
            looks.elapsed[:], looks.duration[:] = 0.0, 1000.0
            policy = intent.Policy(Fixed(np.zeros(trainer.OUTPUT_COUNT)), np.array, rules=False)
            yaws, pitches = intent.replay(tracks, rng, looks, policy, 1e-9)
            self.assertLess(np.abs(yaws[0, 50:] - goal).max(), 5.0)
            self.assertLess(np.abs(pitches[0, 50:] - goal / 4.0).max(), 5.0)

    def test_looks_alone_turn_the_view_smoothly_to_their_end(self):
        tracks = self.still_track()
        rng = np.random.default_rng(2)
        looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), None, intent.Settings(), 0.0, rng)
        looks.target[:] = 40.0, 0.0
        looks.elapsed[:], looks.duration[:] = 0.0, 10 * GAP
        yaws, _ = intent.replay(tracks, rng, looks)
        steps = np.diff(yaws[0])
        self.assertAlmostEqual(yaws[0, 5], 20.0, places=2)
        np.testing.assert_allclose(yaws[0, 10:], 40.0, atol=1e-3)
        self.assertGreaterEqual(steps.min(), -1e-3)
        self.assertLess(max(steps[0], steps[9]), steps[4] / 5.0)

    def test_a_policy_is_told_its_own_last_turn(self):
        tracks = self.still_track()
        outputs = np.full(trainer.OUTPUT_COUNT, -50.0)
        # Always 20 to 35 degrees a second to the left, and up.
        left = trainer.RATE_ZERO_BIN + 1 + trainer.RATE_EDGES.index(20.0)
        outputs[left] = outputs[trainer.RATE_BIN_COUNT + trainer.RATE_BIN_COUNT - 1 - left] = 50.0
        network = Fixed(outputs)
        yaws, pitches = intent.replay(tracks, np.random.default_rng(1), None, intent.Policy(network, np.array, False))
        given = np.concatenate(network.given)
        previous = trainer.PREVIOUS_ACTION_OFFSET
        rates = np.diff(yaws[0]) / tracks.gaps[0, :-1]
        self.assertGreater(rates.min(), 19.9)
        np.testing.assert_allclose(given[1:, previous + 2] * 360.0, rates, atol=1e-2)
        # Up to where the view goes no higher.
        steps = np.diff(pitches[0, :60]) / tracks.gaps[0, :59]
        self.assertLess(steps.max(), -19.9)
        np.testing.assert_allclose(given[1:60, previous + 3] * 360.0, steps, atol=1e-2)
        # How long it has turned this way.
        np.testing.assert_allclose(given[1:20, previous + 17], np.arange(1, 20) * GAP, atol=1e-3)

    def test_the_controls_look_where_the_person_did_and_anywhere(self):
        yaw = np.concatenate([np.zeros(60), np.linspace(0.0, 60.0, 11)[1:-1], np.full(80, 60.0)])
        path = self.directory / 'turn.bbtrain'
        write_recording(path, yaw)
        tracks = intent.Tracks([trainer.TrainingFile(path)], 1, np.random.default_rng(1))
        rng = np.random.default_rng(2)
        person = intent.PersonLooks(tracks, Fixed(look_outputs(AT_ONCE)), None, intent.Settings(), 0.0, rng)
        yaws, _ = intent.replay(tracks, rng, person)
        # There as soon as the person began to turn, one decision later.
        np.testing.assert_allclose(yaws[0], np.where(np.arange(len(yaw)) > 59, 60.0, 0.0), atol=0.1)
        # A network that always looks straight ahead: at random it does not.
        ahead = Fixed(look_outputs(AT_ONCE, favoured=18))
        for settings, most in ((intent.Settings(expect=0.0, expect_leaving=0.0), 11.0), (intent.RANDOM_LOOKS, 180.0)):
            goals = []
            for seed in range(40):
                looks = intent.Looks(tracks, ahead, None, settings, 0.0, np.random.default_rng(seed))
                rows = looks.rows(0, np.zeros(1), np.zeros(1))
                looks.advance(0, None, rows, np.zeros(1), np.zeros(1))
                goals.append(looks.target[0, 0])
            goals = np.array(goals)
            self.assertLessEqual(np.abs(goals).max(), most)
        self.assertGreater((np.abs(goals) > 90.0).sum(), 5)
        self.assertGreater((goals > 0.0).sum(), 5)
        self.assertGreater((goals < 0.0).sum(), 5)

    def test_looks_prefer_where_an_enemy_is_expected(self):
        tracks = self.still_track()
        # Expected in the bin of 90 to 100 degrees.
        expected = Fixed(look_outputs(NEVER, favoured=27))
        settings = intent.Settings(expect_leaving=0.0)
        near = []
        for expecter in (None, expected):
            hits = 0
            for seed in range(200):
                looks = intent.Looks(tracks, Fixed(look_outputs(AT_ONCE)), expecter, settings, 0.0,
                                     np.random.default_rng(seed))
                looks.age[:] = 9.0
                rows = looks.rows(0, np.zeros(1), np.zeros(1))
                looks.advance(0, None, rows, np.zeros(1), np.zeros(1))
                hits += abs(looks.target[0, 0] - 95.0) < 15.0
            near.append(hits)
        # One of 12 looks by chance, and one of 8 draws is enough to find it.
        self.assertLess(near[0], 40)
        self.assertGreater(near[1], 2.5 * near[0])

    def test_expecting_an_enemy_here_holds_the_look(self):
        tracks = self.still_track()
        left = []
        for favoured in (27, 18):
            looks = intent.Looks(tracks, Fixed(look_outputs(0.0)), Fixed(look_outputs(NEVER, favoured)),
                                 intent.Settings(expect=0.0, pull=0.0), 0.0, np.random.default_rng(1))
            count = 0
            for _ in range(2000):
                looks.elapsed[:], looks.age[:], looks.target[:] = 9.0, 1.0, 0.0
                looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                count += looks.elapsed[0] < 1.0
            left.append(count)
        # Bin 18 begins at the view: half of its 10 degrees and more lie within 10 of it.
        self.assertGreater(left[0], 3 * left[1])

    def test_a_likelier_place_draws_the_look_away(self):
        tracks = self.still_track()
        # The last bin is the one the view is at the edge of: what is within 10 degrees is in view already.
        for favoured, pull, chance in ((27, 12.0, 1.0 - np.exp(-12.0 * GAP)), (27, 0.0, 0.0), (17, 12.0, 0.0)):
            looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), Fixed(look_outputs(NEVER, favoured)),
                                 intent.Settings(pull=pull), 0.0, np.random.default_rng(1))
            count = 0
            for _ in range(2000):
                looks.elapsed[:], looks.target[:], looks.past[:] = 9.0, 0.0, np.nan
                looks.followed[:] = -1
                looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                count += looks.elapsed[0] < 1.0
            self.assertAlmostEqual(count / 2000, chance, delta=0.04)

    def test_every_threat_place_and_enemy_out_of_sight_draws_the_look_away(self):
        tracks = self.still_track()
        for candidate in range(intent.WAY):
            expected = Fixed(look_outputs(NEVER, intent.YAW_BINS + candidate))
            for direction, chance in ((60.0, 1.0 - np.exp(-12.0 * GAP)), (0.0, 0.0)):
                tracks.present[:], tracks.yaws[:] = False, 0.0
                tracks.present[0, :, candidate], tracks.yaws[0, :, candidate] = True, direction
                looks = intent.Looks(tracks, Fixed(look_outputs(NEVER)), expected, intent.Settings(pull=12.0), 0.0,
                                     np.random.default_rng(1))
                count = 0
                for _ in range(200):
                    looks.elapsed[:], looks.target[:], looks.past[:] = 9.0, 0.0, np.nan
                    looks.followed[:] = -1
                    looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                    count += looks.elapsed[0] < 1.0
                self.assertAlmostEqual(count / 200, chance, delta=0.12, msg=intent.CANDIDATES[candidate])

    def test_looks_miss_their_place_by_the_part_told(self):
        count = 4000
        rows = np.zeros(count, intent.ROW)
        rows['present'][:, 0], rows['yaws'][:, 0], rows['pitches'][:, 0] = True, 30.0, 10.0
        for part in (1.0, 0.25):
            for kind, degrees in enumerate((intent.NEAR_DEGREES, intent.NEAR_DEGREES, intent.ABOUT_DEGREES)):
                where = np.zeros((count, intent.COMPONENTS))
                where[:, intent.YAW_BINS + kind * intent.CANDIDATE_COUNT] = 50.0
                yaw, pitch, candidate = intent.draw_direction(where, np.zeros((count, intent.PITCH_BINS)), rows,
                                                              np.random.default_rng(1), part)
                self.assertTrue((candidate == 0).all())
                self.assertAlmostEqual(yaw.mean(), 30.0, delta=0.4)
                self.assertAlmostEqual(yaw.std() / (part * degrees), 1.0, delta=0.05)
                if kind == 0:
                    self.assertAlmostEqual(pitch.mean(), 10.0, delta=0.2)
                    self.assertAlmostEqual(pitch.std() / (part * intent.NEAR_PITCH_DEGREES), 1.0, delta=0.05)

    def test_looks_prefer_the_height_an_enemy_is_expected_at(self):
        tracks = self.still_track()
        outputs = look_outputs(NEVER)
        outputs[intent.COMPONENTS + 7] = 30.0  # within a degree of level
        for near_pitch, least, most in ((intent.ANY_HEIGHT, 0, 60), (2.0, 160, 200)):
            hits = 0
            for seed in range(200):
                looks = intent.Looks(tracks, Fixed(look_outputs(AT_ONCE)), Fixed(outputs),
                                     intent.Settings(expect_leaving=0.0, near_pitch=near_pitch), 0.0,
                                     np.random.default_rng(seed))
                looks.elapsed[:], looks.age[:] = 9.0, 9.0
                while looks.elapsed[0] >= 9.0:
                    looks.advance(0, None, looks.rows(0, np.zeros(1), np.zeros(1)), np.zeros(1), np.zeros(1))
                hits += abs(looks.target[0, 1]) < 3.0
            self.assertGreaterEqual(hits, least)
            self.assertLessEqual(hits, most)

    def test_the_heights_cover_all_once(self):
        rng = np.random.default_rng(6)
        rows, shares = self.rows(8, rng), intent.softmax(rng.standard_normal((8, intent.PITCH_BINS)))
        middles = np.arange(-86.0, 90.0, 4.0)
        parts = [intent.heights_around(rows, shares, np.full(8, middle), 2.0) for middle in middles]
        np.testing.assert_allclose(sum(parts)[:, 0], 1.0 - shares[:, -1] / 49.0, atol=0.02)
        np.testing.assert_allclose(sum(parts)[:, intent.OWN_PITCH], 1.0, atol=1e-6)
        np.testing.assert_allclose(intent.heights_around(rows, shares, np.zeros(8), intent.ANY_HEIGHT), 1.0,
                                   atol=1e-12)

    def test_first_sights_teach_where_the_enemy_was(self):
        rng = np.random.default_rng(2)
        # The view goes from 60 to 30 degrees left of the enemy, who comes into sight for good at the end.
        yaw = np.linspace(60.0, 30.0, 200)
        path = self.directory / 'sight.bbtrain'
        write_recording(path, yaw, -5.0, sight_from=150, places=(40.0,))
        features, rows = intent.sight_rows([trainer.TrainingFile(path)], 20, rng)
        self.assertEqual(len(rows), 20)
        at = np.degrees(np.arctan2(features[:, intent.YAW_SIN], features[:, intent.YAW_COS]))
        np.testing.assert_allclose(rows['yaw'], -at, atol=0.2)
        np.testing.assert_allclose(rows['yaws'][:, 0], 40.0 - at, atol=0.2)
        np.testing.assert_allclose(rows['pitch'], -5.0, atol=0.1)
        # Only the last 3 s before, none with him in sight.
        self.assertEqual(features[:, intent.SLOTS[0] + 1].max(), 0.0)
        self.assertLess(at.max(), yaw[149 - int(3.0 / GAP)] + 0.2)
        seen, turned_rows = intent.from_other_views(np.tile(features, (50, 1)), np.tile(rows, 50), rng)
        now = np.degrees(np.arctan2(seen[:, intent.YAW_SIN], seen[:, intent.YAW_COS]))
        np.testing.assert_allclose(intent.wrap(turned_rows['yaw'] + now), 0.0, atol=0.2)
        np.testing.assert_allclose(intent.wrap(turned_rows['yaws'][:, 0] + now - 40.0), 0.0, atol=0.2)
        np.testing.assert_allclose(intent.wrap(seen[:, intent.THREATS + 1] * 180.0 + now - 40.0), 0.0, atol=0.2)
        aside = np.abs(intent.wrap(now - np.tile(at, 50)))
        self.assertTrue(0.4 < (aside < 0.1).mean() < 0.6)
        self.assertTrue(0.1 < (aside > 45.0).mean() < 0.3)

    def test_of_several_enemies_the_nearest_to_the_view_teaches(self):
        path = self.directory / 'several.bbtrain'
        write_recording(path, np.full(100, 20.0), -5.0)
        samples = np.array(trainer.TrainingFile(path).samples)
        # From the view: how far to the left and down, and whether in sight.
        for slot, (left, down, seen) in zip(intent.SLOTS, ((80.0, 10.0, 1.0), (-30.0, 20.0, 1.0), (5.0, 30.0, 0.0))):
            samples['features'][60:, slot], samples['features'][60:, slot + 1] = 1.0, seen
            samples['features'][60:, slot + 8] = left / intent.YAW_DEGREES
            samples['features'][60:, slot + 9] = down / intent.PITCH_DEGREES
        _, rows = intent.sight_rows([SimpleNamespace(samples=samples)], 10, np.random.default_rng(1))
        self.assertEqual(len(rows), 10)
        np.testing.assert_allclose(rows['yaw'], -30.0, atol=0.2)
        np.testing.assert_allclose(rows['pitch'], -5.0 + 20.0, atol=0.1)

    def test_an_enemy_gone_for_a_moment_teaches_nothing_new(self):
        path = self.directory / 'moment.bbtrain'
        write_recording(path, np.zeros(200), sight_from=50)
        seen = np.array(trainer.TrainingFile(path).samples)
        # Out of sight for 0.4 s, or for 0.6 s.
        for rows_gone, learned in ((10, 50), (15, 50 + 15)):
            samples = seen.copy()
            samples['features'][120:120 + rows_gone, intent.SLOTS[0] + 1] = 0.0
            _, rows = intent.sight_rows([SimpleNamespace(samples=samples)], 1000, np.random.default_rng(1))
            self.assertEqual(len(rows), learned)

    def test_expected_places_are_learned_for_views_nobody_had(self):
        rng = np.random.default_rng(5)

        def seen(yaw):
            """What tells the direction of the view, and that the enemy will come out straight ahead of the yaw 0."""
            features, rows = np.zeros((len(yaw), trainer.FEATURE_COUNT), np.float32), np.zeros(len(yaw), intent.ROW)
            features[:, intent.YAW_SIN], features[:, intent.YAW_COS] = np.sin(np.radians(yaw)), np.cos(np.radians(yaw))
            rows['yaw'], rows['goes'], rows['leaves'], rows['stays'] = intent.wrap(-yaw), 1.0, 1.0, 1.0
            return features, rows

        # All looked the same way.
        model = intent.fit(*seen(np.full(4000, 30.0)), Fixed.law, intent.Training((64,), 15, 50, 3e-3), rng,
                           any_view=True)
        views = np.array([30.0, 0.0, -10.0, 60.0])
        features, rows = seen(views)
        shares = intent.component_shares(model.outputs(features, rows), rows)
        near = (shares * intent.mass_around(rows, rows['yaw'].astype(np.float64), 15.0)).sum(axis=1)
        self.assertGreater(near.min(), 0.6, near)

    def test_expected_places_do_not_hang_on_the_looks_before(self):
        rng = np.random.default_rng(5)
        rows, features = self.rows(300, rng), rng.standard_normal((300, trainer.FEATURE_COUNT)).astype(np.float32)
        # Looks before that differ, or they would not be learned from anyway.
        rows['age'], rows['public'] = rng.uniform(0.0, 5.0, 300), rng.integers(0, 2, 300)
        rows['lengths'] = rng.uniform(0.0, 5.0, (300, 2))
        model = intent.fit(features, rows, Fixed.law, intent.Training((16,), 2, 50), rng, any_view=True)
        other = rows.copy()
        other['age'], other['lengths'], other['public'] = 3.0, 2.0, 1.0
        other['present'][:, intent.LAST:intent.LAST + 2] = True
        other['yaws'][:, intent.LAST:intent.LAST + 2] = 50.0
        np.testing.assert_array_equal(model.outputs(features, rows), model.outputs(features, other))
        past = intent.YAW_BINS + np.array([kind * intent.CANDIDATE_COUNT + intent.LAST + back
                                           for kind in range(intent.KINDS) for back in range(2)])
        self.assertLess(intent.component_shares(model.outputs(features, other), other)[:, past].max(), 1e-6)

    def test_bots_games_are_read_as_recordings(self):
        yaw = np.linspace(60.0, 30.0, 200)
        demo, game = self.directory / 'a.bbtrain', self.directory / 'games' / 'b.bbroll'
        write_recording(demo, yaw, sight_from=150)
        game.parent.mkdir()
        write_game(game, demo)
        files = intent.open_recordings([demo, game.parent])
        self.assertEqual(len(files), 2)
        np.testing.assert_array_equal(files[1].samples['features'][:200], files[0].samples['features'])
        self.assertEqual([len(life) for life in intent.split_lives(files[1].samples)], [200, 200])
        tracks = intent.Tracks([files[1]], 5, np.random.default_rng(1))
        self.assertEqual(tracks.count, 2)
        np.testing.assert_allclose(tracks.first, 0.0, atol=0.2)

    def test_a_way_begins_when_a_server_would_give_a_look(self):
        yaw = np.zeros(400)
        path = self.directory / 'again.bbtrain'
        write_recording(path, yaw, sight_from=110)
        file = trainer.TrainingFile(path)
        samples = np.array(file.samples)
        samples['features'][150:, intent.SLOTS[0] + 1] = 0.0
        tracks = intent.Tracks([SimpleNamespace(samples=samples)], 5, np.random.default_rng(1))
        # The enemy was last seen in row 149.
        np.testing.assert_allclose(sorted(tracks.times[:, 0]), [0.0, 149 * GAP + 1.5], atol=GAP + 1e-6)

    def test_time_with_an_enemy_in_sight_teaches_no_looks(self):
        yaw = np.zeros(200)
        path = self.directory / 'sight.bbtrain'
        write_recording(path, yaw, sight_from=80)
        features, rows = intent.look_rows([trainer.TrainingFile(path)], 0.0, 1.0, np.random.default_rng(1))
        self.assertEqual(len(rows), 80)
        self.assertEqual(features[:, intent.SLOTS[0] + 1].max(), 0.0)

    def test_the_networks_are_not_told_the_decision_before(self):
        rng = np.random.default_rng(3)
        rows = self.rows(4, rng)
        features = rng.standard_normal((4, trainer.FEATURE_COUNT))
        changed = features.copy()
        start, count = trainer.PREVIOUS_ACTION_OFFSET, trainer.PREVIOUS_ACTION_FEATURES
        changed[:, start:start + count] = rng.standard_normal((4, count))
        inputs = intent.network_inputs(features, rows)
        np.testing.assert_array_equal(inputs, intent.network_inputs(changed, rows))
        # Nor is anything else kept from them.
        others = np.delete(np.arange(trainer.FEATURE_COUNT), np.arange(start, start + count))
        np.testing.assert_allclose(inputs[:, others], features[:, others], atol=1e-6)

    def test_a_correction_of_the_hand_begins_no_new_look(self):
        yaw = np.zeros(60)
        yaw[30:31] = 8.0
        looks = intent.find_looks(yaw, np.zeros(60), np.arange(60) * GAP)
        self.assertEqual([(look.arrive, look.leave) for look in looks], [(0, 60)])
        yaw[30:35] = 8.0  # 0.16 s are a look of their own
        self.assertEqual(len(intent.find_looks(yaw, np.zeros(60), np.arange(60) * GAP)), 3)

    def test_directions_and_places_turn_with_the_view(self):
        rng = np.random.default_rng(4)
        count = 40
        view, turn = rng.uniform(-180.0, 180.0, count), rng.uniform(-180.0, 180.0, count)
        # Pairs of forward and left, as in src/botbrain/features.cpp: velocity, the ways and places of the 4 goals
        # and of the region to go to, the places and velocities of the 9 players.
        pairs = [0, *(116 + 8 * goal + part for goal in range(4) for part in (2, 5)), 151, 154,
                 *(157 + 28 * slot + part for slot in range(9) for part in (4, 12))]
        world, size = rng.uniform(-180.0, 180.0, (count, len(pairs))), rng.uniform(0.1, 2.0, (count, len(pairs)))

        def seen(view):
            features = np.zeros((count, trainer.FEATURE_COUNT), np.float32)
            features[:, pairs] = size * np.cos(np.radians(world - view[:, None]))
            features[:, np.array(pairs) + 1] = size * np.sin(np.radians(world - view[:, None]))
            return features

        result = intent.turned(seen(view), turn, np.zeros(count))
        columns = np.concatenate([pairs, np.array(pairs) + 1])
        np.testing.assert_allclose(result[:, columns], seen(view + turn)[:, columns], atol=1e-5)

    def test_swings_turn_back_after_ten_degrees(self):
        yaw = np.array([0.0, 5, 15, 30, 25, 28, 10, 0, 4, 9, 2, 20, 20])
        times = np.arange(13) * 0.1
        np.testing.assert_allclose(intent.swing_times(yaw, times), [0.3, 0.7])
        np.testing.assert_allclose(intent.swing_times(-yaw, times), [0.3, 0.7])
        self.assertEqual(intent.swing_times(np.arange(13.0), times), [])
        # With a degree the small ones count too.
        np.testing.assert_allclose(intent.swing_times(yaw, times, 1.0), [0.3, 0.4, 0.5, 0.7, 0.9, 1.0])

    def test_bursts_are_five_turns_back_within_a_second(self):
        steady = np.arange(5) * 0.25
        self.assertEqual(intent.count_bursts(steady), 1)
        self.assertEqual(intent.count_bursts(steady * 1.05), 0)
        self.assertEqual(intent.count_bursts(steady[:4]), 0)
        # One that goes on is one; a pause begins another.
        self.assertEqual(intent.count_bursts(np.arange(20) * 0.2), 1)
        self.assertEqual(intent.count_bursts(np.concatenate([steady, 3.0 + steady])), 2)
        for few in range(4):
            self.assertEqual(intent.count_bursts(steady[:few]), 0)

    def test_tells_of_a_view_with_a_known_course(self):
        gap = 0.05

        def line(end, rows):
            course.extend(np.linspace(course[-1], end, rows + 1)[1:])

        course = [170.0]
        line(100.0, 40)  # the first 2 s do not count
        line(0.0, 10)    # 200 degrees a second for 0.5 s
        line(0.0, 60)    # rest of 3 s
        line(30.0, 6)
        line(0.0, 6)     # back within 1 s: one swing
        line(30.0, 6)
        line(30.0, 20)   # rest of 1 s
        for _ in range(3):
            line(32.0, 2)
            line(30.0, 2)  # 6 turns back in 0.6 s: one burst
        line(40.0, 20)   # 10 degrees a second, no rest
        yaw = np.array(course)
        count = len(yaw)
        features = np.zeros((1, count, trainer.FEATURE_COUNT))
        features[0, :, intent.SPEED], features[0, :, intent.ON_GROUND] = 0.8, 1.0
        # Walks straight ahead, but backwards for 30 rows.
        features[0, :, intent.VELOCITY_FORWARD] = 0.8
        features[0, 60:90, intent.VELOCITY_FORWARD] = -0.8
        tracks = SimpleNamespace(count=1, lengths=np.array([count]), times=np.arange(count)[None] * gap,
                                 yaw=yaw[None], features=features, first=np.array([15.0]), file=np.array([3]))
        (counted,) = intent.count_tells(tracks, yaw[None], np.zeros((1, count)), skip=1.99)
        self.assertEqual((counted['file'], counted['swings'], counted['bursts']), (3, 1, 1))
        self.assertEqual((counted['moving'], counted['backwards']), (count - 40, 30))
        for name, value in (('seconds', (count - 41) * gap), ('rest', 4.0), ('long_rest', 3.0), ('first', 25.0),
                            ('turned', 100.0 + 90.0 + 12.0 + 10.0)):
            self.assertAlmostEqual(counted[name], value, places=5, msg=name)
        (values, _) = intent.summarize([counted])
        table = dict(zip(intent.MEASURES, values))
        self.assertAlmostEqual(table['rests over 2 s, %'], 75.0)
        self.assertAlmostEqual(table['twitch bursts, a min'], 60.0 / counted['seconds'])
        self.assertAlmostEqual(table['first sight, median'], 25.0)
        self.assertAlmostEqual(table['first sight within 15, %'], 0.0)

    def ruled(self, features, lately=0.0):
        """What the rules make of the odds of yaw and pitch rates that were all alike."""
        logits = np.zeros((1, trainer.OUTPUT_COUNT))
        intent.apply_rules(logits, features, np.array([lately]))
        chances = np.exp(logits[0])
        return chances[:trainer.RATE_BIN_COUNT], chances[trainer.RATE_BIN_COUNT:2 * trainer.RATE_BIN_COUNT]

    def test_the_rules_of_the_policy(self):
        zero = trainer.RATE_ZERO_BIN
        slowest = np.concatenate([[0.0], trainer.RATE_EDGES])
        nothing = np.zeros((1, trainer.FEATURE_COUNT), np.float32)
        for odds in self.ruled(nothing):
            np.testing.assert_allclose(odds, 1.0)
        # A threat place 60 degrees to the left: the turns there of at most 60 degrees in 0.25 s have 4 times the
        # odds, and holding still keeps its chance.
        threat = nothing.copy()
        threat[0, intent.THREATS:intent.THREATS + 2] = 0.4, 60.0 / 180.0
        yaw, pitch = self.ruled(threat)
        there = np.where(slowest[1:] <= 240.0, 4.0, 1.0)
        np.testing.assert_allclose(yaw[zero + 1:], there, rtol=1e-5)
        np.testing.assert_allclose(yaw[:zero], 1.0)
        self.assertAlmostEqual(yaw[zero] / yaw.sum(), 1.0 / trainer.RATE_BIN_COUNT)
        np.testing.assert_allclose(pitch, 1.0)
        # Too unlikely a place does nothing.
        threat[0, intent.THREATS] = 0.1
        np.testing.assert_allclose(self.ruled(threat)[0], 1.0)
        # An enemy who went out of sight 1 s ago 45 degrees to the right: turns there within 0.15 s. Not after 2 s.
        slot = intent.SLOTS[1]
        lost = nothing.copy()
        lost[0, [slot, slot + 3, slot + 8]] = 1.0, 1.0 / 5.0, -45.0 / 180.0
        yaw, _ = self.ruled(lost)
        np.testing.assert_allclose(yaw[:zero][::-1], np.where(slowest[1:] <= 300.0, 4.0, 1.0), rtol=1e-5)
        np.testing.assert_allclose(yaw[zero + 1:], 1.0)
        lost[0, slot + 3] = 2.0 / 5.0
        np.testing.assert_allclose(self.ruled(lost)[0], 1.0)
        # After more than 150 degrees to the left a quarter of the odds to go on that way.
        yaw, _ = self.ruled(nothing, 160.0)
        np.testing.assert_allclose(yaw[zero + 1:], 0.25)
        np.testing.assert_allclose(yaw[:zero + 1], 1.0)
        np.testing.assert_allclose(self.ruled(nothing, -160.0)[0], yaw[::-1])
        np.testing.assert_allclose(self.ruled(nothing, 140.0)[0], 1.0)

    def test_a_favoured_turn_leaves_the_chance_to_hold_still(self):
        rng = np.random.default_rng(8)
        logits = rng.standard_normal((3, trainer.RATE_BIN_COUNT))
        before = np.exp(trainer.log_softmax(logits))
        intent.favour(logits, np.array([30.0, -30.0, 0.0]), np.full(3, 4.0), np.full(3, 0.25))
        after = np.exp(trainer.log_softmax(logits))
        zero = trainer.RATE_ZERO_BIN
        np.testing.assert_allclose(after[:, zero], before[:, zero])
        self.assertGreater(after[0, zero + 1:].sum(), before[0, zero + 1:].sum())
        self.assertGreater(after[1, :zero].sum(), before[1, :zero].sum())
        np.testing.assert_allclose(after[2], before[2])

    def test_commands_run_from_demos_to_a_table(self):
        self.recordings(3)
        model, policy = self.directory / 'looks.bbintent', self.directory / 'policy.bbmodel'
        file = trainer.TrainingFile(self.directory / '0.bbtrain')
        rng = np.random.default_rng(9)
        trainer.write_model(policy, trainer.Network([trainer.FEATURE_COUNT, 8, trainer.OUTPUT_COUNT], rng),
                            trainer.Standardizer(np.zeros(trainer.FEATURE_COUNT), np.ones(trainer.FEATURE_COUNT)), file)
        output = io.StringIO()
        with redirect_stdout(output):
            with (mock.patch.object(intent, 'fit_leaving', wraps=intent.fit_leaving) as leavings,
                  mock.patch.object(intent, 'learn_chance', wraps=intent.learn_chance) as chances):
                intent.main(['train', '--output', str(model), '--professionals', str(self.directory), '--rounds', '1',
                             '--bots', str(self.directory),
                             '--hidden', '8', '--epochs', '1', '--tracks', '5', '--hand-steps', '20'])
            learned = intent.read_intent(model)
            # What is written are the looks whose leaving was learned again at the end, by people's own views alone.
            (again_from, groups), _ = leavings.call_args
            self.assertEqual((leavings.call_count, len(groups)), (1, 1))
            for weights, same in zip(again_from.network.weights, learned.looker.network.weights):
                np.testing.assert_array_equal(weights, same)
            # The network of enemies that is written was taught how likely one comes, by all recordings.
            self.assertEqual(chances.call_count, 1)
            (taught, *files), _ = chances.call_args
            self.assertEqual([len(group) for group in files[:3]], [3, 0, 3])
            for weights, same in zip(taught.network.weights, learned.expecter.network.weights):
                np.testing.assert_array_equal(weights, same)
            before, after = intent.fit_leaving(again_from, groups)
            self.assertAlmostEqual(before, after, places=5)
            # All that docs/bot-brain.md says of the hand was measured with this height.
            self.assertEqual(learned.settings.near_pitch, intent.ANY_HEIGHT)
            handed = self.directory / 'handed.bbintent'
            intent.main(['hand', '--model', str(model), '--output', str(handed), '--near-pitch', '20',
                         '--hand-steps', '20', '--seed', '2', str(self.directory)])
            again = self.directory / 'again.bbintent'
            intent.main(['leaving', '--model', str(model), '--output', str(again), '--public', str(self.directory)])
            # Told apart by their style, as the network is told whose looks it is to draw.
            with mock.patch.object(intent, 'look_rows', wraps=intent.look_rows) as reads:
                intent.main(['leaving', '--model', str(model), '--output', str(self.directory / 'both.bbintent'),
                             '--professionals', str(self.directory / '0.bbtrain'), '--public',
                             str(self.directory / '1.bbtrain'), str(self.directory / '2.bbtrain')])
            self.assertEqual([(len(call.args[0]), call.args[1], call.args[2]) for call in reads.call_args_list],
                             [(1, 0.0, intent.STAY_SHARES[0]), (2, 1.0, intent.STAY_SHARES[1])])
            # The chance that an enemy comes can be learned for a file from before.
            settings = learned.settings._replace(sure=0.0)
            old, sure = self.directory / 'old.bbintent', self.directory / 'sure.bbintent'
            intent.write_intent(old, learned._replace(settings=settings))
            intent.main(['chance', '--model', str(old), '--output', str(sure), '--professionals', str(self.directory),
                         '--sure', '0.25'])
            self.assertEqual(intent.read_intent(sure).settings, settings._replace(sure=0.25))
            with self.assertRaises(SystemExit), mock.patch('sys.stderr', io.StringIO()):
                intent.main(['chance', '--model', str(sure), '--output', str(old), '--public', str(self.directory)])
            # Without it a file cannot be asked for it.
            with self.assertRaises(SystemExit), mock.patch('sys.stderr', io.StringIO()):
                intent.main(['replay', '--model', str(old), '--sure', '0.1', str(self.directory)])
            intent.main(['labels', str(self.directory)])
            intent.main(['evaluate', '--model', str(model), str(self.directory)])
            with mock.patch.object(intent, 'replay', wraps=intent.replay) as replays:
                intent.main(['replay', '--model', str(model), '--policy', str(policy), '--tracks', '5',
                             str(self.directory)])
        # Another hand and height, the same looks.
        other = intent.read_intent(handed)
        self.assertEqual(other.settings, learned.settings._replace(near_pitch=20.0))
        for before, after in zip((learned.looker, learned.expecter), (other.looker, other.expecter)):
            for weights, same in zip(before.network.weights, after.network.weights):
                np.testing.assert_array_equal(weights, same)
        self.assertFalse(np.array_equal(learned.hand.parts[0][0].weights[0], other.hand.parts[0][0].weights[0]))
        # The same looks but for when they are left, and the same hand.
        other = intent.read_intent(again)
        for weights, same in zip(learned.looker.network.weights[:-1], other.looker.network.weights[:-1]):
            np.testing.assert_array_equal(weights, same)
        weights, same = learned.looker.network.weights[-1], other.looker.network.weights[-1]
        np.testing.assert_array_equal(weights[:-1], same[:-1])
        self.assertFalse(np.array_equal(weights[-1], same[-1]))
        np.testing.assert_array_equal(learned.hand.parts[0][0].weights[0], other.hand.parts[0][0].weights[0])
        for measure in intent.MEASURES:
            self.assertIn(measure, output.getvalue())
        for column in ('looks alone', "person's looks", 'random looks', 'policy, its rules', 'policy, no rules',
                       'rein 0.3', "rein 0.3, person's", 'rein 0.3, random'):
            self.assertIn(column, output.getvalue())
        # The columns in that order: whose looks, and how strong the rein.
        shown = [(call.kwargs.get('looks'), call.kwargs.get('rein')) for call in replays.call_args_list]
        settings = intent.read_intent(model).settings
        self.assertAlmostEqual(settings.temperature, intent.Settings().temperature, places=6)
        self.assertAlmostEqual(settings.sure, intent.SURE, places=6)
        self.assertEqual(settings._replace(temperature=0.7, sure=0.0), intent.Settings())
        three = [(intent.Looks, settings), (intent.PersonLooks, settings),
                 (intent.Looks, intent.RANDOM_LOOKS)]
        self.assertEqual([looks and (type(looks), looks.settings) for looks, _ in shown], [*three, None, None, *three])
        self.assertEqual([rein for _, rein in shown], [None] * 5 + [0.3] * 3)
        self.assertEqual([call.kwargs.get('hand') is not None for call in replays.call_args_list],
                         [True, False, True] + [False] * 5)
        ruled = [call.kwargs['policy'].rules for call in replays.call_args_list if 'policy' in call.kwargs]
        self.assertEqual(ruled, [True, False, False, False, False])


if __name__ == '__main__':
    unittest.main()
