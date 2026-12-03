"""Exercise the asset archive CLI using synthetic level payloads."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile


SCRIPT = Path(__file__).with_name('needed_assets.py')


class NeededAssetsTests(unittest.TestCase):
    def test_fallback_versions_must_exist_before_replacing_the_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'assets'
            for version in ('older', 'newer'):
                levels = source / version / 'levels'
                levels.mkdir(parents=True)
                (levels / 'shared.nw').write_bytes(b'synthetic shared level')
                (levels / 'override.nw').write_bytes(version.encode())
            archive = root / 'assets.zip'
            archive.write_bytes(b'previous archive')
            (source / 'typo').write_text('a file is not an input directory', encoding='utf-8')

            for fallback in ('newer=typo', 'typo=older'):
                with self.subTest(fallback=fallback):
                    result = subprocess.run(
                        [sys.executable, str(SCRIPT), str(source), str(archive),
                         '--fallback', fallback],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('no input directory for typo', result.stderr)
                    self.assertEqual(archive.read_bytes(), b'previous archive')

            subprocess.run(
                [sys.executable, str(SCRIPT), str(source), str(archive),
                 '--fallback', 'newer=older'],
                capture_output=True, text=True, check=True,
            )
            with zipfile.ZipFile(archive) as result:
                self.assertNotIn('graal-assets/newer/levels/shared.nw', result.namelist())
                self.assertEqual(result.read('graal-assets/older/levels/shared.nw'),
                                 b'synthetic shared level')
                self.assertEqual(result.read('graal-assets/newer/levels/override.nw'), b'newer')


if __name__ == '__main__':
    unittest.main()
