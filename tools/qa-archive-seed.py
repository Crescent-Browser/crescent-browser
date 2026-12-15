#!/usr/bin/env python3
"""Seeds a TEST profile for the live check of the Archive's 60 days and the snapshot cleanup (issue #345).

Run it with the browser QUIT (a running browser rewrites its Preferences), on a test copy with its own --user-data-dir. It never
reads a real profile: give it the folder of a profile made for the test. Addresses are example.* only.

It refuses a folder under ~/Library/Application Support/Crescent* (where the browser keeps a real profile) unless the folder holds a
file named .crescent-qa-profile, which you create yourself on a test profile:  touch D/.crescent-qa-profile

  qa-archive-seed.py imported  --user-data-dir D          # adds four imported Archive records (61 days old, 59.5 days old, no time, in the future) to the ones there
  qa-archive-seed.py clock     --user-data-dir D [--clock-days K]
                                                           # sets the Archive's own clock to read now + K days (the browser moves it on 2 days at most per
                                                           # step, so a test profile that will run with --crescent-qa-archive-clock-days=K needs this first)
  qa-archive-seed.py snapshots --user-data-dir D          # five snapshot files with ages; prints their ids and saves them in D/qa-snapshot-ids.json
  qa-archive-seed.py note      --user-data-dir D --days 29 [--clock-days K] [--only A,B]
                                                           # a cleanup note that says those files have been watched unused for N days

--clock-days K is the number given to the browser as --crescent-qa-archive-clock-days=K (0 for none): times in the note are written as
that clock reads them.
"""
import argparse
import json
import os
import secrets
import sys
import time
import uuid

DAY = 86400
NAMES = ('A', 'B', 'C', 'D', 'E')
# name: (what it is for, age of its file in days; negative = written in the future)
SNAPSHOTS = {
    'A': ('old, referenced by nothing', 90),
    'B': ('written just now, referenced by nothing', 0),
    'C': ('old; to be shown by a pin', 90),
    'D': ('old; to be shown by a closed Today tab (an Archive entry)', 90),
    'E': ('written in the future, referenced by nothing', -400),
}


MARKER = '.crescent-qa-profile'


def refuse_real_profile(user_data_dir):
    """Exits unless user_data_dir is clearly a test folder: one outside the default Crescent data directories, or one with the marker file."""
    real = os.path.realpath(os.path.expanduser(user_data_dir))
    support = os.path.realpath(os.path.expanduser('~/Library/Application Support'))
    inside = real.startswith(support + os.sep) and os.path.basename(real[len(support) + 1:].split(os.sep)[0]).startswith('Crescent')
    if inside and not os.path.isfile(os.path.join(real, MARKER)):
        sys.exit(f'refusing {real}: it is under the default Crescent data directory, where a real profile lives. '
                 f'On a test profile only, create the file {MARKER} in it to allow this.')


def paths(args):
    refuse_real_profile(args.user_data_dir)
    profile = os.path.join(args.user_data_dir, args.profile)
    if not os.path.isdir(profile):
        sys.exit(f'no such profile folder: {profile} (start the test copy once with this --user-data-dir)')
    return profile, os.path.join(profile, 'Preferences'), os.path.join(profile, 'Crescent Snapshots')


def load(prefs_path):
    with open(prefs_path, encoding='utf-8') as handle:
        return json.load(handle)


def save(prefs_path, data):
    with open(prefs_path, 'w', encoding='utf-8') as handle:
        json.dump(data, handle, separators=(',', ':'))


def crescent(data):
    return data.setdefault('crescent', {})


def imported(args):
    _, prefs_path, _ = paths(args)
    data = load(prefs_path)
    spaces = crescent(data).get('workspace_registry', {}).get('spaces', [])
    if not spaces:
        sys.exit('this profile has no Space yet: finish the first-run steps, quit, and run again')
    space = spaces[0]['id']
    now = int(time.time() * 1000)
    day = DAY * 1000
    records = [
        ('Imported 61 days ago', 'https://example.com/imported-61-days', now - 61 * day),
        ('Imported 59 and a half days ago', 'https://example.com/imported-59-days', now - 59 * day - day // 2),
        ('Imported with no time', 'https://example.com/imported-no-time', 0),
        ('Imported from the future', 'https://example.com/imported-future', now + 5 * day),
    ]
    existing = crescent(data).get('imported_archive')
    existing = existing if isinstance(existing, list) else []
    have = {record.get('url') for record in existing if isinstance(record, dict)}
    added = [
        {'id': str(uuid.uuid4()), 'url': url, 'title': title, 'space': space, 'reason': 'manual', 'closedMs': float(closed)}
        for title, url, closed in records if url not in have
    ]
    crescent(data)['imported_archive'] = existing + added
    save(prefs_path, data)
    print(f'added {len(added)} imported Archive records into Space {space} (kept {len(existing)} already there)')


def clock(args):
    _, prefs_path, _ = paths(args)
    now = float(int((time.time() + args.clock_days * DAY) * 1000))
    data = load(prefs_path)
    crescent(data).setdefault('archive', {})['expiry_clock'] = {'effective': now, 'wall': now}
    save(prefs_path, data)
    print(f'set the Archive clock to now {args.clock_days:+d} days')


def snapshots(args):
    profile, _, folder = paths(args)
    os.makedirs(folder, exist_ok=True)
    ids = {}
    now = time.time()
    for name in NAMES:
        what, age_days = SNAPSHOTS[name]
        ident = secrets.token_hex(16)
        path = os.path.join(folder, ident + '.html')
        with open(path, 'w', encoding='utf-8') as handle:
            handle.write('<!doctype html><title>test file</title><p>not a real snapshot</p>')
        stamp = now - age_days * DAY
        os.utime(path, (stamp, stamp))
        ids[name] = ident
        print(f'{name}  {ident}  {what}')
    with open(os.path.join(args.user_data_dir, 'qa-snapshot-ids.json'), 'w', encoding='utf-8') as handle:
        json.dump(ids, handle, indent=1)
    print('saved ids in', os.path.join(args.user_data_dir, 'qa-snapshot-ids.json'))
    print('viewer address of C or D:  chrome://crescent-snapshot-viewer/<id>')


def note(args):
    _, prefs_path, _ = paths(args)
    ids_path = os.path.join(args.user_data_dir, 'qa-snapshot-ids.json')
    with open(ids_path, encoding='utf-8') as handle:
        ids = json.load(handle)
    only = args.only.split(',') if args.only else list(ids)
    clock = int((time.time() + args.clock_days * DAY) * 1000)
    day = DAY * 1000
    unused = {ids[name]: {'first': float(clock - (args.days + 1) * day), 'seen': float(args.days * day)} for name in only}
    data = load(prefs_path)
    crescent(data).setdefault('snapshots', {})['cleanup_note'] = {'lastCheckMs': float(clock - day), 'unused': unused}
    save(prefs_path, data)
    print(f'noted {", ".join(only)} as watched unused for {args.days} days, last check one day before the clock')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('command', choices=('imported', 'snapshots', 'note', 'clock'))
    parser.add_argument('--user-data-dir', required=True)
    parser.add_argument('--profile', default='Default')
    parser.add_argument('--days', type=int, default=29)
    parser.add_argument('--clock-days', type=int, default=0)
    parser.add_argument('--only', default='')
    args = parser.parse_args()
    {'imported': imported, 'snapshots': snapshots, 'note': note, 'clock': clock}[args.command](args)


if __name__ == '__main__':
    main()
