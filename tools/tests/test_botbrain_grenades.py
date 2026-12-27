"""Check the grenade measures on made-up recordings, written as demo2snap writes them."""
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import botbrain_grenades as grenades
from test_botbrain_spectator import ALIVE, snapshot_bytes

np = grenades.np
# As grenade_set.h has it, not as the tool does.
HEADER = struct.Struct('<8sII64siiIIII')
THROW = struct.Struct('<ffiiiIfI12f')
CARRY = struct.Struct('<fiii')
SEEN, BURST_KNOWN = 1, 2
EXPLOSIVE, SMOKE, FLASH = 4, 9, 25
TERRORIST, CT = 1, 2
STEP = 0.1
SECONDS = 30.0


def grenade_bytes(throws, carries=(), version=1, map_name=b'de_test'):
    """A .bbnades file: throws of (time, weapon, thrower's team, place of the burst or None)."""
    data = [HEADER.pack(b'BBNADES\0', version, HEADER.size, map_name, 48, 0, 0, len(throws), len(carries), 0)]
    for time, weapon, team, burst in throws:
        flags = SEEN | (BURST_KNOWN if burst is not None else 0)
        data.append(THROW.pack(time, time + 1.6 if burst is not None else 0.0, weapon, 1, team, flags, 60.0, 80,
                               *([0.0] * 9), *(burst or (0.0, 0.0, 0.0))))
    data += [CARRY.pack(*carry) for carry in carries]
    return b''.join(data)


class GrenadesTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def game(self, name, throws, enemy=lambda time: (0.0, 0.0, 0.0), alive=lambda time: True, **options):
        """A terrorist far off and an enemy at a place by time."""
        frames = [(time, [(1, TERRORIST, ALIVE, (9000.0, 0.0, 0.0), 0.0, 0.0),
                          (2, CT, ALIVE if alive(time) else 0, enemy(time), 0.0, 0.0)])
                  for time in np.arange(0.0, SECONDS, STEP)]
        path = self.folder / f'{name}.bbsnap'
        path.write_bytes(snapshot_bytes(frames))
        path.with_suffix('.bbnades').write_bytes(grenade_bytes(throws, **options))
        return path

    def counts(self, *arguments, **options):
        return grenades.measure_files([self.game('game', *arguments, **options)])['de_test'][0]

    def test_rate_and_kinds(self):
        counts = self.counts([(5.0, FLASH, TERRORIST, (0.0, 0.0, 0.0)), (6.0, FLASH, TERRORIST, None),
                              (7.0, SMOKE, CT, (0.0, 0.0, 0.0)), (8.0, 0, CT, None)])
        self.assertAlmostEqual(counts['minutes'], 2 * (SECONDS - STEP) / 60.0, places=2)
        self.assertEqual((counts['explosive'], counts['flash'], counts['smoke']), (0, 2, 1))
        row = grenades.row_of([counts])
        self.assertAlmostEqual(row['throws a minute'], 3 / counts['minutes'])
        self.assertAlmostEqual(row['flash share'], 2 / 3)

    def test_wasted_by_distance(self):
        near, far = (900.0, 0.0, 0.0), (1100.0, 0.0, 0.0)
        counts = self.counts([(5.0, FLASH, TERRORIST, near), (6.0, EXPLOSIVE, TERRORIST, far),
                              (7.0, SMOKE, TERRORIST, far), (8.0, FLASH, TERRORIST, None)])
        self.assertEqual((counts['judged'], counts['wasted']), (2, 1))

    def test_enemy_who_comes_later_counts(self):
        def comes(time):
            return (0.0 if time > 10.0 else 5000.0, 0.0, 0.0)
        # Bursts at 6.6 s, seen again at 12.6 s; bursts at 2.6 s, seen again at 8.6 s.
        counts = self.counts([(1.0, FLASH, TERRORIST, (0.0, 0.0, 0.0)), (5.0, FLASH, TERRORIST, (0.0, 0.0, 0.0))],
                             enemy=comes)
        self.assertEqual((counts['judged'], counts['wasted']), (2, 1))

    def test_own_team_is_no_enemy(self):
        # Beside the counter-terrorist, 9000 units from the terrorist.
        counts = self.counts([(5.0, FLASH, CT, (0.0, 0.0, 0.0))])
        self.assertEqual((counts['judged'], counts['wasted']), (1, 1))

    def test_no_enemy_alive_is_not_judged(self):
        counts = self.counts([(5.0, FLASH, TERRORIST, (0.0, 0.0, 0.0))], alive=lambda time: time < 3.0)
        self.assertEqual(counts['judged'], 0)
        self.assertLess(counts['minutes'], (SECONDS + 3.1) / 60.0)

    def test_carried(self):
        path = self.game('game', [], carries=[(1.0, 1, 2, 0), (3.0, 0, 2, 0)])
        _, _, throws, carried = grenades.read_grenades(path.with_suffix('.bbnades'))
        self.assertEqual(len(throws), 0)
        self.assertEqual(carried['counts'].tolist(), [[1, 2, 0], [0, 2, 0]])

    def test_damaged_files(self):
        whole = grenade_bytes([(5.0, FLASH, TERRORIST, (0.0, 0.0, 0.0))])
        nan = grenade_bytes([(5.0, FLASH, TERRORIST, (float('nan'), 0.0, 0.0))])
        path = self.folder / 'bad.bbnades'
        for data in (b'', whole[:50], whole[:-1], whole + b'\0', b'X' + whole[1:], nan, grenade_bytes([], version=2)):
            path.write_bytes(data)
            with self.assertRaises(ValueError):
                grenades.read_grenades(path)

    def test_command(self):
        first = self.game('first', [(5.0, FLASH, TERRORIST, (0.0, 0.0, 0.0))])
        second = self.game('second', [(5.0, EXPLOSIVE, TERRORIST, (5000.0, 0.0, 0.0))])
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(grenades.main([str(first), str(second)]), 0)
        self.assertIn('de_test: 2 recordings', out.getvalue())
        self.assertRegex(out.getvalue(), r'wasted share +0\.50 ± 0\.\d\d')
        other = self.game('other', [], map_name=b'de_other')
        missing = self.game('missing', [])
        missing.with_suffix('.bbnades').unlink()
        for path, why in ((other, 'de_other'), (missing, 'missing.bbnades')):
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(grenades.main([str(path)]), 1)
            self.assertIn(why, err.getvalue())


if __name__ == '__main__':
    unittest.main()
