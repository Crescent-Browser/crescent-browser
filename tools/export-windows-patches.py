#!/usr/bin/env python3
"""Rewrite the Windows patches from the checkout: what it holds beyond the patches numbered below 0020.

  0020-windows.patch               the Windows edits to upstream files
  0021-windows-brand-assets.patch  the Windows icons (tools/render-prism-icons.mjs --windows)

They are kept apart from the area patches, and last, so that Windows work and other work do not rewrite the same patch
files. The checkout must hold the whole stack (tools/apply-chromium-patches.py); its own git index is not touched.

A file is exported only when a Windows patch already has it or --add names it, and one that no longer differs is dropped
only with --drop. So an unrelated edit in the checkout, or a checkout without the Windows patches, changes no patch.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import patch_stream

root = Path(__file__).resolve().parents[1]
CODE, ICONS = '0020-windows.patch', '0021-windows-brand-assets.patch'
THEME = 'chrome/app/theme/'


def export(source, patches, add=(), drop=(), check=False):
    """The names of the patches that change. Raises ValueError, with nothing written, for anything it cannot be sure of."""
    source, patches = Path(source).resolve(), Path(patches).resolve()
    ours = [patches / name for name in (CODE, ICONS)]
    known = set(patch_stream.files_of([p for p in ours if p.exists()]))
    below = [p for p in sorted(patches.glob('*.patch')) if p.name < CODE]
    with tempfile.TemporaryDirectory() as directory:
        index = Path(directory) / 'index'
        env = {**os.environ, 'GIT_INDEX_FILE': str(index)}

        def git(*command):
            settings = ('core.autocrlf=false', 'core.filemode=false', 'core.longpaths=true', 'core.quotePath=true')
            result = subprocess.run(['git', *(part for value in settings for part in ('-c', value)), *command],
                                    cwd=source, env=env, capture_output=True)
            if result.returncode:
                raise ValueError(f'git {command[0]} failed:\n' + result.stderr.decode('utf-8', 'replace'))
            return result.stdout

        def names(*command):
            return {name for name in os.fsdecode(git(*command, '-z')).split('\0') if name}

        # A copy keeps the file times git compares, so only changed files are read (a fresh index would read all 500,000).
        # copy2: git trusts a file no older than the index less, so the copy must keep the index's own time.
        shutil.copy2(os.fsdecode(git('rev-parse', '--absolute-git-dir')).strip() + '/index', index)
        if names('diff', '--cached', '--name-only'):
            raise ValueError('The checkout has staged changes; unstage them first.')
        for patch in below:
            git('apply', '--cached', '--whitespace=nowarn', str(patch))
        new = {n for n in names('ls-files', '--others', '--exclude-standard') if not n.startswith(('crescent/', 'out/'))}
        found = names('diff', '--name-only', '--no-renames') | new
        extra, gone = found - known - set(add), known - found - set(drop)
        if extra:
            raise ValueError('In the checkout but in no patch (export them with their own patch, or name them with --add):\n  '
                             + '\n  '.join(sorted(extra)))
        if gone:
            raise ValueError('In a Windows patch but unchanged in the checkout. Apply the patches first, or name them with --drop:\n  '
                             + '\n  '.join(sorted(gone)))
        if new:
            git('add', '--intent-to-add', '--', *sorted(new))
        # The format patch_stream reads, whatever the person's own git settings are.
        diff = ('diff', '--binary', '--no-renames', '--no-ext-diff', '--no-textconv', '--no-color', '--src-prefix=a/', '--dst-prefix=b/', '--unified=3', '--')
        outputs = {}
        for name, files in ((CODE, {f for f in found if not f.startswith(THEME)}), (ICONS, {f for f in found if f.startswith(THEME)})):
            outputs[name] = git(*diff, *sorted(files)) if files else b''
        written = []
        for name, text in outputs.items():
            if text:
                written.append(Path(directory) / name)
                written[-1].write_bytes(text)
        if set(patch_stream.files_of(written)) != found:
            raise ValueError('The new patches do not name every changed file.')
        ok, message = patch_stream.check(source, below + written, reverse=True)
        if not ok:
            raise ValueError('The new patches do not come off the checkout again:\n' + message)
    changed = []
    for name, text in outputs.items():
        path = patches / name
        if (path.read_bytes() if path.exists() else b'') != text:
            changed.append(name)
            if not check:
                path.write_bytes(text) if text else path.unlink()
    return changed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='Only say which patches would change')
    parser.add_argument('--add', nargs='+', default=[], metavar='FILE', help='Also export these files of the checkout')
    parser.add_argument('--drop', nargs='+', default=[], metavar='FILE', help='Take these files out of the Windows patches')
    args = parser.parse_args()
    checkout = (root / '.cache/chromium/src').resolve()
    pin = json.loads((root / 'tools/chromium-target.json').read_text(encoding='utf-8'))['revision']
    if subprocess.check_output(['git', '-C', str(checkout), 'rev-parse', 'HEAD'], text=True).strip() != pin:
        sys.exit('The checkout is not at the pinned Chromium revision.')
    try:
        changed = export(checkout, root / 'chromium/patches', args.add, args.drop, args.check)
    except ValueError as error:
        sys.exit(str(error))
    print(('Would update: ' if args.check else 'Updated: ') + (', '.join(changed) or 'nothing'))
