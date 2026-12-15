#!/usr/bin/env python3
"""Per-milestone review of Chromium traffic annotations (port plan PR 7).

Compares tools/traffic_annotation/summary/annotations.xml between two Chromium
revisions in the pinned checkout (or between two files), and checks every
annotation named in chromium/crescent/request_policy.cc still exists. New
annotations are blocked for Google-owned sites by default; this lists them so
each can be classified before a new pin ships.

  python3 tools/chromium-annotation-diff.py OLD_REV [NEW_REV]   # NEW_REV defaults to HEAD
  python3 tools/chromium-annotation-diff.py --files OLD.xml NEW.xml
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
source = root / '.cache/chromium/src'
summary = 'tools/traffic_annotation/summary/annotations.xml'
item = re.compile(r'<item id="([^"]+)"([^>]*)/?>')


def annotations(text):
    result = {}
    for match in item.finditer(text):
        attributes = dict(re.findall(r'(\w+)="([^"]*)"', match.group(2)))
        result[match.group(1)] = attributes
    return result


def at_revision(revision):
    return subprocess.check_output(['git', '-C', str(source), 'show', f'{revision}:{summary}'], text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('old')
    parser.add_argument('new', nargs='?', default='HEAD')
    parser.add_argument('--files', action='store_true', help='OLD and NEW are annotations.xml paths')
    args = parser.parse_args()
    if args.files:
        old, new = (annotations(Path(p).read_text()) for p in (args.old, args.new))
    else:
        old, new = annotations(at_revision(args.old)), annotations(at_revision(args.new))

    policy = (root / 'chromium/crescent/request_policy.cc').read_text()
    classified = set(re.findall(r'AnnotationHash\("([^"]+)"\)', policy))
    # Crescent's own annotations are defined in Crescent code, not upstream.
    # crescent_cloud_accounts is pinned to the accounts hosts by request_policy.cc.
    own = {'crescent_live_folder', 'crescent_cloud_accounts'}

    added = sorted(set(new) - set(old))
    removed = sorted(set(old) - set(new))
    changed = sorted(k for k in set(old) & set(new)
                     if old[k].get('content_hash_code') != new[k].get('content_hash_code'))
    missing = sorted(classified - set(new) - own)

    def show(title, ids, describe=True):
        print(f'{title}: {len(ids)}')
        for i in ids:
            meta = new.get(i) or old.get(i) or {}
            where = meta.get('file_path', '')
            mark = ' [allowed by request_policy]' if i in classified else ''
            print(f'  {i}{mark}' + (f'  ({where})' if describe and where else ''))

    show('Added (blocked for Google sites unless classified)', added)
    show('Changed content (re-review if allowed)', [c for c in changed if c in classified])
    show('Removed', removed, describe=False)
    show('Allowed in request_policy.cc but no longer in Chromium', missing, describe=False)
    print('Crescent first-party annotations (defined in Crescent code): ' + ', '.join(sorted(own)))
    return 1 if missing else 0


if __name__ == '__main__':
    sys.exit(main())
