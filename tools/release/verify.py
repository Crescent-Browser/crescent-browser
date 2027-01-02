#!/usr/bin/env python3
"""Verify immutable, production-signed installer artifacts. Never packages QA apps."""
import argparse, base64, hashlib, json, os, plistlib, re, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONTRACT = json.loads((ROOT / 'release/contract.json').read_text())
sys.path.insert(0, str(Path(__file__).resolve().parent))
import excluded_keys  # noqa: E402
import sign_apply  # noqa: E402
import tags  # noqa: E402
import update_manifest  # noqa: E402
import stable_signature  # noqa: E402
# The pinned public keys update manifests are signed with (docs/releases.md). Only
# public keys belong here; the file is committed by the owner once the real key exists.
UPDATE_KEYS = ROOT / 'release/update-signing-keys.json'
UPDATE_MANIFEST_SUFFIX = '.update.json'
# The platforms whose browser updates itself: each installer of theirs is released with a signed update manifest beside it.
UPDATED_PLATFORMS = ('macos', 'windows')

# The published test keys (the update vectors print their seeds; the filter-list vectors' keys are marked test-only):
# none of them may ever be pinned. They are held in excluded_keys.py, so that a checkout without the fixtures (or with
# changed ones) cannot make the check an empty one; the fixtures are read as well, for any key added to them since.
TEST_VECTORS = ROOT / 'tests/fixtures/update-manifest-vectors.json'
LIST_TEST_VECTORS = ROOT / 'tests/fixtures/filter-list-manifest-vectors.json'

def keys_in_vectors(vectors):
    """Raw public keys that appear in the conformance vector file `vectors`, or derive from the seeds printed there. A
    file that cannot be read is an error, not an empty answer."""
    path = Path(vectors)
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError) as error:
        raise ValueError(f'The conformance vectors {path} cannot be read ({error}), so the published test keys cannot be '
                         'told from real ones.')
    found = set()
    def walk(node):
        if isinstance(node, dict):
            for key, value in node.items():
                if key == 'publicKey' and isinstance(value, str):
                    if re.fullmatch(r'[0-9a-f]{64}', value):
                        found.add(bytes.fromhex(value))  # the RFC 8032 vector prints its key in hex
                    else:
                        try:
                            found.add(base64.b64decode(value, validate=True))
                        except ValueError:
                            pass
                else:
                    walk(value)
        elif isinstance(node, list):
            for item in node:
                walk(item)
    walk(data)
    try:
        ed = update_manifest.backend()
        for seed_hex in (data.get('testSeeds') or {}).values() if isinstance(data.get('testSeeds'), dict) else data.get('testSeeds') or []:
            if isinstance(seed_hex, str) and re.fullmatch(r'[0-9a-f]{64}', seed_hex):
                found.add(ed.public_key(update_manifest.private_key_pem_from_seed(bytes.fromhex(seed_hex))))
    except (RuntimeError, ValueError, OSError, TypeError):
        pass  # no backend here: the keys printed in the file, and excluded_keys.py, are still refused
    return found

def published_test_keys(vectors=None):
    """Raw public keys that must never be pinned: excluded_keys.EXCLUDED_TEST_KEYS, and the keys in the conformance
    vectors (`vectors`, or both formats' files when they are there)."""
    banned = set(excluded_keys.EXCLUDED_TEST_KEYS)
    if vectors is not None:
        return banned | keys_in_vectors(vectors)
    for path in (TEST_VECTORS, LIST_TEST_VECTORS):
        if path.is_file():
            banned |= keys_in_vectors(path)
    return banned

def refuse_test_keys(keys, vectors=None):
    banned = published_test_keys(vectors)
    for key_id, entry in keys.items():
        if entry['publicKey'] in banned:
            raise ValueError(f'Pinned update key {key_id!r} is a published test key (it is in the conformance vectors); '
                             'a real key was never pinned.')

def update_manifest_url(tag, file):
    return 'https://github.com/' + CONTRACT['repository'] + '/releases/download/' + tag + '/' + file

def previous_expectation(target, tag=None):
    """The signed fields an earlier release's manifest for `target` must carry: this product, the stable channel, the
    target's platform and architecture and, when the release (`tag`) it was published under is known, its version and
    the download URL of its installer. A build number is a floor only for the target and release it was signed for: a
    manifest an asset name only claims to be for it (another architecture's, a beta's, an older release's) is not one.
    `tag` is an EARLIER release's, so either desktop family is read (desktop-v*, and browser-v*: the first release was made
    under that name and stays published under it); inspect() below accepts only the family a new release is made under."""
    spec = CONTRACT['targets'][target]
    expect = {'product': update_manifest.PRODUCT, 'channel': 'stable', 'platform': spec['os'], 'arch': spec['arch']}
    if tag:
        version = tags.history_version(tag)
        if not version:
            raise ValueError('Not a stable desktop tag: ' + tag)
        expect['version'] = version.removeprefix('v')
        expect['url'] = update_manifest_url(tag, 'Crescent-Browser-' + version + '-' + target + spec['extension'])
    return expect

def previous_build(previous, keys, expect=None, allow_test_keys=False):
    """The build number of an earlier release's manifest, which must itself verify (signed by a pinned key) and carry the
    signed fields in `expect` (previous_expectation). It is read as of the moment it was issued: one that has expired
    since still bounds the next build, and one signed by a key since retired is still read (the key file keeps every key that
    ever signed a release, marked retired, so the history stays readable; a key that is not pinned, or a published test key,
    never counts). NEW manifests are not read this way: they need an active key."""
    if not allow_test_keys:
        refuse_test_keys(keys)
    previous = Path(previous)
    if previous.is_symlink() or not previous.is_file():
        raise ValueError('The previous release manifest must be a regular file: ' + str(previous))
    data = previous.read_bytes()
    try:
        envelope = update_manifest.check_envelope(update_manifest.parse_strict(data))
        result = update_manifest.verify(data, keys, now=envelope['manifest']['issuedAt'], staging=True, expect=expect,
                                        allow_retired=True)
    except (update_manifest.Rejected, ValueError) as error:
        raise ValueError('The previous release manifest does not verify: ' + str(error))
    return result['manifest']['build']

def verify_update_manifests(directory, data, keys_path=None, now=None, previous=None, allow_test_keys=False, platform=None):
    """Each installer of a platform that updates itself needs `<file>.update.json`: a manifest signed by a pinned,
    active key, unexpired, for this exact tag, target and download URL, whose size
    and SHA-256 equal the installer's. With `previous` (the last published release's manifest of the
    same target) its build must be higher. With `platform`, only that platform's. Returns the manifest paths."""
    keys_path = Path(keys_path or UPDATE_KEYS)
    checked = []
    for target, item in data['targets'].items():
        spec = CONTRACT['targets'][target]
        if spec['os'] not in UPDATED_PLATFORMS or platform not in (None, spec['os']):
            continue
        if keys_path.is_symlink() or not keys_path.is_file():
            raise ValueError('Commit the reviewed update-manifest public keys as release/update-signing-keys.json before releasing macOS or Windows targets.')
        path = directory / (item['file'] + UPDATE_MANIFEST_SUFFIX)
        if path.is_symlink() or not path.is_file():
            raise ValueError('Missing regular update manifest: ' + path.name)
        expect = {'product': update_manifest.PRODUCT, 'channel': 'stable', 'platform': spec['os'], 'arch': spec['arch'],
                  'version': tags.new_bare_version(data['tag']), 'url': update_manifest_url(data['tag'], item['file'])}
        try:
            keys = update_manifest.load_keys(keys_path)
            if not allow_test_keys:
                refuse_test_keys(keys)
            installed = previous_build(previous, keys, previous_expectation(target), allow_test_keys) if previous else None
            result = update_manifest.verify(path.read_bytes(), keys, now=now, installed_build=installed,
                                            staging=True, file=directory / item['file'], expect=expect)
        except update_manifest.Rejected as error:
            raise ValueError('Update manifest ' + path.name + ' refused: ' + str(error))
        except RuntimeError as error:
            raise ValueError('Cannot check update manifest signatures: ' + str(error))
        if result['manifest']['sha256'] != item['sha256']:
            raise ValueError('Update manifest SHA-256 differs from release-input.json for ' + item['file'])
        checked.append(path)
    return checked

def inspect(directory, tag, commit):
    manifest = directory / 'release-input.json'
    if manifest.is_symlink():
        raise ValueError('Release manifest must be a regular file.')
    data = json.loads(manifest.read_text())
    if not isinstance(data, dict) or set(data) != {'tag', 'sourceCommit', 'buildType', 'componentBuild', 'targets'}:
        raise ValueError('Release manifest contains missing or unexpected fields.')
    version = tags.new_version(tag)  # vMAJOR.MINOR.PATCH, as the installer names carry it
    if not version:
        raise ValueError('Only stable desktop-vMAJOR.MINOR.PATCH tags are accepted for a new release (browser-v* is the first '
                         'release\'s old name; ios-v*, android-v* and hub-v* are other products).')
    if data.get('tag') != tag or data.get('sourceCommit') != commit:
        raise ValueError('Installer source must match the exact release tag commit.')
    if not re.fullmatch(r'[a-f0-9]{40}', commit):
        raise ValueError('A full source commit SHA is required.')
    if data.get('buildType') != 'official' or data.get('componentBuild') is not False:
        raise ValueError('Component/development/QA builds cannot be released.')
    targets = data.get('targets', {})
    if not targets or set(targets) - set(CONTRACT['targets']):
        raise ValueError('Supply at least one recognized installer target.')
    for target, item in targets.items():
        if not isinstance(item, dict) or set(item) != {'file', 'sha256'}:
            raise ValueError('Installer records must contain only filename and checksum.')
        expected = 'Crescent-Browser-' + version + '-' + target + CONTRACT['targets'][target]['extension']
        if item.get('file') != expected:
            raise ValueError('Unexpected installer filename for ' + target)
        path = directory / expected
        if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size < 2 * 1024**3:
            raise ValueError('Missing regular installer file: ' + expected)
        if not re.fullmatch(r'[a-f0-9]{64}', item.get('sha256', '')):
            raise ValueError('Missing SHA-256 for ' + expected)
        digest = hashlib.sha256()
        with path.open('rb') as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b''):
                digest.update(chunk)
        if digest.hexdigest() != item['sha256']:
            raise ValueError('Installer checksum mismatch: ' + expected)
    return data

def run(*args):
    return subprocess.check_output(list(args), stderr=subprocess.STDOUT, text=True)

def required(name):
    value = os.environ.get(name, '').strip()
    if not value:
        raise ValueError('Configure the public signer identity variable ' + name)
    return value

def check_keychain_continuity(requirement, team):
    """An update keeps the keychain access of the build before it only if the app's designated
    requirement names the bundle ID and the team (Developer ID's default), not one build's hash."""
    problems = stable_signature.requirement_problems(requirement, 'com.crescentbrowser.macos', team)
    if problems:
        raise ValueError('The app\'s signature would make macOS ask for the keychain password after the '
                         'update: ' + '; '.join(problems))


def check_dmg_signature(path, runner=None):
    """The installer disk image is code-signed with Crescent's one identity: `codesign --verify --strict` passes, the first
    Authority is that identity (sign_apply.IDENTITY), the team is its team (sign_apply.TEAM_ID) and there is a secure timestamp. It is
    the signature the release builder put on the image before notarizing it; an unsigned image, another team's, an ad hoc one or one
    without a timestamp is refused. The image is held to the pinned pair only: a job variable (MACOS_TEAM_ID) neither rejects a
    genuine image when it is mistyped nor widens what is accepted. `runner` runs a command and returns its output (default:
    `run`, which raises when it fails)."""
    runner = runner or run
    try:
        runner('codesign', '--verify', '--strict', '--verbose=2', str(path))
    except subprocess.CalledProcessError as error:
        raise ValueError('The disk image is not validly code-signed: ' + (error.output or str(error)).strip()[-300:])
    fields = sign_apply.parse_display(runner('codesign', '-d', '--verbose=2', str(path)))
    problems = sign_apply.image_problems(fields, sign_apply.IDENTITY, sign_apply.TEAM_ID)
    if problems:
        raise ValueError('The disk image is not signed as Crescent\'s release installer: ' + '; '.join(problems))


def check_disk_image(path, runner=None):
    """The installer disk image itself, before anything inside it: its integrity, its code signature, its stapled notarization
    ticket and the Gatekeeper assessment of a downloaded image (`spctl --type open`, the form for an image: it needs a signed
    image, and accepts a notarized one)."""
    runner = runner or run
    runner('hdiutil', 'verify', str(path))
    check_dmg_signature(path, runner)
    runner('xcrun', 'stapler', 'validate', str(path))
    runner('spctl', '--assess', '--type', 'open', '--context', 'context:primary-signature', '--verbose=2', str(path))


# What a release's Info.plist says about its names and data folder (checked against a real release app: BRANDING gives
# PRODUCT_SHORTNAME=Crescent and PRODUCT_FULLNAME=Crescent Browser). A development or QA copy has other values, so
# it can never be taken for the release, nor share its data folder.
PRODUCTION_NAMES = {'CrProductDirName': 'Crescent', 'CFBundleName': 'Crescent', 'CFBundleDisplayName': 'Crescent Browser'}


def production_name_problems(info):
    """Each of the release's name/data-folder keys that this Info.plist does not have as the release does."""
    return [f'{key} is {info.get(key)!r}, not {wanted!r}' for key, wanted in PRODUCTION_NAMES.items()
            if info.get(key) != wanted]


def verify_platform(directory, data, platform, unsigned_windows=False):
    for target, item in data['targets'].items():
        if CONTRACT['targets'][target]['os'] != platform:
            continue
        path = (directory / item['file']).resolve()
        if platform == 'macos':
            team = required('MACOS_TEAM_ID')
            if not re.fullmatch(r'[A-Z0-9]{10}', team):
                raise ValueError('Invalid Apple team identity.')
            check_disk_image(path)
            with tempfile.TemporaryDirectory(prefix='crescent-release-verify-') as tmp:
                mount = Path(tmp) / 'volume'; mount.mkdir()
                run('hdiutil', 'attach', '-readonly', '-nobrowse', '-mountpoint', str(mount), str(path))
                try:
                    apps = list(mount.glob('*.app'))
                    if len(apps) != 1:
                        raise ValueError('DMG must contain one production app.')
                    app = apps[0]
                    info = plistlib.loads((app / 'Contents/Info.plist').read_bytes())
                    if info.get('CFBundleIdentifier') != 'com.crescentbrowser.macos':
                        raise ValueError('Production bundle identity required; dev/QA app rejected.')
                    problems = production_name_problems(info)
                    if problems:
                        raise ValueError('The app does not carry the release names: ' + '; '.join(problems))
                    if info.get('CFBundleShortVersionString') != tags.new_bare_version(data['tag']):
                        raise ValueError('App version differs from release tag.')
                    run('codesign', '--verify', '--deep', '--strict', str(app))
                    signing = run('codesign', '-dv', '--verbose=4', str(app))
                    if 'TeamIdentifier=' + team not in signing or 'Signature=adhoc' in signing:
                        raise ValueError('Unexpected or ad-hoc macOS signer.')
                    check_keychain_continuity(run('codesign', '-d', '-r-', str(app)), team)
                    run('spctl', '--assess', '--type', 'execute', '--verbose=2', str(app))
                    executable = app / 'Contents/MacOS' / info['CFBundleExecutable']
                    arches = set(run('lipo', '-archs', str(executable)).split())
                    needed = {'arm64', 'x86_64'} if target.endswith('universal') else ({'arm64'} if target.endswith('arm64') else {'x86_64'})
                    if not needed <= arches:
                        raise ValueError('Incorrect macOS architecture.')
                finally:
                    run('hdiutil', 'detach', str(mount))
        elif platform == 'windows' and unsigned_windows:
            # Said by the person who starts the release (release.yml, windows_unsigned). Unsigned is NotSigned: a broken signature or one by somebody else is refused.
            script = "$s=Get-AuthenticodeSignature -LiteralPath $env:INSTALLER_PATH; if($s.Status -ne 'NotSigned'){throw ('The installer was to be unsigned, but its signature is ' + $s.Status)}"
            subprocess.run(['pwsh', '-NoProfile', '-NonInteractive', '-Command', script], env={**os.environ, 'INSTALLER_PATH': str(path)}, check=True)
            print('::warning::The Windows installer is not signed, as asked for. Windows warns the people who open it.')
        elif platform == 'windows':
            signer = required('WINDOWS_SIGNER_SHA256').upper()
            if not re.fullmatch(r'[A-F0-9]{64}', signer):
                raise ValueError('Invalid Windows signer SHA-256 fingerprint.')
            script = "$s=Get-AuthenticodeSignature -LiteralPath $env:INSTALLER_PATH; if($s.Status -ne 'Valid'){throw 'Invalid Authenticode signature'}; if($s.SignerCertificate.GetCertHashString([System.Security.Cryptography.HashAlgorithmName]::SHA256) -ne $env:EXPECTED_SIGNER){throw 'Unexpected signer'}"
            subprocess.run(['pwsh', '-NoProfile', '-NonInteractive', '-Command', script], env={**os.environ, 'INSTALLER_PATH': str(path), 'EXPECTED_SIGNER': signer}, check=True)
        else:
            key = ROOT / 'release/linux-signing-public-key.asc'
            if not key.is_file():
                raise ValueError('Commit the release Linux public signing key before enabling this target.')
            signature = directory / (item['file'] + '.asc')
            if not signature.is_file() or signature.is_symlink():
                raise ValueError('Linux AppImage requires its detached signature.')
            with tempfile.TemporaryDirectory(prefix='crescent-release-gpg-') as tmp:
                run('gpg', '--batch', '--homedir', tmp, '--import', str(key))
                run('gpg', '--batch', '--homedir', tmp, '--verify', str(signature), str(path))

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--tag', required=True)
    parser.add_argument('--commit', required=True)
    parser.add_argument('--platform', choices=['macos', 'windows', 'linux'])
    parser.add_argument('--update-keys', type=Path, help='pinned update-manifest public keys (default: release/update-signing-keys.json)')
    parser.add_argument('--unsigned-windows', action='store_true', help='the Windows installer carries no signature, and that is meant')
    number = parser.add_mutually_exclusive_group()
    number.add_argument('--previous-manifest', type=Path, help='the last published release\'s update manifest for this target (previous_manifest.py): the new build must be higher')
    number.add_argument('--first-release', action='store_true', help='the target\'s first release: there is no earlier build to be higher than')
    args = parser.parse_args()
    if args.unsigned_windows and args.platform != 'windows':
        parser.error('--unsigned-windows is for --platform windows')
    if args.platform in UPDATED_PLATFORMS and not (args.previous_manifest or args.first_release):
        parser.error(f'--platform {args.platform} needs --previous-manifest or --first-release: the build number must be above the last release\'s')
    try:
        data = inspect(args.directory, args.tag, args.commit)
        if args.platform in UPDATED_PLATFORMS:
            manifests = verify_update_manifests(args.directory, data, args.update_keys, previous=args.previous_manifest, platform=args.platform)
            print('Verified update manifest signatures and installer hashes: ' + ', '.join(p.name for p in manifests))
        if args.platform:
            verify_platform(args.directory, data, args.platform, args.unsigned_windows)
        print('Verified installer inputs' + (' and that the Windows installer is unsigned' if args.unsigned_windows else ' and ' + args.platform + ' signatures' if args.platform else ''))
    except (ValueError, OSError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
