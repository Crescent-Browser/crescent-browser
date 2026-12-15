#!/usr/bin/env python3
"""Read only selected-Space commands from a closed, task-owned QA session."""
import argparse
import json
from pathlib import Path
import struct

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('profile', type=Path)
parser.add_argument('--report', type=Path, required=True)
parser.add_argument('--minimum-windows', type=int, default=2)
parser.add_argument('--minimum-spaces', type=int, default=2)
args = parser.parse_args()
fixture = json.loads(Path('build/crescent-stash-qa-fixture.json').read_text())
fixture_root = Path(fixture['directory']).resolve()
profile = args.profile.resolve()
if profile.parent != fixture_root or not profile.name.startswith('profile-'):
    raise SystemExit('Only this fixture’s synthetic Profiles may be inspected.')
lock = profile / 'SingletonLock'
if lock.exists() or lock.is_symlink():
    raise SystemExit('Close the synthetic QA browser before reading its session.')
registry = json.loads((profile / 'Default/Preferences').read_text())['crescent']['workspace_registry']
known_ids = {space['id'] for space in registry['spaces']}
session = sorted((profile / 'Default/Sessions').glob('Session_*'))[-1]
data = session.read_bytes()
if len(data) < 8 or struct.unpack_from('<II', data) != (0x53534E53, 3):
    raise SystemExit('This probe supports cleartext SNSS v3 only; no decryption is attempted.')


def extra_data(payload):
    # Pinned Chromium: SessionCommand contains base::Pickle, whose header and
    # string lengths are uint32, with fields padded to four-byte boundaries.
    size, window_id = struct.unpack_from('<Ii', payload)
    if size + 4 != len(payload):
        raise ValueError('Invalid session extra-data pickle size')
    position = 8
    values = []
    for _ in range(2):
        length, = struct.unpack_from('<I', payload, position)
        position += 4
        if position + length > len(payload):
            raise ValueError('Truncated session extra-data string')
        values.append(payload[position:position + length].decode('utf-8'))
        position += (length + 3) & ~3
    return window_id, values[0], values[1]


selected = {}
closed_windows = set()
position = 8
records = 0
while position < len(data):
    size, = struct.unpack_from('<H', data, position)
    position += 2
    if size < 1 or position + size > len(data):
        raise ValueError('Truncated session command')
    command = data[position:position + size]
    position += size
    records += 1
    if command[0] == 17:  # kCommandWindowClosed; ClosedPayload starts with id.
        window_id, = struct.unpack_from('<i', command, 1)
        closed_windows.add(str(window_id))
        selected.pop(str(window_id), None)
        continue
    if command[0] != 34:  # kCommandAddWindowExtraData in pinned Chromium.
        continue
    window_id, key, value = extra_data(command[1:])
    if key == 'crescent.selected_space.v1' and str(window_id) not in closed_windows:
        if value not in known_ids:
            raise ValueError('Selected Space is not in this synthetic Profile')
        selected[str(window_id)] = value

passed = (len(selected) >= args.minimum_windows and
          len(set(selected.values())) >= args.minimum_spaces)
report = {'pass': passed, 'sessionFile': session.name, 'formatVersion': 3,
          'recordsRead': records, 'selectedSpacesByWindow': selected,
          'distinctSpaces': len(set(selected.values()))}
args.report.write_text(json.dumps(report, indent=2) + '\n')
if not passed:
    raise SystemExit('Expected independent selected-Space records were not present.')
print('WINDOW_SPACE_SESSION_METADATA_PASS')
