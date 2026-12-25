"""The version command's build details follow the checkout and do not cause needless rebuilds."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'cmake/WriteBuildInfo.cmake'
EPOCH = '1798070400'  # 2026-12-24 00:00 UTC


class BuildInfoTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.source = Path(directory.name) / 'source'
        self.source.mkdir()
        self.header = Path(directory.name) / 'generated/cse_build_info.h'

    def git(self, *arguments):
        return subprocess.run(
            ['git', '-C', str(self.source), '-c', 'user.name=Test', '-c', 'user.email=test@example.invalid',
             '-c', 'commit.gpgsign=false', *arguments], check=True, capture_output=True, text=True).stdout.strip()

    def commit(self):
        self.git('init', '--quiet')
        (self.source / 'file').write_text('one')
        self.git('add', 'file')
        self.git('commit', '--quiet', '--message', 'one')
        return self.git('rev-parse', 'HEAD')

    def write(self, epoch=EPOCH, version='202612.2'):
        subprocess.run(['cmake', f'-DCSE_ROOT={self.source}', f'-DOUTPUT={self.header}', f'-DVERSION={version}',
                        '-P', str(SCRIPT)], check=True, capture_output=True,
                       env={**os.environ, 'SOURCE_DATE_EPOCH': epoch})
        return self.header.read_text()

    def test_commit_and_date(self):
        revision = self.commit()
        # A tag must not replace the commit.
        self.git('tag', '--annotate', 'release', '--message', 'release')
        header = self.write()
        self.assertIn(f'"{revision[:10]}"', header)
        self.assertIn('"2026-12-24"', header)

    def test_version_follows_the_configured_value(self):
        self.commit()
        self.assertIn('#define CSE_BUILD_VERSION "202612.2"', self.write())
        self.assertIn('#define CSE_BUILD_VERSION "devbuild"', self.write(version='devbuild'))

    def test_local_changes_are_marked(self):
        revision = self.commit()
        (self.source / 'file').write_text('two')
        self.assertIn(f'"{revision[:10]}-dirty"', self.write())

    def test_source_archive_has_no_commit(self):
        # A copy without its own .git must not report an enclosing repository.
        subprocess.run(['git', 'init', '--quiet', str(self.source.parent)], check=True)
        self.assertIn('"unknown"', self.write())

    def test_unchanged_details_keep_the_header(self):
        self.commit()
        self.write()
        os.utime(self.header, (1, 1))
        self.write()
        self.assertEqual(self.header.stat().st_mtime, 1)
        self.assertIn('"2026-12-25"', self.write(str(int(EPOCH) + 86400)))
        self.assertNotEqual(self.header.stat().st_mtime, 1)


if __name__ == '__main__':
    unittest.main()
