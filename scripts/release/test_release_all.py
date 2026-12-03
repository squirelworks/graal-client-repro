"""Offline operator-mode tests for the combined release update."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


WORKFLOW = Path(__file__).resolve().parents[2] / '.github/workflows/release-all.yml'
SETUP = r'''
VERSION=v0.0.5
TITLE="Graal clients $VERSION"
archives=("dist/client-$VERSION-windows.zip")
GITHUB_SHA=fixture-sha
printf '%s' "$FAKE_DRAFT" > "$STATE"

gh() {
  printf '%s\0' "$#" "$@" >> "$TRACE"
  [ "$1" = release ] || return 96
  case "$2" in
    view) [ "$FAKE_EXISTS" = yes ] ;;
    upload) return "$FAKE_UPLOAD_CODE" ;;
    edit)
      for arg in "$@"; do
        if [ "$arg" = --draft=false ]; then printf no > "$STATE"; fi
      done
      ;;
    create)
      printf no > "$STATE"
      for arg in "$@"; do
        if [ "$arg" = --draft ]; then printf yes > "$STATE"; fi
      done
      ;;
    *) return 97 ;;
  esac
}
'''


def publish_block():
    lines = WORKFLOW.read_text(encoding='utf-8').splitlines()
    start = lines.index('          if gh release view "$VERSION" > /dev/null 2>&1; then')
    stop = lines.index('          fi', start + 1)
    return '\n'.join(line[10:] for line in lines[start:stop + 1]) + '\n'


class ReleaseAllTest(unittest.TestCase):
    def run_release(self, *, exists, draft, publish, upload_code=0):
        with tempfile.TemporaryDirectory() as directory:
            trace = Path(directory, 'calls')
            state = Path(directory, 'state')
            result = subprocess.run(
                ['bash', '-e', '-s'], input=SETUP + publish_block(),
                text=True, capture_output=True, cwd=directory,
                env={**os.environ, 'FAKE_EXISTS': exists, 'FAKE_DRAFT': draft,
                     'FAKE_UPLOAD_CODE': str(upload_code), 'PUBLISH': publish,
                     'TRACE': str(trace), 'STATE': str(state)},
            )
            self.assertTrue(trace.is_file(), result.stderr or f'Bash exited before recording calls: {result.returncode}')
            tokens = iter(trace.read_text(encoding='utf-8').split('\0')[:-1])
            calls = [[next(tokens) for _ in range(int(size))] for size in tokens]
            return result, state.read_text(encoding='utf-8'), calls

    def test_existing_release_publish_modes(self):
        for draft in ('yes', 'no'):
            for publish in ('yes', 'no'):
                with self.subTest(draft=draft, publish=publish):
                    result, state, calls = self.run_release(exists='yes', draft=draft, publish=publish)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(state, 'no' if publish == 'yes' else draft)
                    edit = ['release', 'edit', 'v0.0.5', '--title', 'Graal clients v0.0.5',
                            '--notes-file', 'notes.md']
                    if publish == 'yes':
                        edit.append('--draft=false')
                    self.assertEqual(calls, [
                        ['release', 'view', 'v0.0.5'],
                        ['release', 'upload', 'v0.0.5', 'dist/client-v0.0.5-windows.zip', '--clobber'],
                        edit,
                    ])

    def test_new_release_publish_modes(self):
        for publish in ('yes', 'no'):
            with self.subTest(publish=publish):
                result, state, calls = self.run_release(exists='no', draft='no', publish=publish)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(state, 'no' if publish == 'yes' else 'yes')
                self.assertEqual([call[:2] for call in calls], [['release', 'view'], ['release', 'create']])
                self.assertEqual('--draft' in calls[-1], publish == 'no')

    def test_failed_upload_leaves_existing_draft_unpublished(self):
        result, state, calls = self.run_release(exists='yes', draft='yes', publish='yes', upload_code=17)
        self.assertEqual(result.returncode, 17, result.stderr)
        self.assertEqual(state, 'yes')
        self.assertEqual([call[:2] for call in calls], [['release', 'view'], ['release', 'upload']])
