"""CMake must validate actual archive members, independently of path spelling."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_binary_identity import archive, coff

ROOT = Path(__file__).resolve().parents[2]


class ImportArchitectureTests(unittest.TestCase):
    def verify(self, root, architecture, payload, folder):
        library = root / folder / 'provider.lib'
        library.parent.mkdir()
        library.write_bytes(payload)
        return subprocess.run(['cmake', f'-DCSE_BINARY_FILE={library}', f'-DCSE_EXPECTED_ARCH={architecture}',
                               '-P', str(ROOT / 'cmake/BinaryArchitecture.cmake')], capture_output=True, text=True)

    def test_arm64_named_folder_can_hold_valid_x64_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            result = self.verify(Path(directory), 'x64', archive(('one.obj/', coff(0x8664))), 'arm64')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_x64_named_folder_cannot_hide_arm64_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            result = self.verify(Path(directory), 'x64', archive(('one.obj/', coff(0xaa64))), 'x64')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('arm64', result.stdout + result.stderr)

    def test_mixed_archive_cannot_satisfy_x64_target(self):
        with tempfile.TemporaryDirectory() as directory:
            payload = archive(('one.obj/', coff(0x8664)), ('two.obj/', coff(0x14c)))
            result = self.verify(Path(directory), 'x64', payload, 'provider')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('Mixed', result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
