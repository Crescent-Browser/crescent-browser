#!/usr/bin/env python3
"""Record the code layout of a built Crescent Browser.app for tests/fixtures/crescent-app-layout.json.

  record_layout.py "<path>/Crescent Browser.app"                    print the layout as JSON
  record_layout.py "<path>/Crescent Browser.app" --write FILE        write it to FILE

The signing tests rebuild the real shape of the app from this file (bundles, Mach-O files, links, Info.plists and the one script)
without carrying the 1 GB app. Run it after a Chromium move: the file holds the framework's version folder, and a new Chromium can
add or drop helper apps (160 no longer builds the four "Aperitif" helpers 157 had). It only reads the app: the Info.plist keys kept
are the executable's name and the bundle identifier, and no file's content is stored.
"""
import argparse
import json
import os
from pathlib import Path
import plistlib
import sys

BUNDLE_SUFFIXES = ('.app', '.framework', '.xpc', '.appex', '.bundle', '.plugin')
MACHO_MAGIC = (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xfe\xed\xfa\xcf')
PLIST_KEYS = ('CFBundleExecutable', 'CFBundleIdentifier')


def record(app):
    """The layout of `app` as a dict: app, bundles, macho, symlinks, plists, scripts (each sorted)."""
    app = Path(app)
    if not app.is_dir() or app.suffix.lower() != '.app':
        raise ValueError(f'Not an app folder: {app}')
    bundles, macho, symlinks, plists, scripts = [], [], {}, {}, []
    for directory, folders, files in os.walk(app):
        base = Path(directory)
        for name in folders:
            path = base / name
            if path.is_symlink():
                symlinks[path.relative_to(app).as_posix()] = os.readlink(path)
            elif path.suffix.lower() in BUNDLE_SUFFIXES:
                bundles.append(path.relative_to(app).as_posix())
        for name in files:
            path = base / name
            relative = path.relative_to(app).as_posix()
            if path.is_symlink():
                symlinks[relative] = os.readlink(path)
                continue
            with path.open('rb') as handle:
                head = handle.read(4)
            if head in MACHO_MAGIC:
                macho.append(relative)
            elif head[:2] == b'#!':
                scripts.append(relative)
            if name == 'Info.plist':
                info = plistlib.loads(path.read_bytes())
                plists[relative] = {key: info[key] for key in PLIST_KEYS if key in info}
    return {'app': app.name, 'bundles': sorted(bundles), 'macho': sorted(macho), 'symlinks': dict(sorted(symlinks.items())),
            'plists': dict(sorted(plists.items())), 'scripts': sorted(scripts)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app')
    parser.add_argument('--write', metavar='FILE')
    args = parser.parse_args(argv)
    try:
        text = json.dumps(record(args.app), indent=1)
    except (OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    if args.write:
        Path(args.write).write_text(text)
        print(f'Wrote {args.write}')
    else:
        print(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
