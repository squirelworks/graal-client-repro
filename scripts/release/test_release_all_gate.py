from pathlib import Path
import ast
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
JOBS = ('javagraal', 'zelda-online1', 'zelda-online2', 'graalgb')

def condition(workflow):
    job = workflow.split('\n  release:\n', 1)[1]
    lines = job.split('    if: >-\n', 1)[1].splitlines()
    expression = ' '.join(line.strip() for line in lines[:next(
        i for i,line in enumerate(lines) if not line.startswith('      ')
    )])
    expression = expression.replace('always()', 'True').replace('&&', ' and ').replace('||', ' or ')
    expression = re.sub(r"(inputs|needs)((?:\.[\w-]+)+)",
                        lambda m: m[1] + ''.join(f'[{x!r}]' for x in m[2].split('.')[1:]), expression)
    parsed = ast.parse(expression, mode='eval')
    allowed = (ast.Expression, ast.BoolOp, ast.Compare, ast.And, ast.Or, ast.Eq,
               ast.NotEq, ast.Subscript, ast.Name, ast.Load, ast.Constant)
    if not all(isinstance(node, allowed) for node in ast.walk(parsed)):
        raise ValueError("unsupported expression in the release gate")
    return compile(parsed, '<extracted release-if>', 'eval')

def run(expression, *, selected='', build='skipped', stress='skipped', side_results=None,
        plan='success', dry='no', gate='off'):
    needs = {'plan': {'result': plan, 'outputs': {'delphi': selected}},
             'build': {'result': build}, 'stress': {'result': stress}}
    names = side_results or {}
    needs.update({job: {'result': names.get(job, 'skipped')} for job in JOBS})
    return eval(expression, {'__builtins__': {}},
                {'inputs': {'dry_run': dry, 'stress_gate': gate}, 'needs': needs})

class GateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.after = condition((ROOT / '.github/workflows/release-all.yml').read_text(encoding='utf-8'))

    def test_each_side_only_success_and_combined_side(self):
        for side in JOBS:
            for gate in ('off', 'block', 'report'):
                with self.subTest(side=side, gate=gate):
                    self.assertTrue(run(self.after, side_results={side: 'success'}, gate=gate))
        self.assertTrue(run(self.after, side_results={side: 'success' for side in JOBS}))

    def test_no_artifact_invalid_plan_or_dry_run(self):
        self.assertFalse(run(self.after))
        self.assertFalse(run(self.after, side_results={'graalgb': 'success'}, plan='failure'))
        self.assertFalse(run(self.after, side_results={'graalgb': 'success'}, dry='yes'))

    def test_required_delphi_build_cannot_be_waived(self):
        for bad in ('skipped', 'failure', 'cancelled'):
            self.assertFalse(run(self.after, selected='graal-a', build=bad,
                                 side_results={'graalgb': 'success'}))
        self.assertTrue(run(self.after, selected='graal-a', build='success'))
        self.assertTrue(run(self.after, selected='graal-a', build='success',
                            side_results={'graalgb': 'success'}))

    def test_stress_and_side_failures_follow_existing_gate(self):
        self.assertFalse(run(self.after, side_results={'graalgb': 'success'}, stress='cancelled'))
        self.assertFalse(run(self.after, selected='graal-a', build='success',
                             stress='failure', gate='block'))
        self.assertTrue(run(self.after, selected='graal-a', build='success',
                            stress='failure', gate='report'))
        for bad in ('failure','cancelled'):
            self.assertFalse(run(self.after, side_results={'graalgb':'success','javagraal':bad}))

if __name__ == '__main__':
    unittest.main()

