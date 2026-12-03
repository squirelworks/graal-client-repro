"""Offline coverage for the combined release notes fallback."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import combined_notes


class CombinedNotesTest(unittest.TestCase):
    version = 'v0.0.4'
    folder = 'graal-b1-19980906'
    zip_name = f'{folder}-{version}-windows.zip'

    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        client = root / self.folder
        client.mkdir()
        (client / 'RELEASE_NOTES.md').write_text(
            "# Test client\n\n## What's new in v0.0.4\n\n- Fixture change.\n",
            encoding='utf-8',
        )
        self.enterContext(patch.object(combined_notes, 'ROOT', str(root)))

    def test_compact_links_use_release_tag_and_version_anchor(self):
        for release in ('', 'v0.0.4r1'):
            with (
                self.subTest(release=release),
                patch.dict(os.environ, {'RELEASE': release}),
                patch.object(combined_notes, 'LIMIT', 0),
            ):
                text = combined_notes.notes(self.version, [self.folder], [self.zip_name])
                tag = release or self.version
                self.assertIn(f'/blob/{tag}/{self.folder}/RELEASE_NOTES.md#whats-new-in-v004', text)
                self.assertIn('1 zip', text)
                self.assertNotIn('Fixture change.', text)

    def test_full_notes_use_version_for_zip_and_section(self):
        with patch.dict(os.environ, {'RELEASE': 'v0.0.4r1'}):
            text = combined_notes.notes(self.version, [self.folder], [self.zip_name])
        self.assertIn('released together at v0.0.4r1', text)
        self.assertIn(self.zip_name, text)
        self.assertIn('Fixture change.', text)


    def test_section_ignores_headings_inside_code_fences(self):
        for fence in ('~~~', '````'):
            with self.subTest(fence=fence):
                example = (
                    f'{fence}text\n## network defaults\nclient = local\n'
                    f'{fence[:-1]}\n## still inside the example\n{fence}'
                )
                notes = (
                    f'{fence}\n## What\'s new in {self.version}\nignored\n{fence}\n\n'
                    f"## What's new in {self.version}\n\n"
                    f'{example}\n\n- Fixture change.\n\n## Known issues\n\nOmitted.\n'
                )
                self.assertEqual(
                    combined_notes.section(notes, self.version),
                    f'{example}\n\n- Fixture change.',
                )

    def test_parent_heading_stops_release_section_without_counting_appendix(self):
        heading = f"## What's new in {self.version}"
        appendix = '# Appendix\n\nUnrelated text.'
        self.assertEqual(combined_notes.section(f'{heading}\n\n{appendix}', self.version), '')
        path = Path(combined_notes.ROOT, self.folder, 'RELEASE_NOTES.md')
        path.write_text(f'{heading}\n\n{appendix}', encoding='utf-8')
        with patch.object(sys, 'argv', ['combined_notes.py', '--check-notes', self.version, self.folder]):
            self.assertEqual(combined_notes.main(), 1)

        body = '- Group\n\n  # Nested example\n\n  ## Nested subsection\n\n- Keep this.\n\n'
        body += '### Fixes\n- More.\n\n' + '~~~markdown\n# Example\n~~~'
        text = f'{heading}\n\n{body}\n\n{appendix}'
        self.assertEqual(combined_notes.section(text, self.version), body)

    def test_parent_heading_ignores_html_comments_and_accepts_bare_crlf_heading(self):
        heading = f"## What's new in {self.version}"
        body = '<!--\n# Parent example\n-->\n\n- Keep this.'
        text = f'{heading}\n\n{body}\n\n# Appendix\n\nOmit.'
        self.assertEqual(combined_notes.section(text, self.version), body)
        indented_comment = '- First bullet.\n\n  <!--\n# Parent example\n-->\n\n- Keep this.'
        text = f'{heading}\n\n{indented_comment}\n\n# Appendix\n\nOmit.'
        self.assertEqual(combined_notes.section(text, self.version), indented_comment)
        list_body = '- Example\n\n  <!-- unfinished'
        text = f'{heading}\n\n{list_body}\n\n## Known issues\n\n- Omit.'
        self.assertEqual(combined_notes.section(text, self.version), list_body)
        previous_list = f'- Example\n\n  <!-- unfinished\n\n{heading}\n\n- Real release.'
        self.assertEqual(combined_notes.section(previous_list, self.version), '- Real release.')
        self.assertEqual(
            combined_notes.section(f'{heading}\r\n\r\n- Keep this.\r\n#\r\nOmit.', self.version),
            '- Keep this.',
        )

    def test_release_plan_requires_the_exact_section(self):
        path = Path(combined_notes.ROOT, self.folder, 'RELEASE_NOTES.md')
        args = ['combined_notes.py', '--check-notes', self.version, self.folder]
        with patch.object(sys, 'argv', args):
            self.assertEqual(combined_notes.main(), 0)
            for text in (
                f"## What's new in {self.version}0\n\n- Later version.\n",
                f"## Known issues\n\nMentioned {self.version} here only.\n",
                f"## What's new in {self.version}\n\n## Known issues\n",
            ):
                with self.subTest(text=text):
                    path.write_text(text, encoding='utf-8')
                    self.assertEqual(combined_notes.main(), 1)

    def test_zip_attribution_requires_exact_client_and_version(self):
        stem = f'{self.folder}-{self.version}'
        expected = [
            f'{stem}.zip', f'{stem}-linux.zip', self.zip_name,
            f'{stem}-macos-arm64.zip', f'{stem}-macos-x86_64.zip',
        ]
        unrelated = [
            f'{stem}.1-windows.zip', f'{stem}0-linux.zip',
            f'{stem}-rc1-windows.zip', f'{self.folder}-extra-{self.version}-windows.zip',
        ]
        for compact in (False, True):
            with (
                self.subTest(compact=compact),
                patch.object(combined_notes, 'LIMIT', 0 if compact else 120000),
            ):
                text = combined_notes.notes(self.version, [self.folder], expected + unrelated)
                if compact:
                    self.assertIn(', 5 zips', text)
                else:
                    for name in expected:
                        self.assertIn(f'`{name}`', text)
                    for name in unrelated:
                        self.assertNotIn(name, text)


    def test_publisher_manifest_selects_exact_regular_files(self):
        script = Path(combined_notes.__file__).resolve()
        with tempfile.TemporaryDirectory() as directory:
            dist = Path(directory) / 'dist'
            dist.mkdir()
            expected = [self.zip_name, f'{self.folder}-{self.version}-macos-arm64.zip']
            for name in expected + [
                f'{self.folder}-{self.version}.1-windows.zip',
                f'other-client-{self.version}-windows.zip',
            ]:
                (dist / name).touch()
            (dist / f'{self.folder}-{self.version}-linux.zip').mkdir()
            command = [sys.executable, '-I', str(script), '--zip-manifest']
            result = subprocess.run(
                command + [self.version, self.folder], cwd=directory,
                text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.splitlines(), [f'dist/{name}' for name in sorted(expected)])
            empty = subprocess.run(
                command + [self.version, 'unshipped'], cwd=directory,
                text=True, capture_output=True, check=False,
            )
            self.assertEqual(empty.returncode, 1)
            self.assertEqual(empty.stdout, '')
