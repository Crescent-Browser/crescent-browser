#!/usr/bin/env python3
"""Copy Crescent-owned adapter sources into the pinned ignored checkout."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
from overlay_files import owned_files
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--remove', action='store_true', help='Remove only an unchanged, verified Crescent staging directory.')
args = parser.parse_args()
source = root / '.cache/chromium/src'
if os.name == 'nt':
    source = source.resolve()  # through the .cache junction: the short path keeps file names under Windows' limit
pin = json.loads((root / 'tools/chromium-target.json').read_text(encoding='utf-8'))
actual = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if actual != pin['revision']:
    sys.exit('Source checkout differs from the pinned upstream revision.')
target = source / 'crescent'
marker = target / '.crescent-overlay.json'
files = owned_files(root)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def linked(path):
    """The first symbolic link or junction at or under `path`: writing or removing through one leaves the staging folder."""
    if path.is_symlink() or getattr(path, 'is_junction', lambda: False)():
        return path
    if path.is_dir():
        return next(filter(None, map(linked, path.iterdir())), None)
    return None

link = linked(target)
if link:
    sys.exit(f'Adapter directory holds a symbolic link or junction: {link}; refusing modification.')
previous = json.loads(marker.read_text(encoding='utf-8')) if marker.exists() else {'files': {}}
# anchor, not is_absolute(): on Windows `/x` and `C:x` are not absolute and still leave the folder.
if any(Path(name).anchor or '..' in Path(name).parts for name in previous['files']):
    sys.exit('Unsafe staged manifest path; refusing modification.')
if target.exists():
    existing = {p.relative_to(target).as_posix() for p in target.rglob('*')
                if p.is_file() and p != marker}
    if existing != set(previous['files']):
        sys.exit('Adapter directory contains unknown files; refusing overwrite.')
    for name, expected in previous['files'].items():
        if digest(target / name) != expected:
            sys.exit(f'Staged source was edited directly: {name}. Preserve it before restaging.')
if args.remove:
    if marker.exists():
        shutil.rmtree(target)
        print('Removed only the verified Crescent staging directory.')
    elif target.exists():
        sys.exit('No Crescent staging marker; refusing removal.')
    sys.exit(0)
target.mkdir(exist_ok=True)
for name in set(previous['files']) - set(files):
    (target / name).unlink()
for name, path in files.items():
    destination = target / name
    destination.parent.mkdir(parents=True, exist_ok=True)
    # Preserve unchanged source timestamps so staging does not rebuild the browser.
    if not destination.exists() or digest(destination) != digest(path):
        shutil.copyfile(path, destination)
marker.write_bytes((json.dumps({'revision': actual, 'files': {
    name: digest(path) for name, path in sorted(files.items())}}, indent=2) + '\n').encode())
print(f'Staged {len(files)} Crescent files; staging does not edit upstream browser files.')
