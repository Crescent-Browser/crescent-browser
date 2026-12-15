#!/usr/bin/env python3
"""Keep the timestamps of Chromium files that the patch stack rewrites with the same contents.

A build that undoes the whole patch stack and applies it again (the Mac mini's build queue does this for every
commit, since the patches may have changed) rewrites every patched file. The contents usually come back the same,
but the timestamps are new, so ninja rebuilds everything that includes them: thousands of objects, most of an
hour, for a change to a few Crescent files.

  keep-patched-mtimes.py save      before the stack is undone: note each patched file's contents hash and time
  keep-patched-mtimes.py restore   after the stack is applied again: a file whose contents are as noted gets its
                                   old time back; a file whose contents changed keeps its new time (it is rebuilt)

Only timestamps are changed, never contents. A file that is missing, or new to the stack, is left alone.
`--root DIR` names the Crescent checkout (default: the one holding this script), so a build queue can run its own
copy of this script against a checkout whose commit does not have it.
"""
import hashlib
import json
import os
from pathlib import Path
import sys

args = sys.argv[1:]
root = Path(__file__).resolve().parents[1]
if len(args) == 3 and args[1] == '--root':
    root = Path(args[2]).resolve()
    args = args[:1]
source = root / '.cache/chromium/src'
state = root / '.cache/patched-mtimes.json'


def patched_paths():
    """Every file a patch in chromium/patches names, as a path under the Chromium source."""
    paths = set()
    for patch in sorted((root / 'chromium/patches').glob('*.patch')):
        for line in patch.read_text(errors='replace').splitlines():
            if line.startswith(('--- a/', '+++ b/')):
                paths.add(line[6:].split('\t')[0].strip())
    return sorted(paths)


def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def save():
    noted = {}
    for rel in patched_paths():
        path = source / rel
        if path.is_file():
            st = path.stat()
            noted[rel] = {'sha256': digest(path), 'atime_ns': st.st_atime_ns, 'mtime_ns': st.st_mtime_ns}
    state.parent.mkdir(parents=True, exist_ok=True)
    state.write_text(json.dumps(noted))
    print(f'noted {len(noted)} patched files')


def restore():
    if not state.is_file():
        print('nothing noted: no timestamps restored')
        return
    noted = json.loads(state.read_text())
    kept = changed = 0
    for rel, info in noted.items():
        path = source / rel
        if not path.is_file():
            continue
        if digest(path) == info['sha256']:
            if path.stat().st_mtime_ns != info['mtime_ns']:
                os.utime(path, ns=(info['atime_ns'], info['mtime_ns']))
            kept += 1
        else:
            changed += 1
    state.unlink()
    print(f'patched files: {kept} unchanged (old times kept), {changed} changed (rebuilt)')


if __name__ == '__main__':
    if len(args) != 1 or args[0] not in ('save', 'restore'):
        sys.exit(__doc__)
    save() if args[0] == 'save' else restore()
