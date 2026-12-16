#!/usr/bin/env python3
"""Assemble a self-contained macOS development (or QA) app, not a release.

Signed ad hoc by default. With --identity and --team-id it is signed with that team's
certificate instead, so the keychain recognises every later build as the same app and
macOS stops asking for the login password after each new build (docs/signing.md).
"""
import argparse
import json
from pathlib import Path
import plistlib
import re
import subprocess
import sys
from chromium_build_manifest import MANIFEST, build_lock, digest, verified_build

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools/release'))
import stable_signature  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', type=Path, default=root / 'build/dev/Crescent Dev.app')
parser.add_argument('--qa', action='store_true', help='Use a distinct QA bundle identity and default data directory')
parser.add_argument('--qa-suffix', default='', help='Optional unique QA identity suffix (lowercase a-z0-9, starting with a letter)')
parser.add_argument('--identity', help='Sign with this code-signing identity, named in full (docs/signing.md), '
                    'instead of ad hoc; its keychain must already be unlocked')
parser.add_argument('--team-id', help='The team the --identity certificate must belong to')
args = parser.parse_args()
if args.qa_suffix and (not args.qa or not re.fullmatch(r'[a-z][a-z0-9]*', args.qa_suffix)):
    parser.error('--qa-suffix needs --qa and a suffix of lowercase a-z0-9 starting with a letter (docs/identifiers.md rule 4)')
if bool(args.identity) != bool(args.team_id):
    parser.error('--identity and --team-id go together')
# Checked before the platform, so the refusal is the same on every system (and testable on Linux CI).
if args.output.name.casefold() == 'crescent browser.app':
    sys.exit("The name 'Crescent Browser.app' belongs to the release. Choose another file name for a test copy, for example "
             "'Crescent Dev.app' or 'Crescent QA.app', so it never shows up as the release in the Applications or Open dialogs.")
if sys.platform != 'darwin':
    sys.exit('This development packaging helper requires macOS.')
source = root / '.cache/chromium/src/out/Crescent'
app = source / 'Crescent Browser.app'
output = args.output.expanduser().resolve()
if output.exists() or output.suffix != '.app':
    sys.exit('Choose a new .app output path; existing apps are never overwritten.')
if source == output or source in output.parents:
    sys.exit('Package outside the compiler output directory.')
signer = None
if args.identity:
    # Checked before anything is copied: the identity, its team and an unlocked keychain.
    try:
        signer = stable_signature.find_identity(args.identity, args.team_id)
    except stable_signature.IdentityError as error:
        sys.exit(str(error))
def package():
    with build_lock(source):
        build = verified_build(root, root / '.cache/chromium/src', source)
        package_verified(build)


def package_verified(build):
    info = plistlib.loads((app / 'Contents/Info.plist').read_bytes())
    identifier = info.get('CFBundleIdentifier')
    if identifier != 'com.crescentbrowser.macos.dev':
        if str(identifier).startswith('org.crescent.browser'):
            sys.exit(f'This build still has the retired identifier {identifier}. Patch 0002 now sets '
                     'com.crescentbrowser.macos.dev: re-apply the patches to the Chromium checkout and rebuild.')
        sys.exit('Build the Crescent development branding patch first.')
    libraries = sorted(source.glob('*.dylib'))
    if not libraries:
        sys.exit('Expected a component development build with local dylibs.')
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(['cp', '-cR', str(app), str(output)], check=True)
    # What people see in Finder, the Dock and the Open dialogs, and where the app keeps its data: never the release's
    # "Crescent Browser" / `Crescent` (docs/identifiers.md). Only the main app's plist is edited, and before anything is signed.
    shown_name = 'Crescent Dev'
    data_directory = 'Crescent Dev'
    if args.qa:
        shown_name = data_directory = 'Crescent QA' + (' ' + args.qa_suffix if args.qa_suffix else '')
    main_plist = output / 'Contents/Info.plist'
    metadata = plistlib.loads(main_plist.read_bytes())
    metadata['CFBundleName'] = shown_name
    metadata['CFBundleDisplayName'] = shown_name
    metadata['CrProductDirName'] = data_directory
    main_plist.write_bytes(plistlib.dumps(metadata))
    if args.qa:
        # One stable QA bundle identity for every QA build. macOS keys
        # per-app permissions (notifications, Downloads access) by bundle ID,
        # so a new identity per build re-prompted for each one. The suffix now
        # only selects a separate data directory; install QA builds to the
        # single path managed by tools/install-qa-app.py so Launch Services
        # never resolves an older copy with the same identity.
        for path in output.rglob('Info.plist'):
            if path.is_symlink():
                continue
            metadata = plistlib.loads(path.read_bytes())
            identifier = metadata.get('CFBundleIdentifier', '')
            if identifier.startswith('com.crescentbrowser.macos.dev'):
                metadata['CFBundleIdentifier'] = identifier.replace(
                    'com.crescentbrowser.macos.dev', 'com.crescentbrowser.macos.qa', 1)
                path.write_bytes(plistlib.dumps(metadata))
        info = plistlib.loads((output / 'Contents/Info.plist').read_bytes())
    frameworks = output / 'Contents/Frameworks'
    for library in libraries:
        destination = frameworks / library.name
        if destination.exists():
            sys.exit(f'Refusing an unexpected bundled library collision: {library.name}')
        subprocess.run(['cp', '-c', str(library), str(destination)], check=True)

    # All component libraries now resolve inside the bundle through the existing
    # @rpath search paths. No install names, executable code or OS policies change.
    def sign(path):
        how = ['--sign', signer['name'], '--keychain', signer['keychain']] if signer else ['--sign', '-']
        result = subprocess.run([
            'codesign', '--force', *how, '--timestamp=none',
            '--preserve-metadata=entitlements', str(path),
        ], capture_output=True, text=True)
        if result.returncode:
            sys.exit(f'Could not sign {path}:\n{result.stderr}')

    mach_files = []
    for path in output.rglob('*'):
        if path.is_file() and not path.is_symlink():
            with path.open('rb') as file:
                magic = file.read(4)
            if magic in (b'\xcf\xfa\xed\xfe', b'\xfe\xed\xfa\xcf', b'\xca\xfe\xba\xbe'):
                mach_files.append(path)
                sign(path)
    bundles = [p for p in output.rglob('*') if p.is_dir() and not p.is_symlink()
               and p.suffix in ('.app', '.framework', '.xpc')]
    for bundle in sorted(bundles, key=lambda p: len(p.parts), reverse=True) + [output]:
        sign(bundle)
    subprocess.run(['codesign', '--verify', '--deep', '--strict', str(output)], check=True)
    for library in libraries:
        subprocess.run(['codesign', '--verify', '--strict', str(frameworks / library.name)], check=True)
    requirement = None
    if signer:
        # Every bundle carries the team's signature, and the app's designated requirement names
        # its bundle ID and certificate rather than this build's code hash.
        problems = stable_signature.signed_problems(output, info['CFBundleIdentifier'], signer)
        for bundle in bundles:
            problems += stable_signature.signer_problems(bundle, signer)
        if problems:
            sys.exit('The signed app is not what was asked for:\n' + '\n'.join(problems))
        shown = subprocess.run(['codesign', '-d', '-r-', str(output)], capture_output=True, text=True)
        requirement = stable_signature.designated_requirement(shown.stdout + shown.stderr)
    else:
        print('note: signed ad hoc, so macOS asks for the login keychain password the first time each new '
              'build opens a profile that has a key. Sign with --identity and --team-id to stop that '
              '(docs/signing.md).', file=sys.stderr)
    receipt = {
        'app': str(output), 'bundleId': info['CFBundleIdentifier'],
        'version': info['CFBundleShortVersionString'],
        'componentLibraries': len(libraries), 'signedMachFiles': len(mach_files),
        'signing': (f'{signer["name"]} (team {signer["team"]}); strict verification passed; no secure timestamp; '
                    'not notarized') if signer else 'local ad-hoc; strict verification passed; not notarized',
        'teamId': signer['team'] if signer else None,
        'designatedRequirement': requirement,
        'sourceRevision': build['inputs']['sourceRevision'],
        'patches': build['inputs']['patches'],
        'buildCompletedAt': build['completedAt'],
        'buildManifestSha256': digest(source / MANIFEST),
        'qaIdentity': args.qa,
        'scope': 'Development packaging only; no production update channel or release certification.',
    }
    receipt_path = output.parent / (output.stem + '.receipt.json')
    receipt_path.write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))

try:
    package()
except (ValueError, OSError) as error:
    sys.exit(str(error))
