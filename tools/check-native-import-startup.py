#!/usr/bin/env python3
"""Verify native startup output from a disposable Arc-import QA Profile.

Run after the QA browser has quit normally. This checks the actual persisted
pin list against the imported split graph, so a visually correct split cannot
hide extra native tabs with newly generated identities.
"""
import argparse
import json
from pathlib import Path
import uuid

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--qa-root', type=Path, required=True)
parser.add_argument('--profile', required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
root = args.qa_root.resolve(strict=True)
if root.parent != Path('/private/tmp') or not root.name.startswith('crescent-import'):
    parser.error('Use a named disposable Crescent import QA root under /private/tmp.')
if Path(args.profile).name != args.profile or args.profile in {'.', '..'}:
    parser.error('The Profile must be a directory basename.')
profile = root / args.profile
if profile.is_symlink() or profile.resolve().parent != root:
    parser.error('Linked or out-of-root Profiles are not supported.')
prefs = json.loads((profile / 'Preferences').read_text())
library = prefs['crescent']['imported_library']
assert library['source_browser'] == 'Arc', 'This check expects the Arc fixture.'
nodes = library['nodes']
splits = [n for n in nodes if n['kind'] == 'split' and not n.get('removed')]
assert len(splits) == 1, 'Expected one saved split in this QA fixture.'
children = [n for n in nodes if n['parent_id'] == splits[0]['id'] and not n.get('removed')]
assert len(children) == 2 and all(n['kind'] == 'tab' for n in children)
expected = {n['id'] for n in children}
protected = profile / 'Secure Preferences'
protected_prefs = json.loads(protected.read_text()) if protected.exists() else {}
# Chromium can route tracked startup prefs to its protected preference store.
pins = protected_prefs.get('pinned_tabs', prefs.get('pinned_tabs', []))
actual = [p.get('crescent.tab_identity.v1') for p in pins]
assert len(actual) == 2, 'Native startup pin count changed or duplicated.'
assert all(isinstance(value, str) and str(uuid.UUID(value)) == value for value in actual)
assert len(set(actual)) == len(actual), 'Two native pins share one logical identity.'
assert set(actual) == expected, 'Native startup regenerated or lost an imported identity.'
assert not (root / 'SingletonLock').is_symlink(), 'Quit the QA browser before checking durable output.'
receipt = {
    'schemaVersion': 1,
    'scope': 'Actual native output from a disposable QA Profile after orderly shutdown.',
    'savedSplitChildren': len(children),
    'nativePinnedTabs': len(actual),
    'identitiesMatchSavedGraph': True,
    'pass': True,
}
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(json.dumps(receipt, indent=2) + '\n')
print('NATIVE_IMPORT_STARTUP_PASS: two pins, original identities, no duplicates.')
