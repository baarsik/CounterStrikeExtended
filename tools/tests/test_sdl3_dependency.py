"""Pinned SDL3 header payload regression tests."""
from pathlib import Path
import importlib.util
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location('sdl3_dependency', ROOT / 'tools/sdl3_dependency.py')
sdl3 = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(sdl3)


class PayloadTests(unittest.TestCase):
    def test_pinned_payload_identity(self):
        entries = sdl3.validate_payload(ROOT / 'src/external/SDL3')
        self.assertGreater(len(entries), 80)
        self.assertIn('include/SDL3/SDL.h', entries)
        self.assertFalse(any(relative.startswith(('lib/', 'cmake/')) for relative in entries))

    def test_missing_and_mutated_providers_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            payload = Path(directory) / 'SDL3'
            shutil.copytree(ROOT / 'src/external/SDL3', payload)
            for relative in ['include/SDL3/SDL.h', 'include/SDL3/SDL_version.h', 'LICENSE.txt']:
                with self.subTest(relative=relative):
                    path = payload / relative
                    original = path.read_bytes()
                    path.unlink()
                    with self.assertRaisesRegex(ValueError, 'Missing SDL3 payload'):
                        sdl3.validate_payload(payload)
                    path.write_bytes(original + b'changed')
                    with self.assertRaisesRegex(ValueError, 'SDL3 hash mismatch'):
                        sdl3.validate_payload(payload)
                    path.write_bytes(original)

    def test_manifest_cannot_drop_pinned_files(self):
        with tempfile.TemporaryDirectory() as directory:
            payload = Path(directory) / 'SDL3'
            shutil.copytree(ROOT / 'src/external/SDL3', payload)
            manifest = payload / 'SHA256SUMS'
            manifest.write_text('\n'.join(manifest.read_text().splitlines()[1:]) + '\n')
            with self.assertRaisesRegex(ValueError, 'manifest hash mismatch'):
                sdl3.validate_payload(payload)

    def test_cmake_validation_matches_provider_failures(self):
        with tempfile.TemporaryDirectory() as directory:
            sdk = Path(directory) / 'sdk'
            payload = sdk / 'external/SDL3'
            shutil.copytree(ROOT / 'src/external/SDL3', payload)
            command = ['cmake', '-DCSE_SDK_DIR=' + str(sdk), '-P', str(ROOT / 'cmake/SDL3Dependency.cmake')]
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
            for relative in ['include/SDL3/SDL.h', 'include/SDL3/SDL_version.h']:
                path = payload / relative
                original = path.read_bytes()
                path.unlink()
                failed = subprocess.run(command, capture_output=True, text=True)
                self.assertNotEqual(failed.returncode, 0)
                self.assertIn('Missing SDL3 payload', failed.stderr)
                path.write_bytes(original + b'changed')
                failed = subprocess.run(command, capture_output=True, text=True)
                self.assertNotEqual(failed.returncode, 0)
                self.assertIn('SDL3 hash mismatch', failed.stderr)
                path.write_bytes(original)


if __name__ == '__main__':
    unittest.main()
