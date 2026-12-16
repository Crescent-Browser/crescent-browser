#!/usr/bin/env python3
"""One entry for the macOS release builder: plan, sign, dmg, notarize, manifest, stage.

  plan      tools/release/sign_plan.py on the built app (read only) -> <work>/plan.json
  sign      clone the app into <work>/app (cp -cR) and sign it there (sign_apply.py), then verify
  dmg       <work>/dmg/Crescent-<version>-<arch>.dmg + .sha256 (make_dmg.py), verified mounted, then (a real identity only)
            code-signed with the one identity and a secure timestamp (sign_apply.sign_image), which Apple asks for before an
            image is notarized, and the signature read back; the signed image's SHA-256 is recorded in state.json
  notarize  notarytool + stapler (notarize.py) on the SIGNED image; skipped for the ad-hoc identity `-`
  manifest  <work>/manifest/<release file>.update.json, signed (update_manifest.py)
  stage     <work>/release-input/: the DMG under its release name, its manifest and
            release-input.json, checked with tools/release/verify.py as the release workflow does

A dry run is the default: every step prints what it would run and nothing is
written. `--execute` runs the steps. Each step is idempotent: a signed copy that
still matches its source and identity, an image that matches the app, a stapled
image, a manifest that verifies for the same inputs are kept, so a rerun after a
failure continues where it stopped. Every step, command and result is appended
to <work>/build-release.log.jsonl; notarization credentials are redacted.

A release is never taken on the word of the arguments: before notarizing, signing a manifest with the
update key, or staging, the signed copy in the work directory must still be the tree that was signed with
this very identity (and verify against the signing plan, with the team when one is named), the disk image
must hold exactly that app and verify with codesign, carry that identity's own signature and be the image that was
signed for this app and commit, the notarized image must be that signed image (stapled) and the one the manifest and
the staged release name, the build's own `args.gn` must say a non-component official build, and the build
number must be above the last release's (`--previous-manifest`, or `--first-release` when there is none). `--allow-unvetted-manifest` (a throwaway key, tests) is the one way
to sign a manifest for an ad-hoc or unnotarized image; stage has no such way.

The signing identity, notarization profile and update private key come from the
protected release builder at run time (arguments or the environment names in
docs/releases.md). This tool reads no keychain. `stage` needs a production app
(bundle id com.crescentbrowser.macos), a real identity and a notarized image.
"""
import argparse
import json
import os
import plistlib
import posixpath
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import assemble  # noqa: E402
import make_dmg  # noqa: E402
import notarize  # noqa: E402
import sign_apply  # noqa: E402
import sign_plan  # noqa: E402
import tags  # noqa: E402
import update_manifest  # noqa: E402
import verify as release_verify  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_args_preset  # noqa: E402
from audit import Log  # noqa: E402

TOOL = 'build-release'
STEPS = ('plan', 'sign', 'dmg', 'notarize', 'manifest', 'stage')
PRODUCTION_ID = 'com.crescentbrowser.macos'
APP_NAME = 'Crescent Browser.app'  # the app the build job's archive holds (ci_build.APP; a test holds them equal)
# The one Apple identity Crescent is signed with, and its team (docs/signing.md): pinned in sign_apply, which enforces it
# inside `apply` before any codesign command, and again here in the preflight so that no step starts with another one.
IDENTITY = sign_apply.IDENTITY
TEAM_ID = sign_apply.TEAM_ID
# With --allow-unvetted-manifest the update key is a throwaway: its id says so, and it is never one of the pinned keys.
THROWAWAY_KEY_PREFIX = 'test-'


class BuildError(Exception):
    pass


identity_problems = sign_apply.identity_problems


def throwaway_key_problems(keys_path, key_id, production=None):
    """Why the update key of an unvetted (test) manifest is not a throwaway: a pin of the production update keys
    (the same key, or the same id) or a key whose id does not begin with `test-`. Judged from the public keys alone,
    before any private key is read. The production pins are the committed release/update-signing-keys.json; when they
    cannot be read nothing is known to be harmless, so nothing is allowed."""
    try:
        pinned = update_manifest.load_keys(production or release_verify.UPDATE_KEYS)
    except (ValueError, OSError) as error:
        return [f'the production update keys cannot be read ({error}), so a test key cannot be told from them']
    try:
        keys = update_manifest.load_keys(keys_path)
    except (ValueError, OSError) as error:
        return [f'--update-keys {keys_path}: {error}']
    found = []
    production_keys = {entry['publicKey'] for entry in pinned.values()}
    for name in sorted({*keys, *([key_id] if key_id else [])}):
        if name in pinned or (name in keys and keys[name]['publicKey'] in production_keys):
            found.append(f'update key {name!r} is a production pin: --allow-unvetted-manifest is for throwaway keys, '
                         'and signs nothing with a production key')
        elif not name.startswith(THROWAWAY_KEY_PREFIX):
            found.append(f'update key {name!r} is not a throwaway: with --allow-unvetted-manifest its id begins '
                         f'{THROWAWAY_KEY_PREFIX!r}')
    return found


def release_file(version, arch):
    """The file name the release contract (release/contract.json) gives the DMG."""
    target = 'macos-' + arch
    if target not in release_verify.CONTRACT['targets']:
        raise BuildError(f'No release target {target}')
    return f'Crescent-Browser-v{version}-{target}' + release_verify.CONTRACT['targets'][target]['extension']


def file_digest(path):
    return make_dmg.digest(path)


def app_info(app):
    return plistlib.loads((Path(app) / 'Contents/Info.plist').read_bytes())


def load_state(work):
    path = work / 'state.json'
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return {}


def save_state(work, state):
    temporary = work / 'state.json.tmp'
    temporary.write_text(json.dumps(state, indent=2, sort_keys=True) + '\n')
    temporary.replace(work / 'state.json')


def clone(log, source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    result = log.run('clone', ['cp', '-cR', source, destination])
    if result.returncode:
        shutil.rmtree(destination, ignore_errors=True)
        result = log.run('copy (ditto)', ['ditto', source, destination])
        if result.returncode:
            raise BuildError('Could not copy the app: ' + result.stderr.strip()[-300:])


def clone_file(log, source, destination):
    destination.unlink(missing_ok=True)
    if log.run('clone file', ['cp', '-c', source, destination]).returncode:
        shutil.copyfile(source, destination)


def external_dependencies(app):
    """Libraries the app's own code loads from outside the bundle (a component build keeps about 500 beside the
    app and crashes without them): problems, [] when everything resolves inside it or is the system's.
    Needs `otool`; returns None when it is not there."""
    if shutil.which('otool') is None:
        return None
    app = Path(app).resolve()
    info = app_info(app)
    binaries = [app / 'Contents/MacOS' / info.get('CFBundleExecutable', '')]
    for framework in sorted((app / 'Contents/Frameworks').glob('*.framework')):
        main = framework / 'Versions/Current' / framework.stem
        if main.exists():
            binaries.append(main)
    problems = []
    for binary in binaries:
        result = subprocess.run(['otool', '-L', str(binary)], capture_output=True, text=True)
        if result.returncode:
            problems.append(f'{binary.name}: otool could not read it')
            continue
        # A library lists its own install name first; that is not something it loads.
        own = subprocess.run(['otool', '-D', str(binary)], capture_output=True, text=True)
        own_id = own.stdout.splitlines()[1].strip() if own.returncode == 0 and len(own.stdout.splitlines()) > 1 else None
        for line in result.stdout.splitlines()[1:]:
            dependency = line.strip().split(' (', 1)[0]
            if dependency == own_id or dependency.startswith(('/usr/lib/', '/System/Library/')):
                continue
            if dependency.startswith(('@executable_path/', '@loader_path/')):
                base = app / 'Contents/MacOS' if dependency.startswith('@executable_path/') else binary.parent
                target = Path(os.path.normpath(base / dependency.split('/', 1)[1]))
            elif dependency.startswith('@rpath/'):
                name = dependency.split('/', 1)[1]
                target = next((c for c in (binary.parent / name, app / 'Contents/Frameworks' / name)
                               if c.exists()), None)
                if target is None:
                    problems.append(f'{binary.name} needs {dependency}, which is not in the bundle')
                    continue
            else:
                problems.append(f'{binary.name} loads {dependency}, outside the bundle')
                continue
            resolved = Path(os.path.realpath(target))
            if app != resolved and app not in resolved.parents:
                problems.append(f'{binary.name} loads {dependency}, which resolves outside the bundle')
            elif not resolved.exists():
                problems.append(f'{binary.name} loads {dependency}, which is not in the bundle')
    return problems


def check_build_type(args, source, log):
    """('official', False) when the build's own args.gn says an official non-component build and the app's code loads
    nothing from beside it. Raises BuildError otherwise; with --allow-unverified-build-type and no --build-args,
    ('unverified', None) (never stageable)."""
    if not args.build_args:
        if args.allow_unverified_build_type:
            log.event('build-type', 'unverified', message='no --build-args: the build type is not known')
            return 'unverified', None
        raise BuildError('Pass --build-args (the args.gn of the build this app came from) so the build type is read, '
                         'not assumed; or --allow-unverified-build-type for a build that is never staged.')
    try:
        values = check_args_preset.parse(Path(args.build_args).read_text(), str(args.build_args))
    except (OSError, ValueError) as error:
        raise BuildError(f'Cannot read {args.build_args}: {error}')
    if values.get('is_component_build') != 'false' or values.get('is_official_build') != 'true':
        raise BuildError(f'{args.build_args} says is_component_build={values.get("is_component_build")} and '
                         f'is_official_build={values.get("is_official_build")}; a release is an official, '
                         'non-component build.')
    problems = external_dependencies(source)
    if problems:
        raise BuildError('The app loads code from outside its bundle (a component build?): ' + '; '.join(problems[:5]))
    log.event('build-type', 'ok', message='official, non-component build (args.gn), and no library outside the bundle'
              if problems is not None else 'official, non-component build (args.gn); otool is not available to check libraries')
    return 'official', False


INPUT_LABELS = {'sourceTree': 'app', 'commit': 'source commit', 'argsSha256': 'build settings (args.gn)',
                'archiveSha256': 'app archive', 'buildRecordSha256': 'build record (build.json)'}
# The steps that sign, image, notarize or stage: with a real identity each needs every input below at the FIRST step of a work
# directory, so nothing is ever signed without a commit and a verified build record to bind it to.
PRODUCTION_STEPS = ('sign', 'dmg', 'notarize', 'manifest', 'stage')


def verify_build_record(args):
    """The build job's record (build.json) is of a release build of this version and --source-commit, names exactly
    --app-archive (size and SHA-256) and --build-args (SHA-256), and that args.gn is an official, non-component build: the
    same checks the signing jobs make with assemble.py check-build, made here too so that nothing is signed from an archive
    or a commit that the record does not name."""
    tag = tags.tag_for(args.version)
    try:
        record = assemble.check_record(args.build_record, 'macos-' + args.arch, tag, args.source_commit or '', args.build_args)
        archive = Path(args.app_archive)
        if archive.is_symlink() or not archive.is_file():
            raise BuildError(f'{archive} is not a regular file.')
        if record.get('payload') != {'file': archive.name, 'size': archive.stat().st_size, 'sha256': file_digest(archive)}:
            raise BuildError(f'{archive.name} is not the archive the build record names (size and SHA-256).')
        assemble.release_build_type(Path(args.build_args).read_text())
    except (assemble.AssembleError, ValueError, OSError, BuildError) as error:
        raise BuildError(f'The build record does not bind this release: {error}')


def another_build(label, work, have, value):
    return (f'The {label} is {value[:12]}, but {work} was started for {have[:12]}: it holds that build\'s signed copy, image and '
            'notarization, and another build must not be staged on them. Use a new work directory for another build or commit.')


def bind_inputs(work, state, args, source_tree, log, production):
    """Record what this work directory is for at its FIRST run, and hold every later run to it. A work directory holds the
    signed copy, the image and the notarization of ONE build, so the record is written once and never changed: the app's tree,
    the source commit, the args.gn digest, the app archive's digest and the build record's digest. A value that was not given at
    the first run can never be given later (the first commit to be supplied is not authoritative: it would be bound to an image
    that was already signed), and a production run (a real identity signing, imaging, notarizing or staging) must give every
    recorded value again and only from a work directory that was bound from its first step: one started without a commit and
    a verified build record, or by an older builder that kept no record, is refused for promotion and must be restarted in a
    new work directory."""
    supplied = {'sourceTree': source_tree, 'commit': args.source_commit or None}
    for key, path in (('argsSha256', args.build_args), ('archiveSha256', args.app_archive),
                      ('buildRecordSha256', args.build_record)):
        try:
            supplied[key] = file_digest(path) if path else None
        except OSError as error:
            raise BuildError(f'Cannot read {path}: {error}')
    if args.build_record or production:
        verify_build_record(args)  # the record names this commit, archive and settings (all are required to production)
    record = state.get('record')
    if record is None:
        if state:  # signed copy, image or notarization with no record: made by an older builder, bound to nothing
            raise BuildError(f'{work} was started by an older builder that recorded no source commit or build record, so what '
                             'is in it is bound to nothing and cannot be signed over, notarized or staged: start a new work '
                             'directory.')
        record = {key: value for key, value in supplied.items() if value}
        record['bound'] = all(supplied.get(key) for key in INPUT_LABELS)
    else:
        for key, label in INPUT_LABELS.items():
            have, value = record.get(key), supplied[key]
            if have is None and value is not None:
                raise BuildError(f'The {label} was not given when {work} was started, and can never be set later (it would '
                                 'be bound to an image that was already signed): use a new work directory.')
            if have is not None and value is None and production:
                raise BuildError(f'The {label} is required: {work} was started with one, and every step that signs or '
                                 'promotes must give it again.')
            if have is not None and value is not None and have != value:
                raise BuildError(another_build(label, work, have, value))
    if production and not record.get('bound'):
        raise BuildError(f'{work} was started without a source commit, a verified build record and the app archive, so it cannot '
                         'be signed over, notarized or staged as a release: start a new work directory with all of them.')
    state['record'] = record
    save_state(work, state)
    log.event('inputs', 'bound' if record.get('bound') else 'unbound',
              message='the app, commit, build record, settings and archive match this work directory'
              if record.get('bound') else 'this work directory is not bound to a commit and build record: never a release',
              recorded=sorted(key for key in INPUT_LABELS if record.get(key)))
    return record


def vet_release(args, work, signed, dmg, state, log, need_notarized=True):
    """The signed copy, the image and the notarization are what the arguments say they are.

    Before notarization the image is mounted and compared with the signed app (and the app verified in it). After it,
    the stapler has added its ticket to the image, so the image is held to the bytes that were vetted and notarized:
    their SHA-256, recorded when it was notarized, must be the image's now."""
    sign = state.get('sign') or {}
    if sign.get('inputs', {}).get('identity') != args.identity:
        raise BuildError(f'The signed copy in {work} was signed with {sign.get("inputs", {}).get("identity")!r}, not '
                         f'{args.identity!r} (or not at all): run the sign step with this identity.')
    record = state.get('record') or {}
    if not record.get('sourceTree') or sign.get('inputs', {}).get('sourceTree') != record['sourceTree']:
        raise BuildError(f'The signed copy in {work} was not made from the app this work directory is for; run the sign '
                         'step (in a work directory of its own for another build).')
    if not signed.is_dir():
        raise BuildError('No signed app in the work directory; run the sign step.')
    if make_dmg.tree_sha256(make_dmg.hash_tree(signed)) != sign.get('signedTree'):
        raise BuildError('The signed app changed since it was signed; run the sign step again.')
    sign_apply.apply(signed, args.identity, execute=True, team_id=args.team_id, log=log.child(sign_apply.TOOL),
                     verify_only=True, entitlements_dir=work / 'entitlements', target='macos-' + args.arch)
    if not dmg.is_file():
        raise BuildError('No disk image; run the dmg step.')
    if not need_notarized:
        make_dmg.verify(dmg, signed, args.volume_name, log.child(make_dmg.TOOL), True)
    notarized = (state.get('notarize') or {})
    if need_notarized:
        if notarized.get('identity') != args.identity or notarized.get('dmgSha256') != file_digest(dmg):
            raise BuildError('The disk image was not notarized as it is now (or not at all); run the notarize step.')
        # The notarized image is bound to the build it came from: its app, and the commit recorded for that build.
        if not record.get('commit') or notarized.get('commit') != record['commit'] \
                or notarized.get('sourceTree') != record['sourceTree']:
            raise BuildError('The disk image was not notarized for the app and source commit recorded for this work '
                             'directory (the notarize step needs --source-commit): run it again.')
    # The image is the one the dmg step signed with this identity, for this app and commit, whatever else is true of it: a
    # notarized image is that signed image plus the stapled ticket, and its signature is read back from the bytes as they are now.
    image = state.get('dmgSign') or {}
    if image.get('identity') != args.identity or image.get('team') != args.team_id \
            or image.get('signedTree') != sign.get('signedTree') or image.get('sourceTree') != record['sourceTree'] \
            or image.get('commit') != record.get('commit') or not image.get('dmgSha256'):
        raise BuildError('The disk image was not signed with this identity for the app and source commit recorded for this work '
                         'directory (or not at all); run the dmg step.')
    stapled = notarized.get('dmgSha256') == file_digest(dmg) and notarized.get('signedDmgSha256') == image['dmgSha256']
    if need_notarized and not stapled:
        raise BuildError('The notarized disk image is not the image that was signed for this app and commit; run the dmg '
                         'step and then the notarize step.')
    if file_digest(dmg) != image['dmgSha256'] and not stapled:
        raise BuildError('The disk image is not the one that was signed (its bytes changed since); run the dmg step.')
    try:
        sign_apply.check_image_signature(dmg, args.identity, args.team_id, log.child(sign_apply.TOOL))
    except sign_apply.SignError as error:
        raise BuildError(f'The disk image does not carry the signature of this identity: {error}')
    log.event('vet', 'ok', message='signed app, signed disk image' + (' and notarization' if need_notarized else '') +
              ' match this identity and each other')


def check_signed_build(manifest, keys_path, build, previous_build, target):
    """The build number the manifest SIGNS (not the one the arguments ask for) is `build`, and above `previous_build`.
    A manifest left in the work directory by an earlier run (a resumed staging) says whatever that run signed: it is
    held to both comparisons before it is copied anywhere."""
    try:
        result = update_manifest.verify(Path(manifest).read_bytes(), update_manifest.load_keys(keys_path), staging=True,
                                        installed_build=previous_build, expect=release_verify.previous_expectation(target))
    except update_manifest.Rejected as error:
        raise BuildError(f'The signed manifest {manifest} is not one that may be staged ({error}).')
    signed = result['manifest']['build']
    if build is not None and signed != build:
        raise BuildError(f'The signed manifest {manifest} is build {signed}, not the requested build {build}: run the '
                         'manifest step again for this build, in a work directory of its own.')
    return signed


def stage_release(directory, dmg, manifest, version, arch, commit, keys_path, log, build_type=('official', False), *,
                  build=None, previous_build=None):
    """Write (or update) a release-input folder for one macOS target and check it
    with the release workflow's own verifier. Returns release-input.json data. Given `build` (the requested build number) and
    `previous_build` (the last release's), the signed manifest must carry that build and be above that one, as the
    preflight demands of the arguments: both are checked on the manifest, before it is copied."""
    if build is not None or previous_build is not None:
        check_signed_build(manifest, keys_path, build, previous_build, 'macos-' + arch)
    directory.mkdir(parents=True, exist_ok=True)
    tag, target, name = tags.tag_for(version), 'macos-' + arch, release_file(version, arch)  # the tag carries the product (desktop-v); installer names carry the bare version
    path = directory / 'release-input.json'
    data = {'tag': tag, 'sourceCommit': commit, 'buildType': build_type[0], 'componentBuild': build_type[1],
            'targets': {}}
    if path.is_file():
        previous = json.loads(path.read_text())
        if previous.get('tag') == tag and previous.get('sourceCommit') == commit:
            data['targets'] = previous.get('targets', {})
        else:
            raise BuildError(f'{path} is for another tag or commit; use a new work directory.')
    sha = file_digest(dmg)
    if not (directory / name).is_file() or file_digest(directory / name) != sha:
        clone_file(log, dmg, directory / name)
    shutil.copyfile(manifest, directory / (name + release_verify.UPDATE_MANIFEST_SUFFIX))
    data['targets'][target] = {'file': name, 'sha256': sha}
    temporary = directory / 'release-input.json.tmp'
    temporary.write_text(json.dumps(data, indent=2) + '\n')
    temporary.replace(path)
    try:
        release_verify.inspect(directory, tag, commit)
        release_verify.verify_update_manifests(directory, data, keys_path)
    except (ValueError, OSError, KeyError) as error:
        raise BuildError('The staged release does not pass tools/release/verify.py: ' + str(error))
    log.event('stage', 'ok', message=f'{directory} passes verify.py inspect + update manifests', target=target,
              sha256=sha)
    return data


def sign_disk_image(args, execute, work, signed, dmg, state, log):
    """The dmg step's last part, for a real identity: code-sign the image that make_dmg verified, with the one pinned identity and
    a secure timestamp, and bind the signed image to this work directory.

    The pin is enforced inside `sign_apply.sign_image`, before any command, as it is for the app. An image with no signature is
    signed; one that carries this identity's signature already is kept, not signed again; one signed any other way is refused and
    never replaced (the image is made again from the signed app, which is cheap: remove it and run the dmg step). Signing changes
    the image's bytes, so its SHA-256 is recorded (`state['dmgSign']`, with the signed app's tree, the app's source tree and the
    commit: the same binding as the notarized image) and the .sha256 file is written again. An image that is new, or that the
    state does not know (a crash between signing and the record), invalidates any earlier notarization record: what was notarized
    was another image. A stapled image the record already knows is left as it is.

    The signature on the image vouches for the app inside it, so it is applied only to an app that is still the tree that was signed:
    the live signed copy is compared with the recorded `signedTree` first, and a copy that changed since (or is not there) is refused
    before any command is built. (`make_dmg` has already refused an app that does not verify with codesign: the dmg step asks for
    that, `expect_signed`, whenever the identity is real.)"""
    sub = log.child(sign_apply.TOOL)
    if not execute:  # the identity is checked inside sign_image first: a refused one prints no command
        sign_apply.sign_image(dmg, args.identity, team_id=args.team_id, execute=False, log=sub)
        return
    sign = state.get('sign') or {}
    if sign.get('inputs', {}).get('identity') != args.identity or not sign.get('signedTree'):
        raise BuildError(f'The signed copy in {work} was not signed with {args.identity!r}: run the sign step with this identity '
                         'before the disk image is signed.')
    if not signed.is_dir() or tree_digest(signed) != sign['signedTree']:
        raise BuildError(f'The signed app in {work} changed since it was signed (or is gone): run the sign step again, and remove '
                         'the disk image made from it, before an image is signed. Nothing was signed.')
    result = sign_apply.sign_image(dmg, args.identity, team_id=args.team_id, execute=True, log=sub)
    record, have, notarized = state['record'], state.get('dmgSign') or {}, state.get('notarize') or {}
    want = {'identity': args.identity, 'team': args.team_id, 'signedTree': sign['signedTree'],
            'sourceTree': record['sourceTree'], 'commit': record.get('commit')}
    digest = file_digest(dmg)
    known = {key: have.get(key) for key in want} == want and (
        digest == have.get('dmgSha256') or (notarized.get('dmgSha256') == digest
                                            and notarized.get('signedDmgSha256') == have.get('dmgSha256')))
    if result['status'] == 'signed' or not known:
        state['dmgSign'] = {**want, 'dmgSha256': digest}
        state.pop('notarize', None)
        save_state(work, state)
        make_dmg.write_sidecar(dmg)  # signing changed the image's bytes
        log.event('sign image', 'recorded', message=f'the signed image is bound to this app and commit ({result["status"]})',
                  sha256=digest)
    elif not make_dmg.check_sidecar(dmg):
        make_dmg.write_sidecar(dmg)


def manifest_matches(path, dmg, keys, fields, log):
    """Whether an existing manifest verifies now for `dmg` and says the same as `fields`."""
    if not path.is_file():
        return False
    try:
        result = update_manifest.verify(path.read_bytes(), keys, staging=True, file=dmg)
    except update_manifest.Rejected as error:
        log.event('manifest', 'stale', message=str(error))
        return False
    have = result['manifest']
    return all(have.get(key) == value for key, value in fields.items())


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--app', type=Path, help='the built Crescent Browser.app (never modified). With --app-archive the app '
                        'that is signed is the one extracted from the verified archive, and --app, when also given, must be the '
                        'same tree; without it (a local test copy) this app is the source')
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--version', required=True, help='MAJOR.MINOR.PATCH')
    parser.add_argument('--build', type=int, required=True, help='monotonic build number for the update manifest')
    parser.add_argument('--arch', required=True, choices=sorted(make_dmg.ARCHES))
    parser.add_argument('--channel', default='stable', choices=update_manifest.CHANNELS)
    parser.add_argument('--identity', default='-', help='`-` (ad-hoc, default) or the protected builder\'s identity')
    parser.add_argument('--team-id')
    parser.add_argument('--keychain-profile', help='notarytool profile (or the environment names in docs/releases.md)')
    parser.add_argument('--volume-name', default='Crescent Browser')
    parser.add_argument('--minimum-system-version', help='default: the app\'s LSMinimumSystemVersion')
    parser.add_argument('--release-notes', help='default: the GitHub release page of the tag')
    parser.add_argument('--rollout', default='1')
    parser.add_argument('--valid-days', type=int, default=update_manifest.DEFAULT_VALIDITY_DAYS)
    parser.add_argument('--update-key-id')
    parser.add_argument('--update-private-key', type=Path)
    parser.add_argument('--update-keys', type=Path, default=release_verify.UPDATE_KEYS)
    parser.add_argument('--source-commit', help='40-hex source commit of the release tag (notarize and stage; recorded for the '
                        'work directory, and every later run must give the same one)')
    parser.add_argument('--app-archive', type=Path, help='the app archive of the build job (build-product/crescent-macos-arm64-app.tar): '
                        'copied into the work directory, held to the build record\'s size and SHA-256, extracted ONCE, and the '
                        'extracted app is the only source of the signed copy (the release workflow gives only this, no --app)')
    parser.add_argument('--build-record', type=Path, help='the build record (build.json) of that archive: verified against the '
                        'archive, args.gn, version and source commit (as assemble.py check-build does) at the first step; '
                        'required with --source-commit, --app-archive and --build-args to sign, notarize or stage as a release')
    parser.add_argument('--build-args', type=Path, help='the args.gn of the build the app came from: a release is an '
                        'official non-component build, read from it and not assumed')
    parser.add_argument('--allow-unverified-build-type', action='store_true',
                        help='a build whose args.gn is not at hand (never stageable)')
    parser.add_argument('--allow-unvetted-manifest', action='store_true',
                        help='sign a manifest with the update key for an ad-hoc or unnotarized image: throwaway keys and tests only')
    number = parser.add_mutually_exclusive_group()
    number.add_argument('--previous-manifest', type=Path,
                        help='the last published release\'s update manifest for this target: --build must be above its build')
    number.add_argument('--first-release', action='store_true',
                        help='the target\'s first release: there is no earlier build for --build to be above')
    parser.add_argument('--allow-missing-update-build', action='store_true',
                        help='accept an app built before the build job wrote CrescentUpdateBuild (a legacy rebuild of an old tag); never for a new release')
    parser.add_argument('--allow-build-jump', action='store_true', help='allow --build more than 100 above the previous one')
    parser.add_argument('--steps', default=','.join(STEPS), help='comma-separated subset of ' + ','.join(STEPS))
    parser.add_argument('--execute', action='store_true', help='run the steps (default: dry run)')
    parser.add_argument('--dry-run', action='store_true', help='the default; print what would run')
    args = parser.parse_args(argv)
    execute = args.execute and not args.dry_run
    work = args.work_dir.expanduser().resolve()
    log = Log(TOOL, work / 'build-release.log.jsonl' if execute else None)
    log.secret(args.keychain_profile)
    try:
        run(args, execute, work, log)
    except (BuildError, sign_apply.SignError, make_dmg.DmgError, notarize.NotarizeError, update_manifest.Rejected,
            ValueError, OSError, RuntimeError) as error:
        log.event('result', 'failed', message=str(error))
        return 1
    return 0


def input_problems(args, steps):
    """What a release (a real identity, any step that signs, images, notarizes, writes the manifest or stages) must be given from
    its first step; the work directory binds them and none can be given later."""
    found = []
    if not re.fullmatch(r'[0-9a-f]{40}', args.source_commit or ''):
        found.append('a release needs --source-commit (40 lowercase hex) from its first step: it is bound to the work '
                     'directory with the app, and cannot be given later')
    for flag, value in (('--build-record', args.build_record), ('--app-archive', args.app_archive),
                        ('--build-args', args.build_args)):
        if not value:
            found.append(f'a release needs {flag} from its first step (the build job\'s record, the archive and the '
                         'settings it names): they are bound to the work directory and cannot be given later')
    return found


def tree_digest(path):
    return make_dmg.tree_sha256(make_dmg.hash_tree(path))


def archive_member_problem(member):
    """Why a member of the app archive is not accepted, or None. Every member is the app or inside it; a link (symbolic or hard) is
    inside `Contents/` and points inside `Contents/` after normalisation (a relative link that resolves beside the app, or out of
    it, is refused: the extraction filter only keeps it inside the extraction folder)."""
    name = member.name
    if name != APP_NAME and not name.startswith(APP_NAME + '/'):
        return f'{name} is not part of {APP_NAME}'
    if member.issym() or member.islnk():
        contents = APP_NAME + '/Contents'
        if not name.startswith(contents + '/'):
            return f'{name} is a link outside Contents'
        base = posixpath.dirname(name) if member.issym() else ''
        target = posixpath.normpath(posixpath.join(base, member.linkname))
        if posixpath.isabs(member.linkname) or not (target == contents or target.startswith(contents + '/')):
            return f'{name} is a link to {member.linkname}, which is not inside Contents'
    return None


def link_problems(extracted):
    """What the file system says about each link of an extracted app: it must lead to a place inside its `Contents` (a chain of
    links that is inside as written can still climb out when followed). The app's own path is compared as the file system gives it,
    so the comparison holds on a case-insensitive volume too."""
    contents = Path(os.path.realpath(extracted / 'Contents'))
    found = []
    for directory, folders, files in os.walk(extracted):
        for entry in (*folders, *files):
            path = Path(directory) / entry
            if path.is_symlink():
                target = Path(os.path.realpath(path))
                if target != contents and contents not in target.parents:
                    found.append(f'{path.relative_to(extracted)} leads outside Contents')
    return found


def extract_app(args, destination, log, record=None):
    """The app of the verified --app-archive, extracted into `destination` and nowhere else. The archive is verified against the
    build record first, then copied into `destination` and the COPY is held to the record's size and SHA-256 (the bytes that are
    extracted are the bytes that were verified, whatever happens to the original afterwards), and extracted from the copy: only the
    app, no duplicate member, no link that leaves `Contents/`, no special file (tarfile's data filter besides).

    What is already in `destination` is NEVER trusted for being there. It is kept only when the work directory's record
    (`record`) vouches for BOTH: the archive's digest is the recorded one and the extracted tree's digest is the recorded one (and
    the kept copy of the archive still has that digest). Anything else (no record: a planning run, a crashed run, another build;
    or a tree that changed) is deleted and extracted again from the verified archive."""
    verify_build_record(args)
    archive = Path(args.app_archive)
    payload = json.loads(Path(args.build_record).read_text()).get('payload')  # verified above to be this archive's size and digest
    copy, app = destination / archive.name, destination / APP_NAME
    if (record and record.get('archiveSha256') == payload.get('sha256') and app.is_dir() and not app.is_symlink()
            and copy.is_file() and not copy.is_symlink() and file_digest(copy) == record['archiveSha256']
            and tree_digest(app) == record.get('sourceTree')):
        return app
    if destination.is_symlink() or destination.is_file():
        destination.unlink()
    elif destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True)
    shutil.copyfile(archive, copy)
    if {'file': copy.name, 'size': copy.stat().st_size, 'sha256': file_digest(copy)} != payload:
        copy.unlink()
        raise BuildError(f'{archive.name} changed while it was copied into {destination}: it is not the archive the build '
                         'record names.')
    if not hasattr(tarfile, 'data_filter'):
        raise BuildError('This Python cannot filter what an archive extracts (no tarfile.data_filter): use Python 3.12 or later.')
    scratch = Path(tempfile.mkdtemp(prefix='extracting-', dir=destination))
    try:
        with tarfile.open(copy) as tar:
            members = tar.getmembers()
            names = [member.name for member in members]
            if not names:
                raise BuildError(f'{archive.name} is empty.')
            if len(set(names)) != len(names):
                raise BuildError(f'{archive.name} holds a member twice: it is not the build job\'s app archive.')
            for member in members:
                problem = archive_member_problem(member)
                if problem:
                    raise BuildError(f'{archive.name} holds something besides {APP_NAME} that is safe to extract: {problem}.')
            tar.extractall(scratch, filter='data')
        extracted = scratch / APP_NAME
        if extracted.is_symlink() or not (extracted / 'Contents/Info.plist').is_file():
            raise BuildError(f'{archive.name} does not hold a real {APP_NAME}.')
        escaping = link_problems(extracted)
        if escaping:
            raise BuildError(f'{archive.name} holds a link that leaves the app: ' + '; '.join(escaping[:3]) + '.')
        extracted.rename(app)
    except (tarfile.TarError, OSError) as error:
        raise BuildError(f'{archive.name} could not be extracted: {error}')
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    log.event('extract', 'ok', message=f'{app.name} extracted from the verified {archive.name} into {destination}',
              tree=tree_digest(app))
    return app


def resolve_source(args, execute, work, log, temporary, binds, record):
    """The app that is signed. With --app-archive: the app extracted from it, and --app, when also given, must be the very same
    tree; without it (a local test copy): --app itself. The extraction goes into the work directory only for a run that binds it
    (one with a step that signs, images, notarizes or stages); a work directory whose record names another archive refuses it before
    anything is extracted or replaced; any other run (a dry run, a plan) extracts into `temporary` and leaves the work directory as
    it was."""
    explicit = None
    if args.app:
        if args.app.expanduser().is_symlink():
            raise BuildError(f'The app {args.app} is a symbolic link: give the app itself, so what is signed is what was bound.')
        explicit = args.app.expanduser().resolve()
        if explicit.is_symlink() or not explicit.is_dir() or explicit.suffix != '.app':
            raise BuildError(f'Not an app bundle: {args.app}')
    if not args.app_archive:
        if not explicit:
            raise BuildError('Give --app (a built app) or --app-archive (the build job\'s app archive).')
        return explicit, False
    destination, recorded = Path(temporary.name), (record or {}).get('archiveSha256')
    if execute and binds:
        supplied = file_digest(Path(args.app_archive)) if recorded else None
        if recorded and supplied != recorded:  # refused before anything is extracted or replaced
            raise BuildError(another_build(INPUT_LABELS['archiveSha256'], work, recorded, supplied))
        destination = work / 'source'
    app = extract_app(args, destination, log, record=record if destination != Path(temporary.name) else None)
    if explicit is not None and tree_digest(explicit) != tree_digest(app):
        raise BuildError(f'{args.app} is not the app in {Path(args.app_archive).name}: its tree differs from the one extracted '
                         'from the verified archive, which is the only app that is signed. Give the archive alone.')
    return app, True


def run(args, execute, work, log):
    steps = [s.strip() for s in args.steps.split(',') if s.strip()]
    unknown = sorted(set(steps) - set(STEPS))
    if unknown:
        raise BuildError('Unknown step(s): ' + ', '.join(unknown))
    steps = [s for s in STEPS if s in steps]
    # Before anything else, and before codesign: the identity and the team are the project's, whatever step runs, and a release
    # has every input it is bound to from its first step.
    production = args.identity != '-' and any(step in steps for step in PRODUCTION_STEPS)
    problems = identity_problems(args.identity, args.team_id) + (input_problems(args, steps) if production else [])
    if problems and (execute or not (args.app or args.app_archive)):
        for problem in problems:
            log.event('preflight', 'failed', message=problem)
        raise BuildError(f'{len(problems)} preflight problem(s); nothing was run.')
    if sign_apply.build_directory(work) is not None:
        raise BuildError('Keep the work directory outside the compiler output.')
    binds = any(step in steps for step in PRODUCTION_STEPS)  # a plan-only run binds nothing and leaves nothing to be adopted
    temporary = tempfile.TemporaryDirectory(prefix='crescent-extract-') if args.app_archive else None
    try:
        source, extracted = resolve_source(args, execute, work, log, temporary, binds,
                                           load_state(work).get('record') if execute else None)
        return run_steps(args, execute, work, log, steps, source, extracted, problems, production)
    finally:
        if temporary is not None:
            temporary.cleanup()


def run_steps(args, execute, work, log, steps, source, extracted, problems, production):
    if not extracted and (work == source or work in source.parents or source in work.parents):
        raise BuildError('The work directory and the app must not contain each other.')
    make_dmg.dmg_name(args.version, args.arch)
    if args.build < 1:
        raise BuildError('--build is a positive integer.')
    info = app_info(source)
    minimum = args.minimum_system_version or info.get('LSMinimumSystemVersion')
    if info.get('LSMinimumSystemVersion') and minimum != info['LSMinimumSystemVersion']:
        raise BuildError(f'--minimum-system-version {minimum} differs from the app\'s '
                         f'LSMinimumSystemVersion {info["LSMinimumSystemVersion"]}')
    repository = release_verify.CONTRACT['repository']
    tag = tags.tag_for(args.version)
    name = release_file(args.version, args.arch)
    notes = args.release_notes or f'https://github.com/{repository}/releases/tag/{tag}'
    url = release_verify.update_manifest_url(tag, name)
    log.event('start', 'execute' if execute else 'dry-run', message=f'{source.name} {args.version} ({args.build}) '
              f'{args.arch} {args.channel}; steps {",".join(steps)}', app=str(source), work=str(work),
              identity=args.identity)
    signs_for_release = 'manifest' in steps and bool(args.update_private_key) and not args.allow_unvetted_manifest

    def release_problems(label):
        found = []
        if info.get('CFBundleIdentifier') != PRODUCTION_ID:
            found.append(f'{label}: {info.get("CFBundleIdentifier")} is not the production identity {PRODUCTION_ID}')
        found += [f'{label}: {problem}' for problem in release_verify.production_name_problems(info)]
        if info.get('CFBundleShortVersionString') != args.version:
            found.append(f'{label}: the app is version {info.get("CFBundleShortVersionString")}, not {args.version}')
        have = info.get('CrescentUpdateBuild')
        if have is not None and (have != args.build or isinstance(have, bool)):
            found.append(f'{label}: the app\'s CrescentUpdateBuild is {have!r}, not --build {args.build} '
                         '(the build job writes it: ci_build.py product --update-build)')
        if have is None and not args.allow_missing_update_build:
            found.append(f'{label}: the app has no CrescentUpdateBuild: the release build writes it (ci_build.py product --update-build); the '
                         'in-app updater needs it to know its own build')
        elif have is None:
            log.event('update-build', 'missing', message=f'{label}: the app has no CrescentUpdateBuild (--allow-missing-update-build)')
        if args.identity == '-':
            found.append(f'{label}: a release needs a real identity and notarization (ad-hoc builds are never '
                         'staged, nor signed for with the update key)')
        return found

    if 'manifest' in steps:
        if not minimum:
            problems.append('manifest: the app has no LSMinimumSystemVersion; pass --minimum-system-version')
        if args.allow_unvetted_manifest:
            # Test mode skips the installer vetting, so the key must not be one that vouches for a real release.
            problems += ['manifest: ' + p for p in throwaway_key_problems(args.update_keys, args.update_key_id)]
        if execute and not (args.update_key_id and args.update_private_key and Path(args.update_keys).is_file()):
            problems.append('manifest: needs --update-key-id, --update-private-key and --update-keys')
        if signs_for_release:
            # The update key vouches for an installer: only a production, signed, notarized one.
            problems += release_problems('manifest')
    if 'stage' in steps:
        if not re.fullmatch(r'[0-9a-f]{40}', args.source_commit or ''):
            problems.append('stage: needs --source-commit (40 lowercase hex)')
        problems += [p for p in release_problems('stage') if p not in problems]
        if args.channel != 'stable':
            problems.append('stage: the release workflow publishes the stable channel only')
        if not args.build_args:
            problems.append('stage: needs --build-args, so the build type is read from the build and not assumed')
    if (signs_for_release or 'stage' in steps) and not (args.previous_manifest or args.first_release):
        problems.append('manifest, stage: need --previous-manifest (the last release\'s update manifest) or --first-release, '
                        'so the build number is held above the last release\'s')
    last_build = None  # the last release's build number (an int), when --previous-manifest gives one; never reassigned below
    if execute and ('manifest' in steps or 'stage' in steps) and args.previous_manifest:
        try:
            last_build = release_verify.previous_build(args.previous_manifest, update_manifest.load_keys(args.update_keys),
                                                       release_verify.previous_expectation('macos-' + args.arch))
            if args.build <= last_build:
                problems.append(f'--build {args.build} is not above the last release\'s build {last_build}')
            elif args.build > last_build + 100 and not args.allow_build_jump:
                problems.append(f'--build {args.build} is more than 100 above the last release\'s {last_build}; '
                                'pass --allow-build-jump if that is meant')
        except (ValueError, OSError) as error:
            problems.append(f'--previous-manifest: {error}')
    if problems:
        for problem in problems:
            log.event('preflight', 'failed', message=problem)
        if execute:
            raise BuildError(f'{len(problems)} preflight problem(s); nothing was run.')
    if execute:
        work.mkdir(parents=True, exist_ok=True)
    build_type = ('official', False)
    if execute and ('stage' in steps or signs_for_release):
        build_type = check_build_type(args, source, log)
        if build_type[0] != 'official':
            raise BuildError('A release is staged, and the update key signs for one, only from a build whose type is read.')
    if execute and ('manifest' in steps or 'stage' in steps) and not args.previous_manifest:
        if args.first_release:
            log.event('build-number', 'first-release', message='--first-release: there is no earlier build to compare with')
        else:
            log.event('build-number', 'unchecked', message='no --previous-manifest: the build number is not compared with '
                      'the last release (never so for a staged release)')
    state = load_state(work) if execute else {}
    source_tree = None
    if execute:
        source_tree = make_dmg.tree_sha256(make_dmg.hash_tree(source))
        if any(step in steps for step in PRODUCTION_STEPS):  # a plan-only run binds nothing
            bind_inputs(work, state, args, source_tree, log, production)
    signed = work / 'app' / source.name
    dmg = work / 'dmg' / make_dmg.dmg_name(args.version, args.arch)
    manifest_path = work / 'manifest' / (name + release_verify.UPDATE_MANIFEST_SUFFIX)
    policy_sha = file_digest(sign_plan.POLICY)

    if 'plan' in steps:
        plan = sign_plan.plan(source, target='macos-' + args.arch)
        sign_plan.check_order(plan)
        if execute:
            (work / 'plan.json').write_text(json.dumps(plan, indent=2) + '\n')
        log.event('plan', 'ok', message=f'{len(plan)} signing steps, innermost first')

    if 'sign' in steps:
        sub = log.child(sign_apply.TOOL)
        if not execute:
            plan = sign_plan.plan(source, target='macos-' + args.arch)
            files = {s['role']: str(work / 'entitlements' / (s['role'] + '.entitlements.plist'))
                     for s in plan if s['entitlements']}
            log.run('sign', ['cp', '-cR', source, signed], execute=False)
            for command in sign_apply.commands_for(signed, plan, args.identity, files):
                sub.run('sign', command, execute=False)
            sub.run('verify', ['codesign', '--verify', '--deep', '--strict', '--verbose=2', signed], execute=False)
        else:
            want = {'sourceTree': source_tree, 'identity': args.identity, 'policy': policy_sha}
            recorded = state.get('sign', {})
            current = make_dmg.tree_sha256(make_dmg.hash_tree(signed)) if signed.is_dir() else None
            if recorded.get('inputs') == want and current and recorded.get('signedTree') == current:
                sign_apply.apply(signed, args.identity, execute=True, team_id=args.team_id, log=sub, verify_only=True,
                                 entitlements_dir=work / 'entitlements', target='macos-' + args.arch)
                log.event('sign', 'up-to-date', message='the signed copy still matches its source and identity')
            else:
                if signed.exists():
                    shutil.rmtree(signed)
                state.pop('sign', None)
                state.pop('dmgSign', None)
                state.pop('notarize', None)
                save_state(work, state)
                # What is cloned is what was bound: the tree of the source is the one the work directory recorded at its first step
                # (the app extracted from the verified archive), and the copy that is signed is that tree.
                bound = (state.get('record') or {}).get('sourceTree')
                if bound is not None and tree_digest(source) != bound:
                    raise BuildError('The app changed since this work directory was bound to it: nothing was cloned or signed.')
                clone(log, source, signed)
                if bound is not None and tree_digest(signed) != bound:
                    shutil.rmtree(signed, ignore_errors=True)
                    raise BuildError('The copy to be signed is not the bound app: it was removed and nothing was signed.')
                sign_apply.apply(signed, args.identity, execute=True, team_id=args.team_id, log=sub,
                                 entitlements_dir=work / 'entitlements', target='macos-' + args.arch)
                state['sign'] = {'inputs': want, 'signedTree': make_dmg.tree_sha256(make_dmg.hash_tree(signed))}
                save_state(work, state)

    if 'dmg' in steps:
        if execute and not signed.is_dir():
            raise BuildError('No signed app in the work directory; run the sign step.')
        make_dmg.build(signed, args.version, args.arch, dmg.parent, args.volume_name, execute=execute,
                       log=log.child(make_dmg.TOOL), expect_signed=None if args.identity == '-' else True)
        if args.identity == '-':
            log.event('sign image', 'skipped', message='an ad-hoc image is not signed: it is never notarized or staged')
        else:
            sign_disk_image(args, execute, work, signed, dmg, state, log)  # the image is signed before it is notarized

    if 'notarize' in steps:
        if args.identity == '-':
            log.event('notarize', 'skipped', message='an ad-hoc signature cannot be notarized')
        else:
            if execute:
                vet_release(args, work, signed, dmg, state, log, need_notarized=False)
            if not execute:
                notarize.notarize(dmg, profile=args.keychain_profile, execute=False, log_dir=work / 'logs',
                                  log=log.child(notarize.TOOL))
            else:
                notarize.notarize(dmg, profile=args.keychain_profile, execute=True, log_dir=work / 'logs',
                                  log=log.child(notarize.TOOL))
                make_dmg.write_sidecar(dmg)  # stapling changed the image's bytes
                # The image that was submitted is the signed one (vet_release held it to its recorded digest); stapling then
                # changed its bytes, so both digests are recorded and the manifest and stage steps accept only that pair.
                state['notarize'] = {'identity': args.identity, 'dmgSha256': file_digest(dmg),
                                     'signedDmgSha256': state['dmgSign']['dmgSha256'],
                                     'sourceTree': state['record']['sourceTree'], 'commit': state['record'].get('commit')}
                save_state(work, state)

    if 'manifest' in steps:
        fields = {'version': args.version, 'build': args.build, 'channel': args.channel, 'platform': 'macos',
                  'arch': args.arch, 'url': url, 'minimumSystemVersion': minimum, 'releaseNotes': notes}
        if not execute:
            log.event('manifest', 'dry-run', message=f'would sign {manifest_path.name} for {url}', **fields)
        else:
            if not dmg.is_file():
                raise BuildError('No disk image; run the dmg step.')
            if signs_for_release:
                vet_release(args, work, signed, dmg, state, log)
            else:
                log.event('manifest', 'unvetted', message='--allow-unvetted-manifest: the image was not checked as a release')
            keys = update_manifest.load_keys(args.update_keys)
            release_verify.refuse_test_keys(keys)
            rollout = update_manifest.normalize_rollout(args.rollout)
            if manifest_matches(manifest_path, dmg, keys, {**fields, 'rollout': rollout}, log):
                log.event('manifest', 'up-to-date', message=str(manifest_path))
            else:
                manifest = update_manifest.make_manifest(**_manifest_args(fields), size=dmg.stat().st_size,
                                                         sha256=file_digest(dmg), rollout=args.rollout,
                                                         valid_days=args.valid_days)
                envelope = update_manifest.sign_envelope({'manifest': manifest, 'signatures': []}, args.update_key_id,
                                                         args.update_private_key.read_text(), keys)
                update_manifest.verify(update_manifest.dumps(envelope), keys, staging=True, file=dmg)
                manifest_path.parent.mkdir(parents=True, exist_ok=True)
                manifest_path.write_bytes(update_manifest.dumps(envelope))
                log.event('manifest', 'ok', message=str(manifest_path), sha256=manifest['sha256'],
                          expiresAt=manifest['expiresAt'], keyId=args.update_key_id)

    if 'stage' in steps:
        if not execute:
            log.event('stage', 'dry-run', message=f'would write {work / "release-input"}/{name}, '
                      f'{name}{release_verify.UPDATE_MANIFEST_SUFFIX} and release-input.json')
        else:
            vet_release(args, work, signed, dmg, state, log)
            stage_release(work / 'release-input', dmg, manifest_path, args.version, args.arch, args.source_commit,
                          args.update_keys, log, build_type, build=args.build, previous_build=last_build)
    if problems:
        raise BuildError(f'dry run: {len(problems)} preflight problem(s) would stop --execute; nothing was run.')
    log.event('result', 'ok' if execute else 'dry-run',
              message='done' if execute else 'nothing was run or written; pass --execute')


def _manifest_args(fields):
    return {'version': fields['version'], 'build': fields['build'], 'channel': fields['channel'],
            'platform': fields['platform'], 'arch': fields['arch'], 'url': fields['url'],
            'minimum_system_version': fields['minimumSystemVersion'], 'release_notes': fields['releaseNotes']}


if __name__ == '__main__':
    sys.exit(main())
