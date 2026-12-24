#!/usr/bin/env python3
"""Regenerate Crescent's editable Chromium patches from the pinned checkout.

0001 (vertical tabs/pin key) and 0002 (bundle branding) are fixed. This tool
rewrites:
  0003-crescent-product-strings.patch  product-name string files: upstream to the rule's result
                                        (tools/generate_product_strings.py); an area patch that also
                                        edits one of them is stacked on the rule's result
  0005-crescent-prism-brand-assets.patch
                                        branding assets under chrome/app/theme
                                        (Prism icons/logos), as git binary
                                        patches including new and removed files.
and splits every other Crescent edit to upstream files by area, each file in
exactly one patch (stacked on 0001/0002 for files they also touch, so the patches
are one stack, applied in file-name order and checked as one stream, never one
by one; a patch file this tool doesn't produce is removed):
  0004-pinned-stash-lifecycle.patch    tabs, sessions, browser commands, toasts,
                                        startup: the browser's own logic (also
                                        where a file no other area claims goes)
  0006-sidebar-and-window-views.patch  chrome/browser/ui/views and ui/views
  0007-macos-shell-integration.patch   every macOS-only file wherever it lives (.mm,
                                        *_mac.*, cocoa, remote_cocoa, ui/views/cocoa)
  0008-browser-services-and-features.patch
                                        extensions, search, performance, downloads,
                                        profiles, WebUI and component edits
  0009-engine-media-and-network.patch  content, services, blink and the
                                        quarantine service
The Windows patches (0090, 0091) are kept: tools/export-windows-patches.py writes them. They are taken off in a
temporary git index first, so their edits do not go into the area patches; the checkout and its own index are not
touched. If they do not come off, nothing is written; after a move to another Chromium, where that can
happen, --fold-windows puts the Windows edits into the area patches instead and removes the two files.
The staged crescent/ overlay is excluded (tools/stage-chromium.py owns it).
The new patches must come off the checkout as one stack, which this tool verifies before it writes any.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_product_strings  # noqa: E402
import patch_stream

root = Path(__file__).resolve().parents[1]
source = root / '.cache/chromium/src'
patches = root / 'chromium/patches'
FIXED = ['0001-native-vertical-tabs-and-pin-shortcut.patch',
         '0002-macos-crescent-brand-and-data-directory.patch']
WINDOWS = ['0090-windows.patch', '0091-windows-brand-assets.patch']  # tools/export-windows-patches.py's
BRAND_ASSETS = '0005-crescent-prism-brand-assets.patch'
BRAND_PREFIX = 'chrome/app/theme/'
# The main patch is split by area: the first rule a path matches decides its
# patch (a path no rule claims stays in the main one). Whole files only, so no
# file is in two area patches (a file 0001/0002 also edits is stacked on them).
# 0007 takes every macOS-only file by name, wherever it lives, so a header and
# its Objective-C++ source aren't parted only by directory.
MAIN = '0004-pinned-stash-lifecycle.patch'
AREAS = [
    ('0007-macos-shell-integration.patch',
     ('chrome/browser/ui/cocoa/', 'components/remote_cocoa/', 'chrome/browser/notifications/mac/',
      'chrome/browser/mac/', 'ui/views/cocoa/'),
     ('.mm', '_mac.cc', '_mac.h', '_mac.mm')),
    ('0006-sidebar-and-window-views.patch', ('chrome/browser/ui/views/', 'ui/views/'), ()),
    ('0009-engine-media-and-network.patch',
     ('content/', 'services/', 'third_party/', 'components/services/', 'media/'), ()),
    ('0008-browser-services-and-features.patch',
     ('chrome/browser/extensions/', 'chrome/browser/search/', 'chrome/browser/performance_manager/',
      'chrome/browser/download/', 'chrome/browser/profiles/', 'chrome/browser/prefs/',
      'chrome/browser/picture_in_picture/', 'chrome/browser/notifications/', 'chrome/browser/resources/',
      'chrome/browser/glic/', 'chrome/browser/ui/webui/', 'chrome/utility/', 'chrome/common/',
      'extensions/', 'tools/metrics/', 'components/omnibox/', 'components/lens/', 'components/safety_check/',
      'components/os_crypt/', 'components/safe_browsing/', 'components/contextual_tasks/',
      'components/component_updater/', 'components/performance_manager/'), ()),
]
STRINGS = list(generate_product_strings.FILES)
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--check', action='store_true', help='Report differences without writing patches')
parser.add_argument('--fold-windows', action='store_true', help='Put the Windows edits into the area patches and remove 0090 and 0091')
args = parser.parse_args()
if args.fold_windows:
    WINDOWS = []


def git(*command, cwd=source, check=True, env=None):
    # Without optional locks a diff does not rewrite the checkout's index with fresh file times.
    return subprocess.run(['git', '--no-optional-locks', *command], cwd=cwd, capture_output=True, encoding='utf-8', check=check, env=env).stdout


def files_in(patch):
    names = set()
    for line in (patches / patch).read_text(encoding='utf-8').splitlines():
        if line.startswith('+++ b/'):
            names.add(line[6:].strip())
    return names


if git('diff', '--cached', '--name-only'):
    sys.exit('The checkout has staged changes, so nothing was written; unstage them first.')
fixed_files = set().union(*(files_in(p) for p in FIXED))
modified = [f for f in git('diff', '--name-only').split() if f]
# Files an earlier Chromium's own build steps left in a checkout that has since moved on: 157's DEPS hook wrote
# build/util/MINIBRANCH and build/.gitignore hid it; 160 has neither, so the leftover looks like a new file. They are not
# Crescent's, so they never go into a patch.
STALE_UNTRACKED = {'build/util/MINIBRANCH'}
untracked = [f for f in git('ls-files', '--others', '--exclude-standard').split()
             if f and not f.startswith('crescent/') and not f.startswith('out/') and f not in STALE_UNTRACKED]


scratch = tempfile.TemporaryDirectory()
objects = Path(scratch.name).resolve() / 'objects'
objects.mkdir()
alternates = [str((source / git('rev-parse', '--git-path', 'objects').strip()).resolve()), os.environ.get('GIT_ALTERNATE_OBJECT_DIRECTORIES')]
scratch_env = {**os.environ, 'GIT_INDEX_FILE': str(objects.parent / 'index'), 'GIT_OBJECT_DIRECTORY': str(objects),
               'GIT_ALTERNATE_OBJECT_DIRECTORIES': os.pathsep.join(filter(None, alternates))}
settings = ['-c', 'core.autocrlf=false', '-c', 'core.longpaths=true', '-c', 'core.splitIndex=false']


def tree_without_windows(paths):
    """The git tree of the checkout's `paths` over upstream, with the Windows patches taken off."""
    git(*settings, 'read-tree', 'HEAD', env=scratch_env)
    for start in range(0, len(paths), 100):  # Windows limits a command line's length
        git(*settings, 'add', '-A', '-f', '--', *paths[start:start + 100], env=scratch_env)
    for name in reversed([n for n in WINDOWS if (patches / n).exists()]):
        result = subprocess.run(['git', *settings, 'apply', '--cached', '--reverse', '--whitespace=nowarn', str(patches / name)],
                                cwd=source, env=scratch_env, capture_output=True, encoding='utf-8')
        if result.returncode:
            sys.exit(f'{name} does not come off the checkout, so nothing was written. Apply the whole stack, and export a change '
                     'to the Windows edits first (tools/export-windows-patches.py). After a move to another Chromium, use --fold-windows.\n' + result.stderr)
    return git(*settings, 'write-tree', env=scratch_env).strip()


tree = tree_without_windows(sorted(set(modified + untracked)))
# What is left without the Windows edits: a file only they touch is in neither list any more.
modified = git('diff', '--name-only', '--no-renames', '--diff-filter=a', 'HEAD', tree, env=scratch_env).split()
untracked = git('diff', '--name-only', '--no-renames', '--diff-filter=A', 'HEAD', tree, env=scratch_env).split()


def diff_from_head(paths):
    # --binary keeps icons and other binary files as applicable git patches.
    return git('diff', '--binary', '--no-renames', 'HEAD', tree, '--', *paths, env=scratch_env) if paths else ''


def current_text(path):
    return git('show', f'{tree}:{path}', env=scratch_env)


def file_mode(revision, path):
    return 0o755 if git('ls-tree', revision, '--', path, env=scratch_env).startswith('100755') else 0o644


def stacked_diff(path):
    """Diff `path` against upstream plus the fixed patches' edits to it."""
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory) / path
        base.parent.mkdir(parents=True, exist_ok=True)
        base.write_bytes(git('show', f'HEAD:{path}').encode())
        base.chmod(file_mode('HEAD', path))
        for patch in FIXED:
            if path in files_in(patch):
                subprocess.run(['git', 'apply', f'--include={path}', str(patches / patch)],
                               cwd=directory, check=True, capture_output=True)
        return text_diff(path, base.read_bytes().decode(), current_text(path), (base.stat().st_mode, file_mode(tree, path)))


def text_diff(path, old, new, modes=(0o644, 0o644)):
    """The diff of `path` from text `old` to text `new` (with their file modes), made in a scratch folder (the checkout's file is not read)."""
    with tempfile.TemporaryDirectory() as directory:
        a, b = Path(directory) / 'a' / path, Path(directory) / 'b' / path
        for file, text, mode in ((a, old, modes[0]), (b, new, modes[1])):
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(text.encode())
            file.chmod(mode)
        result = subprocess.run(['git', 'diff', '--no-index', '--', a.as_posix(), b.as_posix()], cwd=source,
                                capture_output=True, encoding='utf-8')
        # git names an absolute path "a/tmp/..." (or "a/C:/..." on Windows).
        old_name, new_name = (file.as_posix().lstrip('/') for file in (a, b))
        return result.stdout.replace(f'a/{old_name}', f'a/{path}').replace(f'b/{new_name}', f'b/{path}')


def strings_diffs(path):
    """(0003's diff of the string file `path`, upstream to the rule's result; and the rest, the rule's result to the
    checkout, for the area patch that also edits the file, or '')."""
    upstream = git('show', f'HEAD:{path}')
    rule = generate_product_strings.transform(upstream)
    current = current_text(path)
    if current == rule:
        return diff_from_head([path]), ''
    # A changed file mode goes with the rest.
    mode = file_mode('HEAD', path)
    return text_diff(path, upstream, rule, (mode, mode)), text_diff(path, rule, current, (mode, file_mode(tree, path)))


def patch_for(path):
    for name, prefixes, suffixes in AREAS:
        if path.startswith(prefixes) or (suffixes and path.endswith(suffixes)):
            return name
    return MAIN


fixed_only = {f for f in fixed_files if f in modified}
parts = {name: [] for name, _, _ in AREAS}
parts[MAIN] = []
brand = []
strings = []
for path in sorted(set(modified + untracked)):
    if path in STRINGS and path in modified:
        rule_part, rest = strings_diffs(path)
        strings.append(rule_part)
        if rest:
            parts[patch_for(path)].append(rest)
    elif path.startswith(BRAND_PREFIX) and path not in fixed_files:
        brand.append(diff_from_head([path]))
    elif path in fixed_only:
        text = stacked_diff(path)
        if text:
            parts[patch_for(path)].append(text)
    else:
        parts[patch_for(path)].append(diff_from_head([path]))
outputs = {
    '0003-crescent-product-strings.patch': ''.join(strings),
    BRAND_ASSETS: ''.join(brand),
}
outputs.update({name: ''.join(texts) for name, texts in parts.items()})
# As one stack, last patch first (see patch_stream.py), and before anything is written: this catches a file in two
# patches, which checking each patch alone does not, and a checkout the Windows patches come off only in git's own form.
stack = Path(scratch.name) / 'patches'
stack.mkdir()
for name in FIXED + WINDOWS:
    if (patches / name).exists():
        (stack / name).write_bytes((patches / name).read_bytes())
for name, text in outputs.items():
    if text:
        (stack / name).write_bytes(text.encode())
# Forward from upstream they must give the checkout again, file modes included: nothing in it may be missing from the patches.
git(*settings, 'read-tree', 'HEAD', env=scratch_env)
for patch in sorted(stack.glob('*.patch')):
    if patch.name not in WINDOWS:
        result = subprocess.run(['git', *settings, 'apply', '--cached', '--whitespace=nowarn', str(patch)],
                                cwd=source, env=scratch_env, capture_output=True, encoding='utf-8')
        if result.returncode:
            sys.exit(f'The new {patch.name} does not apply, so nothing was written:\n' + result.stderr)
written = git(*settings, 'write-tree', env=scratch_env).strip()
if written != tree:
    sys.exit('The new patches do not give the checkout again, so nothing was written. Different:\n' + git('diff', '--raw', '--no-renames', written, tree, env=scratch_env))
ok, message = patch_stream.check(source, sorted(stack.glob('*.patch')), reverse=True)
if not ok:
    sys.exit('The new patches do not reverse-apply as one stack, so nothing was written:\n' + message)
changed = []
for name, text in outputs.items():
    path = patches / name
    if not text and not path.exists():
        continue
    if not path.exists() or path.read_bytes() != text.encode():
        changed.append(name)
        if not args.check:
            if text:
                path.write_bytes(text.encode())
            else:
                path.unlink()  # an area with nothing left to patch
# A patch file this tool doesn't produce (an area taken out of AREAS, a hand-merged
# copy) would put a file in two patches: removed.
strays = sorted(p.name for p in patches.glob('*.patch') if p.name not in set(FIXED) | set(outputs) | set(WINDOWS))
for name in strays:
    changed.append(name + ' (stray: removed)')
    if not args.check:
        (patches / name).unlink()
print(('Would update: ' if args.check else 'Updated: ') + (', '.join(changed) or 'nothing'))
if not args.check:
    print('All patches reverse-apply cleanly against the checkout, as one stack.')
