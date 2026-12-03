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


if __name__ == '__main__':
    unittest.main()
