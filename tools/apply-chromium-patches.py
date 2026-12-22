#!/usr/bin/env python3
"""Apply Crescent's reviewed patches to the pinned, project-local Chromium tree."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import patch_stream

root = Path(__file__).resolve().parents[1]
source = root / '.cache/chromium/src'
if os.name == 'nt':
    source = source.resolve()  # through the .cache junction: the short path keeps file names under Windows' limit
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--check', action='store_true', help='Verify applicability without editing source')
parser.add_argument('--reverse', action='store_true', help='Undo the whole stack, last patch to first, as one unit (with --check: only verify that it can be undone)')
args = parser.parse_args()
pin = json.loads((root / 'tools/chromium-target.json').read_text(encoding='utf-8'))
revision = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if revision != pin['revision']:
    sys.exit('Source revision differs from the verified pin.')

patches = sorted((root / 'chromium/patches').glob('*.patch'))
if args.reverse:
    ok, message = patch_stream.check(source, patches, reverse=True)
    if not ok:
        sys.exit('The stack cannot be undone from this tree (it is not exactly the pinned revision plus the whole stack): ' + message)
    if args.check:
        print(f'Verified: all {len(patches)} patches can be undone.')
        sys.exit(0)
    ok, message = patch_stream.unapply(source, patches)
    if not ok:
        sys.exit(message)
    print(f'Undone: {len(patches)} patches. The tree is the pinned upstream revision again (the staged crescent/ overlay is separate: tools/stage-chromium.py --remove).')
    sys.exit(0)
# The patches are one stack (a file two of them edit is stacked), checked and
# applied as one stream: the tree must hold the first `done` of them, and the
# rest must apply on top, or nothing is touched.
done = patch_stream.applied_prefix(source, patches)
if done is None:
    sys.exit('Refusing a conflicting or partly applied patch set; no prefix of the patches is applied with the rest applying on top.')
for patch in patches[:done]:
    print(f'Already applied: {patch.name}')
pending = patches[done:]
if pending:
    if not args.check:
        ok, message = patch_stream.apply(source, pending)
        if not ok:
            sys.exit(message)
    print(('Verified: ' if args.check else 'Applied: ') + ', '.join(p.name for p in pending))
else:
    print('All Crescent patches are already applied.')
