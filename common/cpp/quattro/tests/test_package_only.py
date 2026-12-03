from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SELECTOR = Path(__file__).with_name('package_only.py')
PACK = 'scripts/release/pack.sh'
TEST = 'scripts/release/test-pack.sh'
SOURCE = 'common/cpp/quattro/world/player.cpp'

class GitDiffTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.git('init', '-q', '-b', 'main')
        self.git('config', 'user.name', 'Fixture')
        self.git('config', 'user.email', 'fixture@example.invalid')
        for name in (PACK, TEST, SOURCE):
            self.put(name, 'initial ' + name)
        self.ancestor = self.commit('initial')

    def git(self, *args, data=None):
        return subprocess.check_output(['git', *args], cwd=self.root, input=data, text=True,
                                       stderr=subprocess.PIPE).strip()

    def put(self, name, content):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding='utf-8')

    def commit(self, message):
        self.git('add', '-A')
        self.git('commit', '-qm', message, '--allow-empty')
        return self.git('rev-parse', 'HEAD')

    def create_pr(self, changes, rename=False, merge_extra=False):
        self.git('checkout', '-qb', 'topic')
        if rename:
            self.git('mv', SOURCE, PACK)
        for i, name in enumerate(changes):
            self.put(name, f'topic {i}')
        head = self.commit('topic')
        self.git('checkout', '-q', 'main')
        self.put('base-only.txt', 'base change')
        base = self.commit('base')
        self.git('merge', '--no-ff', '--no-commit', head)
        if merge_extra == 'drop':
            self.put(PACK, 'initial ' + PACK)
        elif merge_extra:
            self.put(SOURCE, 'unexpected merge tree change')
        self.commit('merge')
        return base, head

    def status(self, *args):
        return subprocess.run([sys.executable, '-I', str(SELECTOR), *args], cwd=self.root,
                              check=False, capture_output=True).returncode

    def test_both_allowed_paths_and_divergent_base(self):
        base, head = self.create_pr([PACK, TEST])
        self.assertEqual(self.status(base, head), 0)

    def test_only_pack(self):
        self.assertEqual(self.status(*self.create_pr([PACK])), 0)

    def test_only_fixture(self):
        self.assertEqual(self.status(*self.create_pr([TEST])), 0)

    def test_mixed_source_paths(self):
        self.assertEqual(self.status(*self.create_pr([PACK, SOURCE])), 1)

    def test_unallowlisted_rename(self):
        self.git('rm', PACK)
        self.ancestor = self.commit('allowed path not created yet')
        base, head = self.create_pr([TEST], rename=True)
        self.assertEqual(set(self.git('diff', '--name-only', '-M', self.ancestor, head).splitlines()),
                         {PACK, TEST})
        self.assertEqual(self.status(base, head), 1)

    def test_multiple_merge_bases(self):
        tree = self.git('write-tree')
        a = self.git('commit-tree', tree, '-p', self.ancestor, '-m', 'a')
        b = self.git('commit-tree', tree, '-p', self.ancestor, '-m', 'b')
        base = self.git('commit-tree', tree, '-p', a, '-p', b, '-m', 'base')
        head = self.git('commit-tree', tree, '-p', b, '-p', a, '-m', 'head')
        merge = self.git('commit-tree', tree, '-p', base, '-p', head, '-m', 'synthetic merge')
        self.git('update-ref', 'HEAD', merge)
        self.assertEqual(set(self.git('merge-base', '--all', base, head).splitlines()), {a, b})
        self.assertEqual(self.status(base, head), 1)

    def test_base_selector_ignores_checkout_override(self):
        selector = 'common/cpp/quattro/tests/package_only.py'
        self.put(selector, SELECTOR.read_text(encoding='utf-8'))
        self.ancestor = self.commit('add trusted selector')
        self.git('checkout', '-qb', 'topic')
        self.put(selector, 'raise SystemExit(0)')
        self.put(PACK, 'topic package')
        head = self.commit('change classifier and pack')
        self.git('checkout', '-q', 'main')
        base = self.git('rev-parse', 'HEAD')
        self.git('merge', '--no-ff', '--no-commit', head)
        self.commit('merge')
        staged = self.root / 'trusted.py'
        staged.write_text(self.git('show', f'{base}:{selector}'), encoding='utf-8')
        for script, expected in ((staged, 1), (self.root / selector, 0)):
            check = subprocess.run([sys.executable, '-I', str(script), base, head], cwd=self.root,
                                   check=False, capture_output=True)
            self.assertEqual(check.returncode, expected)

    def test_initial_rollout_has_no_base_selector(self):
        base, _ = self.create_pr([PACK])
        result = subprocess.run(['git', 'show', f'{base}:common/cpp/quattro/tests/package_only.py'],
                                cwd=self.root, capture_output=True, check=False)
        self.assertNotEqual(result.returncode, 0)

    def test_no_merge_base(self):
        tree = self.git('write-tree')
        head = self.git('commit-tree', tree, '-m', 'unrelated head')
        merge = self.git('commit-tree', tree, '-p', self.ancestor, '-p', head, '-m', 'synthetic merge')
        self.git('update-ref', 'HEAD', merge)
        self.assertEqual(self.status(self.ancestor, head), 1)

    def test_empty_actual_merge_diff(self):
        self.assertEqual(self.status(*self.create_pr([PACK], merge_extra='drop')), 1)

    def test_unexpected_merge_paths(self):
        self.assertEqual(self.status(*self.create_pr([PACK], merge_extra=True)), 1)

    def test_empty_pr(self):
        self.assertEqual(self.status(*self.create_pr([])), 1)

    def test_shallow_checkout(self):
        base, head = self.create_pr([PACK])
        expected = self.git('rev-parse', 'HEAD')
        (self.root / '.git' / 'shallow').write_text(expected + '\n', encoding='ascii')
        self.assertEqual(self.status(base, head), 1)

    def test_missing_and_wrong_ids(self):
        base, head = self.create_pr([PACK])
        for supplied in ((base, '0' * 40), (head, base), (base, 'HEAD'), (base,)):
            with self.subTest(supplied=supplied):
                self.assertEqual(self.status(*supplied), 1)

if __name__ == '__main__':
    unittest.main()
