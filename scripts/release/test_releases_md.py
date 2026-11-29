"""Offline tests for the published release ZIP manifest."""
import unittest

from releases_md import BASE, update

VERSION = 'v0.0.6'
TODAY = '2026-11-29'


def row(folder, download='none'):
    return f'| Client | [`{folder}`]({folder}/) | - | - | 0.0.5 | v0.0.5 | {download} | Notes |'


class ReleaseIndexTest(unittest.TestCase):
    def test_omitted_macos_zip_is_not_carried_forward(self):
        old = f'[macOS]({BASE}/download/v0.0.5/client-v0.0.5-macos-arm64.zip)'
        text, done = update(row('client', old), VERSION, ['client'], TODAY, [
            f'dist/client-{VERSION}-windows.zip', f'dist/client-{VERSION}-linux.zip',
        ])
        self.assertEqual(done, {'client'})
        self.assertIn(f'[Linux]({BASE}/download/{VERSION}/client-{VERSION}-linux.zip) · [Windows]', text)
        self.assertNotIn('macos', text)

    def test_include_only_uploaded_architecture_and_generic_zip(self):
        text, done = update(row('client') + '\n' + row('java'), VERSION, ['client', 'java'], TODAY, [
            f'client-{VERSION}-macos-x86_64.zip', f'java-{VERSION}.zip',
        ])
        self.assertEqual(done, {'client', 'java'})
        self.assertIn(f'[macOS (Intel)]({BASE}/download/{VERSION}/client-{VERSION}-macos-x86_64.zip)', text)
        self.assertIn(f'[zip]({BASE}/download/{VERSION}/java-{VERSION}.zip)', text)
        self.assertNotIn('Apple silicon', text)
        self.assertNotIn('[Windows]', text)

    def test_unshipped_and_unselected_rows_stay_unchanged(self):
        original = row('client') + '\n' + row('client-plus') + '\n' + row('other')
        text, done = update(original, VERSION, ['client', 'other'], TODAY, [
            f'client-plus-{VERSION}-linux.zip', 'client-v0.0.60-linux.zip',
            f'other-{VERSION}-macos-arm64.zip',
        ])
        self.assertEqual(done, {'other'})
        self.assertEqual(text.splitlines()[:2], original.splitlines()[:2])
        self.assertIn(f'[macOS (Apple silicon)]({BASE}/download/{VERSION}/other-{VERSION}-macos-arm64.zip)', text)

    def test_no_matching_zip_leaves_snapshot_unchanged(self):
        original = 'snapshot taken from the GitHub releases API on 2026-11-01\n' + row('client')
        self.assertEqual(update(original, VERSION, ['client'], TODAY, []), (original, set()))
