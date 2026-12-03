import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

SCRIPT = Path(__file__).with_name('shared_root.py')

class SourceOutputTests(unittest.TestCase):
    def make_source(self, root):
        src = root / 'input'
        asset = src / '2.05r2' / 'levels' / 'scene.nw'
        asset.parent.mkdir(parents=True)
        body = b'GLEVNW01\n# authored level\n'
        asset.write_bytes(body)
        return src, asset, body

    def run_tool(self, src, out):
        return subprocess.run([sys.executable, str(SCRIPT), str(src), str(out)],
                              capture_output=True, text=True)

    def test_separate_output_preserves_source_and_roundtrips(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src, asset, body = self.make_source(root)
            out = root / 'output.zip'
            out.write_bytes(b'previous separate output')
            result = self.run_tool(src, out)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(asset.read_bytes(), body)
            with zipfile.ZipFile(out) as archive:
                self.assertEqual(archive.read('levels/scene.nw'), body)
                unpacked = root / 'unpacked'
                archive.extractall(unpacked)
            checked = subprocess.run([sys.executable, str(SCRIPT), '--check', str(unpacked), str(src)],
                                     capture_output=True, text=True)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)

    def test_source_alias_refused_before_source_changes(self):
        for dotted in (False, True):
            with self.subTest(dotted=dotted), tempfile.TemporaryDirectory() as tmp:
                src, asset, body = self.make_source(Path(tmp))
                out = asset if not dotted else asset.parent / '..' / 'levels' / asset.name
                result = self.run_tool(src, out)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('source asset', result.stderr)
                self.assertEqual(asset.read_bytes(), body)

    def test_hardlink_alias_refused_when_supported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src, asset, body = self.make_source(root)
            alias = root / 'alias.zip'
            try:
                os.link(asset, alias)
            except (OSError, NotImplementedError) as error:
                self.skipTest('hard links unavailable: ' + str(error))
            result = self.run_tool(src, alias)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('source asset', result.stderr)
            self.assertEqual(asset.read_bytes(), body)
            self.assertEqual(alias.read_bytes(), body)

    def test_new_output_inside_source_is_not_blanket_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, asset, body = self.make_source(Path(tmp))
            out = src / 'new-output.zip'
            result = self.run_tool(src, out)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(asset.read_bytes(), body)
            with zipfile.ZipFile(out) as archive:
                self.assertEqual(archive.read('levels/scene.nw'), body)

if __name__ == '__main__':
    unittest.main()

