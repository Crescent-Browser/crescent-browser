#!/usr/bin/env python3
"""Checks that a change to a pinned-key file only adds keys and retires them: a key list only grows.

  key_history.py --base REV [--root DIR]

For each pinned-key file (the app-update keys, release/update-signing-keys.json, and the filter-list keys,
release/filter-list-signing-keys.json) it compares the file in the work tree with the file at REV (the version the change is made
to: the base of a pull request) and refuses a change that removes a key, gives a key id other key material, or marks a retired key
active again (update_manifest.check_key_change): a retired key is retired for good, because every Mac that pins it would trust it
to sign again. A file that did not exist at REV is new and only has to be valid; a file that existed and is gone is refused.
Exit status 0: nothing was refused; 1: something was, or REV cannot be read. It reads the repository and nothing else.
"""
import argparse
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import filter_list_manifest  # noqa: E402
import update_manifest as um  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
# Each file, with the loader that holds the current version to its own rules (the filter-list file to the device's limit too).
KEY_FILES = {'release/update-signing-keys.json': um.load_keys,
             'release/filter-list-signing-keys.json': filter_list_manifest.load_keys}


def git(root, *args):
    try:
        return subprocess.run(['git', '-C', str(root), *args], capture_output=True)
    except OSError as error:  # git cannot be run: that is a failure, never an answer
        return subprocess.CompletedProcess(args, 127, b'', str(error).encode())


def exists_at(root, base, name):
    """Whether `name` is in the tree of `base`. The answer is "no" only when git LISTS the tree and the path is not in it; any
    failure of git (an object it cannot read, a repository it cannot open) is an error, so that a failure is never taken for an
    absent file and a file that fails to read never skips its comparison."""
    listed = git(root, 'ls-tree', '-z', '--name-only', base, '--', name)
    if listed.returncode != 0:
        raise ValueError(f'git could not look for {name} in {base} ({listed.stderr.decode(errors="replace").strip()[:200]}).')
    names = [item for item in listed.stdout.split(b'\0') if item]
    if names == [name.encode()]:
        return True
    if not names:
        return False
    raise ValueError(f'git answered {len(names)} entries for {name} in {base}, not one file or none.')


def problems(root, base):
    """What is wrong with the key files of `root` against their version at `base`, one sentence each. Anything git cannot answer is
    a problem (this fails closed)."""
    found = []
    if git(root, 'rev-parse', '--verify', '--quiet', base + '^{commit}').returncode != 0:
        return [f'{base} is not a commit of this repository, so the key files cannot be compared with it.']
    for name, loader in KEY_FILES.items():
        path = Path(root) / name
        try:
            existed = exists_at(root, base, name)
            if not path.is_file():
                if existed:
                    found.append(f'{name} existed at {base} and is gone: a key list is never deleted.')
                continue
            current = loader(path)
            if existed:
                shown = git(root, 'show', f'{base}:{name}')
                if shown.returncode != 0:
                    raise ValueError(f'{name} at {base} could not be read ({shown.stderr.decode(errors="replace").strip()[:200]}).')
                um.check_key_change(um.load_keys(shown.stdout), current)
        except (ValueError, OSError) as error:
            found.append(f'{name}: {error}')
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--base', required=True, help='the revision the change is made to (a pull request\'s base)')
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args(argv)
    found = problems(args.root, args.base)
    for line in found:
        print(f'key-history: {line}', file=sys.stderr)
    if not found:
        print(f'key-history: the key files only add or retire keys since {args.base}')
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
