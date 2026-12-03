"""Exercise the combined release hide step with an authored fake gh."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


WORKFLOW = Path(__file__).resolve().parents[2] / '.github/workflows/release-combine.yml'
FAKE_GH = r'''
gh() {
  if [ "$#" != 4 ] || [ "$1" != release ] || [ "$2" != edit ] || [ "$4" != --draft=true ]; then
    echo unexpected fake command >&2
    exit 97
  fi
  printf '%s\n' "$3" >> calls.txt
  case "$FAIL_TAGS" in
    *" $3 "*) return 17 ;;
  esac
}
'''


class ReleaseCombineHideTest(unittest.TestCase):
    def test_each_tag_is_attempted_and_any_failure_blocks(self):
        hide_step = WORKFLOW.read_text(encoding='utf-8').split(
            '      - name: Hide the per-client releases\n', 1
        )[1]
        body = hide_step.split('        run: |\n', 1)[1]
        tags = ['client-one-v0.0.3', 'client-two-v0.0.3']
        for failures in ([], [tags[0]], [tags[-1]], tags):
            with self.subTest(failures=failures), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                (root / 'tags.txt').write_text('\n'.join(tags) + '\n', encoding='utf-8')
                result = subprocess.run(
                    ['bash', '-e', '-s'], input=FAKE_GH + body, cwd=root,
                    env={**os.environ, 'FAIL_TAGS': ' ' + ' '.join(failures) + ' '},
                    text=True, capture_output=True, check=False,
                )
                self.assertEqual(result.returncode, 1 if failures else 0, result.stderr)
                self.assertEqual((root / 'calls.txt').read_text(encoding='utf-8').splitlines(), tags)
                self.assertEqual(result.stdout.splitlines(),
                                 [f'drafted {tag}' for tag in tags if tag not in failures])
                self.assertEqual(result.stderr.splitlines(),
                                 [f'could not draft {tag}' for tag in failures])
