#!/usr/bin/env python3
"""Select the narrow Quattro Linux package check only for a verified PR diff."""
import re
import subprocess
import sys


PACKAGE_FILES = {b"scripts/release/pack.sh", b"scripts/release/test-pack.sh"}


def git(*args):
    return subprocess.check_output(
        ["git", *args], stderr=subprocess.DEVNULL, timeout=30,
    )


def package_paths(before, after):
    diff = git(
        "diff", "--name-only", "-z", "--no-renames", "--no-ext-diff",
        "--ignore-submodules=none", before, after, "--",
    )
    return bool(diff) and diff.endswith(b"\0") and set(diff[:-1].split(b"\0")) <= PACKAGE_FILES


def package_only(base, head):
    if not all(re.fullmatch(r"[0-9a-f]{40}", sha) for sha in (base, head)):
        return False
    try:
        if git("rev-parse", "--is-shallow-repository").strip() != b"false":
            return False
        # The Actions checkout must be the merge of the exact event parents.
        parents = git("rev-list", "--parents", "-1", "HEAD").split()[1:]
        if parents != [base.encode("ascii"), head.encode("ascii")]:
            return False
        merge_bases = git("merge-base", "--all", base, head).split()
        if len(merge_bases) != 1:
            return False
        # Check both the complete PR diff and the checkout's actual contents.
        return package_paths(merge_bases[0].decode("ascii"), head) and package_paths(base, "HEAD")
    except (OSError, ValueError, subprocess.SubprocessError):
        return False


if __name__ == "__main__":
    sys.exit(0 if len(sys.argv) == 3 and package_only(*sys.argv[1:]) else 1)
