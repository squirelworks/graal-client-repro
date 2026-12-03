"""Select Pascal CI folders, retaining full coverage for shared code by default.
"""
from pathlib import Path
import sys


# cpp-hosts runs the shared link suite on Linux and Windows. Changes to the
# link sources also trigger the Frankenstein 6.037 integration workflow.
CPP_LINK_ONLY = frozenset({
    'common/cpp/graal3dengine/src/link.cpp',
    'common/cpp/graal3dengine/src/link.hpp',
    'common/cpp/graal3dengine/tests/link_test.cpp',
})


# These files only compose release notes, combine existing ZIPs or update
# the published index. CI exercises them separately from Pascal builds.
RELEASE_ONLY = frozenset({
    '.github/workflows/release-combine.yml',
    'scripts/release/combined_notes.py',
    'scripts/release/releases_md.py',
    'scripts/release/test_combined_notes.py',
    'scripts/release/test_releases_md.py',
})


# The always-on release-tools job runs the synthetic asset archive regression
# directly. Keep ordinary coverage for any mixed or unfamiliar change.
ASSET_FIXTURE_ONLY = frozenset({
    'scripts/assets/needed_assets.py',
    'scripts/assets/test_needed_assets.py',
})


def select_builds(paths, available):
    paths = [path.rstrip('\r\n') for path in paths]
    if paths and ASSET_FIXTURE_ONLY.issuperset(paths):
        return []
    available = sorted(set(available))
    selected = set()
    for path in paths:
        path = path.strip()
        if not path or path.endswith('.md') or path in CPP_LINK_ONLY or path in RELEASE_ONLY:
            continue
        if path.startswith(('common/', 'scripts/', '.github/workflows/')):
            return available
        folder = path.split('/', 1)[0]
        if folder in available:
            selected.add(folder)
    return sorted(selected)


if __name__ == '__main__':
    repo = Path(__file__).resolve().parents[2]
    available = [p.name for p in repo.glob('graal-*')
                 if (p / 'src').is_dir() and not p.name.startswith('graal-3d-')]
    print(' '.join(select_builds(sys.stdin, available)))
