#!/usr/bin/env python3
"""Create a disposable Arc-shaped catalog source for native pagination QA."""
import argparse
import hashlib
import json
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
args = parser.parse_args()
output = args.output.expanduser().resolve()
if output.parent != Path('/private/tmp') or not output.name.startswith('crescent-import'):
    parser.error('Use a new /private/tmp/crescent-import* source directory.')
if output.exists():
    parser.error('The source directory must not exist.')

profiles = {'Default': {'name': 'Catalog 600'}, 'Profile 1': {'name': 'Catalog Empty'}}
items = []


def add(key, children, title, data):
    items.extend([key, {'id': key, 'childrenIds': children, 'title': title, 'data': data}])


keys = [f'catalog-{i:03d}' for i in range(1, 601)]
add('pins', ['folder', *keys], '', {'itemContainer': {}})
add('today', [], '', {'itemContainer': {}})
add('folder', ['nested-folder'], 'Catalog folder', {'list': {}})
add('nested-folder', ['nested-tab'], 'Nested samples', {'list': {}})
add('nested-tab', [], '', {'tab': {'savedTitle': 'Nested sample', 'savedURL': 'https://example.com/?crescent=nested'}})
for index, key in enumerate(keys, 1):
    add(key, [], '', {'tab': {'savedTitle': f'Catalog page {index:03d}',
                             'savedURL': f'https://example.com/?crescent=catalog-{index:03d}'}})
arc = {'version': 1, 'sidebar': {'containers': [{'global': {}}, {
    'spaces': ['work', {'id': 'work', 'title': 'Catalog Work', 'profile': {'default': True},
                         'containerIDs': ['pinned', 'pins', 'unpinned', 'today']}],
    'items': items}]}}
output.mkdir()
(output / 'Local State').write_text(json.dumps({'profile': {'info_cache': profiles}}))
(output / 'StorableSidebar.json').write_text(json.dumps(arc))
for key in profiles:
    (output / key).mkdir()
    (output / key / 'Preferences').write_text('{}')
hashes = {str(p.relative_to(output)): hashlib.sha256(p.read_bytes()).hexdigest()
          for p in sorted(output.rglob('*')) if p.is_file()}
print(json.dumps({'source': str(output), 'savedTabs': 601, 'folders': 2,
                  'visibleItemsInitially': 603, 'sha256': hashes}, indent=2))
