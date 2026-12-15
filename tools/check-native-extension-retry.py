#!/usr/bin/env python3
"""Verify a recovered import receipt against the real installed QA package."""
import argparse
import hashlib
import json
import os
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--qa-root', type=Path, required=True)
parser.add_argument('--profile', required=True)
parser.add_argument('--before', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
root = args.qa_root.resolve(strict=True)
if root.parent != Path('/private/tmp') or not root.name.startswith('crescent-import'):
    parser.error('Use a disposable /private/tmp/crescent-import* QA root.')
if Path(args.profile).name != args.profile or args.profile in {'.', '..'}:
    parser.error('The Profile must be a directory basename.')
profile = root / args.profile
assert not profile.is_symlink() and profile.resolve().parent == root
assert not os.path.lexists(root / 'SingletonLock'), 'Quit the QA browser first.'
before = json.loads(args.before.read_text())
extension_id = before['id']
assert len(extension_id) == 32 and set(extension_id) <= set('abcdefghijklmnop')
prefs = json.loads((profile / 'Preferences').read_text())
records = prefs['crescent']['imported_library']['extensions']
matches = [e for e in records if e['id'] == extension_id]
assert len(matches) == 1 and matches[0]['status'] == 'already_present'
assert matches[0]['disabled'] is True
native = json.loads((profile / 'Secure Preferences').read_text())['extensions']['settings'][extension_id]
assert native['disable_reasons'] == before['disableReasons'] == [1]
package = profile / 'Extensions' / extension_id
after_hashes = {str(p.relative_to(package)): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in package.rglob('*') if p.is_file()}
assert after_hashes == before['packageHashes'], 'Restoration retry changed the package.'
output = {'schemaVersion': 1, 'pass': True, 'importStatus': 'already_present',
          'sourceDisabledRetained': True, 'nativeDisableReasons': [1],
          'packageFilesUnchanged': True, 'packageFileCount': len(after_hashes),
          'scope': 'Actual native output after receipt-only interruption fixture, retry and orderly quit.',
          'limits': 'Does not inject every installer/process crash or instrument extension events.'}
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(json.dumps(output, indent=2) + '\n')
print('NATIVE_EXTENSION_RETRY_PASS: receipt reconciled; disabled state and package preserved.')
