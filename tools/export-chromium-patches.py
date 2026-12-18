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
The staged crescent/ overlay is excluded (tools/stage-chromium.py owns it).
Afterwards every patch must reverse-apply cleanly, which this tool verifies.
"""
import argparse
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
args = parser.parse_args()


def git(*command, cwd=source, check=True):
    return subprocess.run(['git', *command], cwd=cwd, capture_output=True, text=True, check=check).stdout


def files_in(patch):
    names = set()
    for line in (patches / patch).read_text().splitlines():
        if line.startswith('+++ b/'):
            names.add(line[6:].strip())
    return names


fixed_files = set().union(*(files_in(p) for p in FIXED))
modified = [f for f in git('diff', '--name-only').split() if f]
# Files an earlier Chromium's own build steps left in a checkout that has since moved on: 157's DEPS hook wrote
# build/util/MINIBRANCH and build/.gitignore hid it; 160 has neither, so the leftover looks like a new file. They are not
# Crescent's, so they never go into a patch.
STALE_UNTRACKED = {'build/util/MINIBRANCH'}
untracked = [f for f in git('ls-files', '--others', '--exclude-standard').split()
             if f and not f.startswith('crescent/') and not f.startswith('out/') and f not in STALE_UNTRACKED]


def diff_from_head(paths):
    # --binary keeps icons and other binary files as applicable git patches.
    return git('diff', '--binary', '--', *paths) if paths else ''


def new_file_diff(path):
    result = subprocess.run(['git', 'diff', '--no-index', '--binary', '--', '/dev/null', path],
                            cwd=source, capture_output=True, text=True)
    return result.stdout.replace('a/dev/null', '/dev/null')


def stacked_diff(path):
    """Diff `path` against upstream plus the fixed patches' edits to it."""
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory) / path
        base.parent.mkdir(parents=True, exist_ok=True)
        base.write_text(git('show', f'HEAD:{path}'))
        for patch in FIXED:
            if path in files_in(patch):
                subprocess.run(['git', 'apply', f'--include={path}', str(patches / patch)],
                               cwd=directory, check=True, capture_output=True)
        result = subprocess.run(['git', 'diff', '--no-index', '--', str(base), str(source / path)],
                                capture_output=True, text=True)
        text = result.stdout
        return text.replace(f'a{base}', f'a/{path}').replace(f'b{source / path}', f'b/{path}')


def text_diff(path, old, new):
    """The diff of `path` from text `old` to text `new`, made in a scratch folder (the checkout's file is not read)."""
    with tempfile.TemporaryDirectory() as directory:
        a, b = Path(directory) / 'a' / path, Path(directory) / 'b' / path
        for file, text in ((a, old), (b, new)):
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text)
        result = subprocess.run(['git', 'diff', '--no-index', '--', str(a), str(b)], cwd=source,
                                capture_output=True, text=True)
        return result.stdout.replace(f'a{a}', f'a/{path}').replace(f'b{b}', f'b/{path}')


def strings_diffs(path):
    """(0003's diff of the string file `path`, upstream to the rule's result; and the rest, the rule's result to the
    checkout, for the area patch that also edits the file, or '')."""
    upstream = git('show', f'HEAD:{path}')
    rule = generate_product_strings.transform(upstream)
    current = (source / path).read_text()
    if current == rule:
        return diff_from_head([path]), ''
    return text_diff(path, upstream, rule), text_diff(path, rule, current)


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
        brand.append(new_file_diff(path) if path in untracked else diff_from_head([path]))
    elif path in untracked:
        parts[patch_for(path)].append(new_file_diff(path))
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
changed = []
for name, text in outputs.items():
    path = patches / name
    if not text and not path.exists():
        continue
    if not path.exists() or path.read_text() != text:
        changed.append(name)
        if not args.check:
            if text:
                path.write_text(text)
            else:
                path.unlink()  # an area with nothing left to patch
# A patch file this tool doesn't produce (an area taken out of AREAS, a hand-merged
# copy) would put a file in two patches: removed.
strays = sorted(p.name for p in patches.glob('*.patch') if p.name not in set(FIXED) | set(outputs))
for name in strays:
    changed.append(name + ' (stray: removed)')
    if not args.check:
        (patches / name).unlink()
print(('Would update: ' if args.check else 'Updated: ') + (', '.join(changed) or 'nothing'))
if not args.check:
    # As one stack, last patch first (see patch_stream.py): this catches a file in
    # two patches, which checking each patch alone does not.
    ok, message = patch_stream.check(source, sorted(patches.glob('*.patch')), reverse=True)
    if not ok:
        sys.exit('The patches do not reverse-apply as one stack:\n' + message)
    print('All patches reverse-apply cleanly against the checkout, as one stack.')
