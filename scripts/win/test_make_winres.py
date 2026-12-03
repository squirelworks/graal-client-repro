"""Exercise Windows resource generation without a Pascal compiler."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).with_name('make_winres.py')
APPTYPE = (
    b'{$IFDEF MSWINDOWS}{$IFDEF FPC}{$APPTYPE GUI}'
    b'{$ELSE}{$APPTYPE CONSOLE}{$ENDIF}{$ENDIF}'
)


class MakeWinresTests(unittest.TestCase):
    def test_legacy_source_bytes_survive_check_and_generation(self):
        for newline in (b'\n', b'\r\n'):
            with self.subTest(newline=newline), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                script = root / 'scripts' / 'win' / SCRIPT.name
                script.parent.mkdir(parents=True)
                shutil.copyfile(SCRIPT, script)
                program = root / 'graal-1.0-fixture' / 'src' / 'Fixture.dpr'
                program.parent.mkdir(parents=True)
                original = newline.join((b'program Fixture;', APPTYPE,
                                          b'{ sample legacy bytes: \x81\xe9 }',
                                          b'begin end.', b''))
                program.write_bytes(original)
                resource = program.with_suffix('.rc')
                env = {**os.environ, 'PYTHONUTF8': '1'}

                def run(*args):
                    return subprocess.run(
                        [sys.executable, str(script), *args],
                        env=env, capture_output=True, text=True, check=False,
                    )

                check = run('--check')
                self.assertEqual(check.returncode, 1, check.stderr)
                self.assertIn('Fixture.dpr', check.stdout)
                self.assertEqual(program.read_bytes(), original)
                self.assertFalse(resource.exists())

                result = run()
                self.assertEqual(result.returncode, 0, result.stderr)
                changed = program.read_bytes()
                self.assertIn(b'{$R Fixture.rc}', changed)
                self.assertTrue(changed.endswith(
                    newline.join((b'{ sample legacy bytes: \x81\xe9 }', b'begin end.', b''))))
                if newline == b'\r\n':
                    self.assertNotIn(b'\n', changed.replace(b'\r\n', b''))
                self.assertTrue(resource.is_file())

                check = run('--check')
                self.assertEqual(check.returncode, 0, check.stderr)
                result = run()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(program.read_bytes(), changed)


if __name__ == '__main__':
    unittest.main()
