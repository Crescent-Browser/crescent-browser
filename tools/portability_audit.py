#!/usr/bin/env python3
"""List where Crescent's own browser code depends on macOS, so a Windows or Linux port knows what to replace.

  python3 tools/portability_audit.py            # a table of counts and the files in each class
  python3 tools/portability_audit.py --json     # the same as JSON

It reads chromium/crescent (the code Crescent owns) and the area patches in chromium/patches (the edits to upstream files),
and classifies each file by what it uses. It builds nothing and runs on any platform. It is a map, not a verdict: a file
with no macOS marker has not been built for Windows or Linux either.
"""
import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]

# (class, what it means for a port, patterns)
CLASSES = [
    ('mac_source', 'Objective-C++ files: replaced, not edited, by a platform file',
     [re.compile(r'\.mm$')]),
    ('mac_api', 'macOS frameworks or Chromium\'s macOS helpers',
     [re.compile(p) for p in (r'\bIS_MAC\b', r'#import\b', r'\bAppKit\b', r'\bCocoa\b', r'\bNS[A-Z][A-Za-z]+\b',
                              r'base/apple/', r'base/mac/', r'ui/views/cocoa', r'\bQuartz\b', r'\bCoreGraphics\b',
                              r'\bCoreFoundation\b', r'\bSecKeychain\b', r'\bMPNowPlaying', r'\bLSSharedFileList\b')]),
    ('mac_keys', 'The Command key as a modifier (shortcuts and their wording)',
     [re.compile(p) for p in (r'EF_COMMAND_DOWN', r'VKEY_COMMAND', r'IsCommandModifier', r'⌘')]),
    ('mac_paths', 'Paths or tools of macOS (Library folders, /Users, quarantine, keychain files)',
     [re.compile(p) for p in (r'/Library/', r'~/Library', r'"/Users', r'com\.apple', r'quarantine', r'Keychain', r'/Applications/')]),
    ('posix_only', 'POSIX calls that Windows lacks',
     [re.compile(p) for p in (r'<unistd\.h>', r'<sys/[a-z]+\.h>', r'\bfork\(', r'\bflock\(', r'\bmkfifo\(')]),
    ('windows_ready', 'Already written with Windows or Linux in mind',
     [re.compile(p) for p in (r'\bIS_WIN\b', r'\bIS_LINUX\b', r'\bIS_POSIX\b', r'\bIS_CHROMEOS\b')]),
]

PATCH_AREAS = {
    '0007-macos-shell-integration.patch': 'macOS shell integration (replaced per platform)',
}


def classify(path, text):
    found = []
    for name, _, patterns in CLASSES:
        for pattern in patterns:
            target = path.name if pattern.pattern.endswith(r'\.mm$') else text
            if pattern.search(target):
                found.append(name)
                break
    return found


def audit(root=ROOT):
    root = Path(root)
    result = {name: [] for name, _, _ in CLASSES}
    totals = {'files': 0, 'with_no_marker': 0}
    # Ordered and named the same on every system (Windows would sort without case and join with backslashes).
    for path in sorted((root / 'chromium/crescent').rglob('*'), key=lambda item: item.parts):
        if not path.is_file() or path.suffix not in ('.cc', '.h', '.mm', '.js', '.html', '.css', '.mojom'):
            continue
        totals['files'] += 1
        found = classify(path, path.read_text(encoding='utf-8', errors='replace'))
        if not [name for name in found if name != 'windows_ready']:
            totals['with_no_marker'] += 1
        for name in found:
            result[name].append(path.relative_to(root / 'chromium/crescent').as_posix())
    patches = {}
    for patch in sorted((root / 'chromium/patches').glob('*.patch')):
        text = patch.read_text(encoding='utf-8', errors='replace')
        added = [line for line in text.splitlines() if line.startswith('+') and not line.startswith('+++')]
        patches[patch.name] = {
            'added_lines': len(added),
            'mac_markers': sum(1 for line in added if re.search(r'IS_MAC|\bNS[A-Z]|#import|Cocoa|AppKit', line)),
            'note': PATCH_AREAS.get(patch.name, ''),
        }
    return {'totals': totals, 'classes': result, 'patches': patches}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args(argv)
    report = audit()
    if args.json:
        print(json.dumps(report, indent=2))
        return 0
    print(f"{report['totals']['files']} files in chromium/crescent; "
          f"{report['totals']['with_no_marker']} carry no macOS marker.\n")
    for name, meaning, _ in CLASSES:
        files = report['classes'][name]
        print(f'{name}: {len(files)} files — {meaning}')
    print('\nPatches (lines added, of which macOS-looking):')
    for name, info in report['patches'].items():
        print(f"  {name}: {info['added_lines']} ({info['mac_markers']}) {info['note']}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
