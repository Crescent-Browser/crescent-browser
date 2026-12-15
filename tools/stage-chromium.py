#!/usr/bin/env python3
"""Copy Crescent-owned adapter sources into the pinned ignored checkout."""
import argparse
import hashlib
import json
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
pin = json.loads((root / 'tools/chromium-target.json').read_text())
actual = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if actual != pin['revision']:
    sys.exit('Source checkout differs from the pinned upstream revision.')
target = source / 'crescent'
marker = target / '.crescent-overlay.json'
files = owned_files(root)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

previous = json.loads(marker.read_text()) if marker.exists() else {'files': {}}
if any(Path(name).is_absolute() or '..' in Path(name).parts for name in previous['files']):
    sys.exit('Unsafe staged manifest path; refusing modification.')
if target.exists():
    existing = {str(p.relative_to(target)) for p in target.rglob('*')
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
marker.write_text(json.dumps({'revision': actual, 'files': {
    name: digest(path) for name, path in files.items()}}, indent=2) + '\n')
print(f'Staged {len(files)} Crescent files; staging does not edit upstream browser files.')
