"""Exercise the asset archive CLI using synthetic level payloads."""

from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile


SCRIPT = Path(__file__).with_name('needed_assets.py')


class NeededAssetsTests(unittest.TestCase):
    def test_archive_bytes_do_not_depend_on_zip_creator_platform(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            levels = root / 'input' / 'fixture' / 'levels'
            levels.mkdir(parents=True)
            content = b'authored deterministic level'
            (levels / 'start.nw').write_bytes(content)
            outputs = []
            for platform in ('win32', 'linux'):
                output = root / f'{platform}.zip'
                with (
                    patch('sys.platform', platform),
                    patch('sys.argv', [str(SCRIPT), str(root / 'input'), str(output)]),
                    redirect_stdout(StringIO()),
                ):
                    runpy.run_path(str(SCRIPT), run_name='__main__')
                outputs.append(output.read_bytes())
                with zipfile.ZipFile(output) as archive:
                    entry, = archive.infolist()
                    self.assertEqual(entry.create_system, 3)
                    self.assertEqual(entry.external_attr >> 16, 0o644)
                    self.assertEqual(archive.read(entry), content)
            self.assertEqual(*outputs)

    def test_fallback_requires_exact_path_case(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'assets'
            newer = source / 'newer' / 'levels'
            older = source / 'older' / 'levels'
            newer.mkdir(parents=True)
            older.mkdir(parents=True)
            (newer / 'Blue.png').write_bytes(b'authored matching bytes')
            original = older / 'blue.png'
            original.write_bytes(b'authored matching bytes')
            output = root / 'assets.zip'
            output.write_bytes(b'previous archive sentinel')
            args = [sys.executable, str(SCRIPT), str(source), str(output),
                    '--fallback', 'newer=older']
            result = subprocess.run(args, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('levels/blue.png', result.stderr)
            self.assertEqual(output.read_bytes(), b'previous archive sentinel')

            intermediate = older / 'renaming.png'
            original.rename(intermediate)
            intermediate.rename(older / 'Blue.png')
            subprocess.run(args, check=True, capture_output=True)
            with zipfile.ZipFile(output) as packed:
                self.assertEqual(packed.namelist(), ['graal-assets/older/levels/Blue.png'])


    def test_music_paths_keep_top_level_midi_directory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assets = root / 'assets'
            version = assets / '2.05r2'
            (version / 'midis').mkdir(parents=True)
            (version / 'midis' / 'fixture.mid').write_bytes(b'authored MIDI placeholder')
            (version / 'midis' / 'readme.txt').write_bytes(b'not a MIDI track')
            archive = root / 'assets.zip'
            subprocess.run([sys.executable, str(SCRIPT), str(assets), str(archive)],
                           check=True, capture_output=True)
            with zipfile.ZipFile(archive) as packed:
                self.assertEqual(packed.namelist(), ['graal-assets/2.05r2/midis/fixture.mid'])
                self.assertEqual(packed.read(packed.namelist()[0]), b'authored MIDI placeholder')


    def test_optional_player_name_font_is_retained(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            version = root / 'assets' / '2.15'
            version.mkdir(parents=True)
            (version / 'TEMPSITC.TTF').write_bytes(b'authored font placeholder')
            (version / 'other.ttf').write_bytes(b'unused placeholder')
            archive = root / 'assets.zip'
            subprocess.run([sys.executable, str(SCRIPT), str(version.parent), str(archive)],
                           check=True, capture_output=True)
            with zipfile.ZipFile(archive) as packed:
                self.assertEqual(packed.namelist(), ['graal-assets/2.15/TEMPSITC.TTF'])
                self.assertEqual(packed.read(packed.namelist()[0]), b'authored font placeholder')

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


    def test_readme_input_must_be_readable_before_replacing_the_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            levels = root / 'assets' / 'fixture' / 'levels'
            levels.mkdir(parents=True)
            (levels / 'start.nw').write_bytes(b'synthetic level')
            archive = root / 'assets.zip'
            archive.write_bytes(b'previous archive')
            readme = root / 'missing-readme.txt'
            command = [sys.executable, str(SCRIPT), str(root / 'assets'), str(archive),
                       '--readme', str(readme)]
            result = subprocess.run(command, capture_output=True, text=True, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(archive.read_bytes(), b'previous archive')
            self.assertIn('--readme', result.stderr)

            for content in (b'synthetic README', b''):
                with self.subTest(content=content):
                    readme.write_bytes(content)
                    subprocess.run(command, capture_output=True, text=True, check=True)
                    with zipfile.ZipFile(archive) as result:
                        self.assertEqual(result.read('graal-assets/README.txt'), content)
                        self.assertEqual(result.read('graal-assets/fixture/levels/start.nw'),
                                         b'synthetic level')

    def test_failed_cut_list_leaves_existing_zip_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            levels = root / 'input' / 'fixture' / 'levels'
            levels.mkdir(parents=True)
            (levels / 'start.nw').write_bytes(b'authored new asset')
            (levels.parent / 'unused.txt').write_bytes(b'authored cut note')
            archive = root / 'assets.zip'
            with zipfile.ZipFile(archive, 'w') as old:
                old.writestr('previous.txt', 'previous archive')
            original = archive.read_bytes()
            command = [sys.executable, str(SCRIPT), str(root / 'input'), str(archive), '--list']

            for bad in (root / 'absent' / 'cut.txt', root):
                with self.subTest(path=bad):
                    result = subprocess.run(command + [str(bad)], capture_output=True,
                                            text=True, check=False)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('--list', result.stderr)
                    self.assertEqual(archive.read_bytes(), original)
                    self.assertEqual(list(root.glob('.needed-assets-*')), [])

            cut = root / 'cut.txt'
            subprocess.run(command + [str(cut)], capture_output=True, check=True)
            self.assertIn('fixture/unused.txt', cut.read_text(encoding='utf-8'))
            with zipfile.ZipFile(archive) as packed:
                self.assertEqual(packed.read('graal-assets/fixture/levels/start.nw'),
                                 b'authored new asset')
            self.assertEqual(list(root.glob('.needed-assets-*')), [])

    def test_failed_zip_promotion_preserves_existing_zip_and_cleans_staging(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assets = root / 'input'
            levels = assets / 'fixture' / 'levels'
            levels.mkdir(parents=True)
            (levels / 'start.nw').write_bytes(b'authored new asset')
            (levels.parent / 'unused.txt').write_bytes(b'authored cut note')
            archive = root / 'assets.zip'
            with zipfile.ZipFile(archive, 'w') as old:
                old.writestr('previous.txt', 'previous archive')
            original = archive.read_bytes()
            cut_list = root / 'cut.txt'
            cut_list.write_text('previous list', encoding='utf-8')
            args = [str(SCRIPT), str(assets), str(archive), '--list', str(cut_list)]

            def fail_promotion(source, destination):
                self.assertEqual(Path(destination), archive.resolve())
                with zipfile.ZipFile(source) as staged:
                    self.assertEqual(staged.read('graal-assets/fixture/levels/start.nw'),
                                     b'authored new asset')
                raise OSError('injected ZIP promotion failure')

            with patch.object(sys, 'argv', args), patch('os.replace', side_effect=fail_promotion):
                with self.assertRaisesRegex(OSError, 'injected ZIP promotion failure'):
                    runpy.run_path(str(SCRIPT), run_name='__main__')

            self.assertEqual(archive.read_bytes(), original)
            self.assertEqual(list(root.glob('.needed-assets-*')), [])
            self.assertEqual(cut_list.read_text(encoding='utf-8'),
                             f"{len(b'authored cut note'):9d} fixture/unused.txt\n")

    def test_cut_list_must_not_replace_the_zip(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            levels = root / 'input' / 'fixture' / 'levels'
            levels.mkdir(parents=True)
            (levels / 'start.nw').write_bytes(b'authored level')
            (levels.parent / 'unused.txt').write_bytes(b'authored cut note')
            archive = root / 'assets.zip'
            with zipfile.ZipFile(archive, 'w') as previous:
                previous.writestr('previous.txt', 'previous archive')
            original = archive.read_bytes()
            command = [sys.executable, str(SCRIPT.resolve()), 'input', str(archive), '--list']

            for alias in (str(archive), './assets.zip'):
                with self.subTest(alias=alias):
                    result = subprocess.run(command + [alias], cwd=root,
                                            capture_output=True, text=True, check=False)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('--list must write to a different path', result.stderr)
                    self.assertEqual(archive.read_bytes(), original)

            subprocess.run(command[:-1], cwd=root, capture_output=True, check=True)
            with zipfile.ZipFile(archive) as packed:
                self.assertEqual(packed.read('graal-assets/fixture/levels/start.nw'),
                                 b'authored level')

            subprocess.run(command + ['cut.txt'], cwd=root, capture_output=True, check=True)
            with zipfile.ZipFile(archive) as packed:
                self.assertEqual(packed.read('graal-assets/fixture/levels/start.nw'),
                                 b'authored level')
            self.assertIn('fixture/unused.txt', (root / 'cut.txt').read_text(encoding='utf-8'))

    def test_map_grids_with_near_and_late_level_names(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assets = root / 'input'
            version = assets / '2.05r2'
            version.mkdir(parents=True)
            (version / 'fixturegrid.txt').write_bytes(b'\r\n  "DAY.NW","NIGHT.GRAAL"\r\n')
            (version / 'fixturegrid2.png').write_bytes(b'authored image placeholder')
            (version / 'sparsegrid.txt').write_bytes(b'"",' * 80 + b'"START.NW"\r\n')
            (version / 'sparsegrid2.png').write_bytes(b'authored sparse image placeholder')
            (version / 'mixedgrid.txt').write_bytes(b'"A.NW",B.NW\r\nC.GRAAL,D.NW\r\n')
            (version / 'mixedgrid2.png').write_bytes(b'authored mixed image placeholder')
            (version / 'unrelated.txt').write_bytes(b'plain notes mentioning "START.NW"')
            (version / 'quotednotes.txt').write_bytes(
                b'"Heading"\r\n' + b'unrelated prose ' * 20 + b'references "START.NW"\r\n'
            )
            (version / 'quotednotes2.png').write_bytes(b'excluded image placeholder')
            output = root / 'output.zip'
            subprocess.run(
                [sys.executable, str(Path(__file__).with_name('needed_assets.py')),
                 str(assets), str(output)],
                check=True,
                capture_output=True,
            )
            with zipfile.ZipFile(output) as archive:
                self.assertEqual(
                    sorted(archive.namelist()),
                    [
                        'graal-assets/2.05r2/fixturegrid.txt',
                        'graal-assets/2.05r2/fixturegrid2.png',
                        'graal-assets/2.05r2/mixedgrid.txt',
                        'graal-assets/2.05r2/mixedgrid2.png',
                        'graal-assets/2.05r2/sparsegrid.txt',
                        'graal-assets/2.05r2/sparsegrid2.png',
                    ],
                )


if __name__ == '__main__':
    unittest.main()
