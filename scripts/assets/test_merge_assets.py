#!/usr/bin/env python3
"""Offline tests for per-client asset merging."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class MergeAssetsTest(unittest.TestCase):
    def test_common_requires_matching_path_case_and_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            one, two, out = (root / name for name in ('first', 'second', 'out'))
            for folder, mixed_name in ((one, 'Blue.png'), (two, 'blue.png')):
                (folder / 'tiles').mkdir(parents=True)
                (folder / 'tiles' / mixed_name).write_bytes(b'mixed fixture')
                (folder / 'tiles' / 'shared.png').write_bytes(b'shared fixture')
                (folder / 'tiles' / 'different.png').write_bytes(folder.name.encode())
            subprocess.run(
                [sys.executable, str(Path(__file__).with_name('merge_assets.py')),
                 str(out), f'first={one}', f'second={two}'],
                check=True,
                capture_output=True,
            )
            self.assertEqual((out / 'first/tiles/Blue.png').read_bytes(), b'mixed fixture')
            self.assertEqual((out / 'second/tiles/blue.png').read_bytes(), b'mixed fixture')
            self.assertEqual((out / 'common/tiles/shared.png').read_bytes(), b'shared fixture')
            self.assertEqual((out / 'first/tiles/different.png').read_bytes(), b'first')
            self.assertEqual((out / 'second/tiles/different.png').read_bytes(), b'second')
            self.assertEqual(sorted(p.name for p in (out / 'common/tiles').iterdir()), ['shared.png'])


    def test_invalid_input_is_reported_before_any_output_is_written(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            earlier = root / 'earlier'
            later = root / 'later'
            earlier.mkdir()
            later.mkdir()
            (earlier / 'shared.png').write_bytes(b'synthetic shared bytes')
            (later / 'shared.png').write_bytes(b'synthetic shared bytes')
            (earlier / 'old.png').write_bytes(b'synthetic old tiles')
            not_a_dir = root / 'not-a-dir'
            not_a_dir.write_bytes(b'wrong input type')

            def merge(out, source):
                return subprocess.run(
                    [sys.executable, str(Path(__file__).with_name('merge_assets.py')), str(out), f'old={earlier}', f'new={source}'],
                    capture_output=True, text=True, check=False,
                )

            for invalid in (root / 'missing', not_a_dir):
                with self.subTest(invalid=invalid.name):
                    out = root / f'out-{invalid.name}'
                    result = merge(out, invalid)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('new: asset input directory', result.stderr)
                    self.assertFalse(out.exists())

                    existing = root / f'existing-{invalid.name}'
                    (existing / 'old').mkdir(parents=True)
                    sentinel = existing / 'old' / 'old.png'
                    sentinel.write_bytes(b'previous merged output')
                    before = sorted(p.relative_to(existing) for p in existing.rglob('*'))
                    result = merge(existing, invalid)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('new: asset input directory', result.stderr)
                    self.assertEqual(
                        sorted(p.relative_to(existing) for p in existing.rglob('*')), before,
                    )
                    self.assertEqual(sentinel.read_bytes(), b'previous merged output')

            out = root / 'valid'
            result = merge(out, later)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((out / 'common' / 'shared.png').read_bytes(), b'synthetic shared bytes')
            self.assertEqual((out / 'old' / 'old.png').read_bytes(), b'synthetic old tiles')


if __name__ == '__main__':
    unittest.main()
