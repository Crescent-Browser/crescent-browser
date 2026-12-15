#!/usr/bin/env python3
"""Check actual durable output after the disposable catalog/removal CUA run."""
import argparse
import hashlib
import json
import os
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--qa-root', type=Path, required=True)
parser.add_argument('--source-receipt', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
root = args.qa_root.resolve(strict=True)
if root.parent != Path('/private/tmp') or not root.name.startswith('crescent-import'):
    parser.error('Use a disposable /private/tmp/crescent-import* QA root.')
assert not os.path.lexists(root / 'SingletonLock'), 'Quit the QA browser first.'
receipt = json.loads(args.source_receipt.read_text())
source = Path(receipt['source']).resolve(strict=True)
assert source.parent == Path('/private/tmp') and source.name.startswith('crescent-import')
hashes = {str(p.relative_to(source)): hashlib.sha256(p.read_bytes()).hexdigest()
          for p in source.rglob('*') if p.is_file()}
assert hashes == receipt['sha256'], 'Native import changed the source fixture.'
registered = json.loads((root / 'Local State').read_text())['profile']['info_cache']
assert set(registered) == {'Default', 'Profile 1'}, 'Removed Profiles remain registered.'
assert not (root / 'Profile 2').exists() and not (root / 'Profile 3').exists()
prefs = json.loads((root / 'Profile 1/Preferences').read_text())
library = prefs['crescent']['imported_library']
assert len(library['nodes']) == receipt['visibleItemsInitially'] == 603
assert len([n for n in library['nodes'] if n['kind'] == 'tab']) == 601
last = [n for n in library['nodes'] if n.get('url') == 'https://example.com/?crescent=catalog-600']
assert len(last) == 1 and not last[0].get('removed')
secure = json.loads((root / 'Profile 1/Secure Preferences').read_text())
pins = secure.get('pinned_tabs', prefs.get('pinned_tabs', []))
assert len(pins) == 1, 'Catalog pages loaded extra native pins or duplicated the selected tab.'
assert pins[0]['crescent.tab_identity.v1'] == last[0]['id']
jobs = json.loads((root / 'Default/Preferences').read_text())['crescent']['import_jobs']
assert list(jobs.values()) == ['Profile 1'], 'Deleted target has a stale import receipt.'
output = {
    'schemaVersion': 1,
    'scope': 'Actual durable output after native pagination, removal, retry and orderly shutdown.',
    'savedTabs': 601, 'catalogNodes': 603, 'nativePins': 1,
    'openedItemIdentityPreserved': True, 'removedProfilesUnregistered': True,
    'removedDirectoriesAbsent': True, 'removedReceiptRetired': True,
    'sourceHashesUnchanged': True, 'pass': True,
    'limits': 'Does not automate the CUA interactions or certify larger/per-platform performance.'
}
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(json.dumps(output, indent=2) + '\n')
print('NATIVE_IMPORT_CATALOG_PASS: 603 records, one selected native pin, clean removal receipts.')
