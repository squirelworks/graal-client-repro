"""Offline tests for the published release ZIP manifest."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import releases_md
from releases_md import BASE, update

VERSION = 'v0.0.6'
TODAY = '2026-11-29'


def row(folder, download='none'):
    return f'| Client | [`{folder}`]({folder}/) | - | - | 0.0.5 | v0.0.5 | {download} | Notes |'


class ReleaseIndexTest(unittest.TestCase):
    def test_escaped_pipes_do_not_shift_release_columns(self):
        original = row('client').replace('Client', r'Client \| Edition').replace(
            'Notes', r'Notes \| examples',
        )
        text, done = update(original, VERSION, ['client'], TODAY, [f'client-{VERSION}-linux.zip'])
        link = f'[Linux]({BASE}/download/{VERSION}/client-{VERSION}-linux.zip)'
        expected = original.replace(' 0.0.5 | v0.0.5 | none ',
                                    f' 0.0.6 | [{VERSION}]({BASE}/tag/{VERSION}) | {link} ')
        self.assertEqual(done, {'client'})
        self.assertEqual(text, expected)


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

    def test_folder_mentions_in_notes_do_not_select_another_clients_row(self):
        other = row('other').replace('Notes', 'See [`client`](client/) for comparison')
        original = other + '\n' + row('client')
        text, done = update(original, VERSION, ['client'], TODAY, [f'client-{VERSION}-linux.zip'])
        self.assertEqual(done, {'client'})
        self.assertEqual(text.splitlines()[0], other)
        self.assertIn(f'client-{VERSION}-linux.zip', text.splitlines()[1])

    def test_older_rerun_leaves_newer_index_and_snapshot_unchanged(self):
        original = ('snapshot taken from the GitHub releases API on 2026-11-01\n'
                    + row('client', 'newer downloads'))
        tag = 'v0.0.4.2'
        result = update(original, tag, ['client'], TODAY, [f'client-{tag}-windows.zip'])
        self.assertEqual(result, (original, set()))

    def test_mixed_rerun_uses_numeric_order_and_updates_only_eligible_rows(self):
        older = row('older').replace('0.0.5', '0.0.9')
        newer = row('newer').replace('0.0.5', '0.0.11')
        tag = 'v0.0.10'
        text, done = update(older + '\n' + newer, tag, ['older', 'newer'], TODAY, [
            f'older-{tag}-linux.zip', f'newer-{tag}-linux.zip',
        ])
        self.assertEqual(done, {'older'})
        self.assertIn(f'older-{tag}-linux.zip', text.splitlines()[0])
        self.assertEqual(text.splitlines()[1], newer)

    def test_same_numbered_tag_can_refresh_downloads(self):
        tag = 'v0.0.5'
        text, done = update(row('client', 'old downloads'), tag, ['client'], TODAY, [
            f'client-{tag}-linux.zip',
        ])
        self.assertEqual(done, {'client'})
        self.assertIn(f'client-{tag}-linux.zip', text)
        self.assertNotIn('old downloads', text)

    def test_identical_same_tag_replay_preserves_snapshot(self):
        seed = ('snapshot taken from the GitHub releases API on 2026-11-01\n'
                '**Level** is the newest release of that client.\n'
                + row('client'))
        windows = f'client-{VERSION}-windows.zip'
        original, _ = update(seed, VERSION, ['client'], TODAY, [windows])
        later = '2026-11-30'
        replay, done = update(original, VERSION, ['client'], later, [windows])
        self.assertEqual((replay, done), (original, {'client'}))

        linux = f'client-{VERSION}-linux.zip'
        changed, done = update(original, VERSION, ['client'], later, [windows, linux])
        self.assertEqual(done, {'client'})
        self.assertIn(f'snapshot taken from the GitHub releases API on {later}', changed)
        self.assertIn(linux, changed)

    def test_noop_cli_does_not_write_index(self):
        windows = f'client-{VERSION}-windows.zip'
        seed = 'snapshot taken from the GitHub releases API on 2026-11-01\n' + row('client')
        original, _ = update(seed, VERSION, ['client'], TODAY, [windows])
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            index = root / 'RELEASES.md'
            index.write_text(original, encoding='utf-8')
            os.utime(index, (1700000000, 1700000000))
            old_mtime = index.stat().st_mtime_ns
            script = root / 'scripts' / 'release' / 'releases_md.py'
            script.parent.mkdir(parents=True)
            with (
                patch.object(releases_md, '__file__', str(script)),
                patch.object(releases_md.sys, 'argv', ['releases_md.py', VERSION, 'client']),
                patch.dict(os.environ, {'ZIPS': windows}),
            ):
                self.assertEqual(releases_md.main(), 0)
            self.assertEqual(index.read_text(encoding='utf-8'), original)
            self.assertEqual(index.stat().st_mtime_ns, old_mtime)

    def test_no_matching_zip_leaves_snapshot_unchanged(self):
        original = 'snapshot taken from the GitHub releases API on 2026-11-01\n' + row('client')
        self.assertEqual(update(original, VERSION, ['client'], TODAY, []), (original, set()))


class PublishedAssetsTest(unittest.TestCase):
    def run_index(self, release, pages):
        windows = f'client-{VERSION}-windows.zip'
        original = row('client')
        responses = [json.dumps(release), pages if isinstance(pages, Exception) else json.dumps(pages)]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            index = root / 'RELEASES.md'
            index.write_text(original, encoding='utf-8')
            script = root / 'scripts' / 'release' / 'releases_md.py'
            script.parent.mkdir(parents=True)
            with (
                patch.object(releases_md, '__file__', str(script)),
                patch.object(releases_md.sys, 'argv', ['releases_md.py', '--published-assets', VERSION, 'client']),
                patch.dict(os.environ, {'GITHUB_REPOSITORY': 'owner/repo', 'ZIPS': f'dist/{windows}'}),
                patch.object(subprocess, 'check_output', side_effect=responses) as api,
            ):
                status = releases_md.main()
            return status, original, index.read_text(encoding='utf-8'), api.call_args_list

    def test_same_tag_keeps_retained_zip_on_later_page(self):
        release = {'id': 42, 'tag_name': VERSION, 'draft': False}
        windows = {'name': f'client-{VERSION}-windows.zip', 'state': 'uploaded'}
        mac = {'name': f'client-{VERSION}-macos-arm64.zip', 'state': 'uploaded'}
        status, _, text, calls = self.run_index(release, [[windows], [mac]])
        self.assertEqual(status, 0)
        self.assertIn(windows['name'], text)
        self.assertIn(mac['name'], text)
        self.assertEqual(calls[0].args[0][-1], f'repos/owner/repo/releases/tags/{VERSION}')
        self.assertEqual(calls[1].args[0], [
            'gh', 'api', '--paginate', '--slurp', 'repos/owner/repo/releases/42/assets?per_page=100',
        ])

    def test_lookup_failures_leave_index_untouched(self):
        published = {'id': 42, 'tag_name': VERSION, 'draft': False}
        for release, pages in [
            ({**published, 'draft': True}, [[]]),
            ({**published, 'tag_name': 'v0.0.5'}, [[]]),
            (published, subprocess.CalledProcessError(1, 'gh')),
            (published, [{'name': 'not a page'}]),
            (published, [[{'name': f'client-{VERSION}-windows.zip', 'state': 'starter'}]]),
        ]:
            with self.subTest(release=release, pages=pages):
                status, original, text, _ = self.run_index(release, pages)
                self.assertEqual(status, 2)
                self.assertEqual(text, original)
