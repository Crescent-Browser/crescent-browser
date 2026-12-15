#!/usr/bin/env python3
"""Build the iPhone app from an ios-v* tag, check it, and upload it to TestFlight (docs/releases.md, "iOS releases").

The workflow .github/workflows/release-ios.yml calls one command per step, so each step can be run, and tested, on its own:

  check        which run this is, before anything is built. A tag push must be a stable or pre-release iOS tag
               (ios-vMAJOR.MINOR.PATCH, optionally -beta.N or -rc.N) whose commit is on main; a manual run is a test build
               of its branch. Environment: GH_REPO, GITHUB_EVENT_NAME, RELEASE_TAG, GITHUB_REF_TYPE, GITHUB_REF_NAME,
               GITHUB_SHA, BUILD_NUMBER, GITHUB_OUTPUT. Outputs: commit, version, build, release (true or false).
  archive      XcodeGen, then an unsigned Release archive with the version and build number given, then an ad hoc signature
               that carries the entitlements (an unsigned archive has none, and the export would drop the App Group).
               No account or secret is used, so a manual run does this much.
  export       Xcode's export with cloud-managed Apple Distribution signing, authenticated with an App Store Connect API key
               (the key file and its two identifiers come from the environment, never from the command line).
  check-ipa    the exported IPA, before it goes anywhere: both bundles are Crescent's, signed by team RKS6P2346W with an
               Apple Distribution certificate, with the App Group, no get-task-allow, an App Store profile, and the
               version and build number the tag and run gave.
  upload       Apple's validation of that IPA, then the upload to App Store Connect (altool).

The tag decides the version (ios-v1.0.0 is 1.0.0; a -beta.N or -rc.N tag is the same version, because App Store versions
have no suffix). The build number is the workflow's run number: it only grows, and App Store Connect needs that.
"""
import argparse
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))

ROOT = Path(__file__).resolve().parents[2]
REPOSITORY = 'Crescent-Browser/crescent-browser'
TEAM_ID = 'RKS6P2346W'
APP_ID = 'com.crescentbrowser.ios'
EXTENSION_ID = 'com.crescentbrowser.ios.share'
APP_GROUP = 'group.com.crescentbrowser.ios'
MIN_XCODE = 27
MIN_IOS = '17.0'
TEST_VERSION = '0.0.0'
MAX_BUILD = 10 ** 9 - 1
NUMBER = r'(?:0|[1-9][0-9]{0,3})'
TAG = re.compile(rf'ios-v({NUMBER})\.({NUMBER})\.({NUMBER})(?:-(?:beta|rc)\.[1-9][0-9]{{0,2}})?')
KEY_ID = re.compile(r'[A-Z0-9]{10}')
ISSUER_ID = re.compile(r'[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}')
DISTRIBUTION = ('Apple Distribution:', 'iPhone Distribution:')
# Where each bundle's entitlements come from (ios/project.yml), for the ad hoc signature of the archive.
ENTITLEMENTS = {
    'app': ROOT / 'ios/CrescentMobile/Resources/CrescentMobile.entitlements',
    'extension': ROOT / 'ios/ShareExtension/CrescentShare.entitlements',
}


class ReleaseError(Exception):
    pass


def git(*args):
    return subprocess.run(['git', *args], capture_output=True, text=True)


# ---------------------------------------------------------------- the run

def check(env, git=git):
    """The values the later jobs use, or a ReleaseError naming what is wrong. `git` is a parameter for the tests."""
    if env.get('GH_REPO') != REPOSITORY:
        raise ReleaseError(f'This workflow releases {REPOSITORY} only.')
    build = env.get('BUILD_NUMBER', '').strip()
    if not re.fullmatch(r'[1-9][0-9]*', build) or int(build) > MAX_BUILD:
        raise ReleaseError('The build number is the run number, a positive integer.')
    sha = env.get('GITHUB_SHA', '')
    if not re.fullmatch(r'[0-9a-f]{40}', sha):
        raise ReleaseError('The run has no commit.')
    event = env.get('GITHUB_EVENT_NAME')
    if event == 'workflow_dispatch':
        # A test build of a branch: built and checked like a release, never signed or uploaded.
        return {'commit': sha, 'version': TEST_VERSION, 'build': build, 'release': 'false'}
    tag = env.get('RELEASE_TAG', '')
    match = TAG.fullmatch(tag)
    if event != 'push' or not match:
        raise ReleaseError(f'A release starts from a tag push named ios-vMAJOR.MINOR.PATCH, optionally -beta.N or -rc.N '
                           f'(got {tag!r}). Other families (desktop-v*, android-v*, hub-v*) are other products.')
    if env.get('GITHUB_REF_TYPE') != 'tag' or env.get('GITHUB_REF_NAME') != tag:
        raise ReleaseError(f'Start the release from the tag {tag} itself, not from a branch.')
    resolved = git('rev-parse', '--verify', f'refs/tags/{tag}^{{commit}}')
    commit = resolved.stdout.strip()
    if resolved.returncode or not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ReleaseError(f'The tag {tag} does not resolve to a commit in this checkout.')
    if commit != sha:
        raise ReleaseError("The run is not building the tag's commit.")
    if git('rev-parse', '--verify', 'refs/remotes/origin/main').returncode:
        raise ReleaseError('The checkout has no origin/main to compare with (it needs full history).')
    if git('merge-base', '--is-ancestor', commit, 'refs/remotes/origin/main').returncode:
        raise ReleaseError(f'The commit of {tag} is not on main. Release only reviewed, merged commits.')
    return {'commit': commit, 'version': '.'.join(match.groups()), 'build': build, 'release': 'true'}


# ---------------------------------------------------------------- what is checked

def export_options(destination='export'):
    """The export options: cloud-managed Apple Distribution signing for the App Store."""
    return {'method': 'app-store-connect', 'teamID': TEAM_ID, 'signingStyle': 'automatic', 'destination': destination,
            'manageAppVersionAndBuildNumber': False, 'uploadSymbols': True}


def check_info(name, info, bundle_id, version, build):
    """Problems with a bundle's Info.plist (a dict)."""
    problems = []
    for key, want in (('CFBundleIdentifier', bundle_id), ('CFBundleShortVersionString', version),
                      ('CFBundleVersion', build), ('MinimumOSVersion', MIN_IOS), ('DTPlatformName', 'iphoneos')):
        if info.get(key) != want:
            problems.append(f'{name}: {key} is {info.get(key)!r}, expected {want!r}.')
    return problems


def check_group(name, entitlements):
    groups = entitlements.get('com.apple.security.application-groups')
    return [] if groups == [APP_GROUP] else [f'{name}: the App Group is {groups!r}, expected [{APP_GROUP!r}].']


def parse_codesign(text):
    """(identifier, team, authorities) from `codesign -dvv` output."""
    identifier = re.search(r'^Identifier=(.+)$', text, re.M)
    team = re.search(r'^TeamIdentifier=(.+)$', text, re.M)
    return (identifier.group(1) if identifier else None, team.group(1) if team else None,
            re.findall(r'^Authority=(.+)$', text, re.M))


def check_signature(name, bundle_id, details, entitlements):
    """Problems with a bundle of the exported IPA: who signed it and what it may do."""
    identifier, team, authorities = parse_codesign(details)
    problems = []
    if identifier != bundle_id:
        problems.append(f'{name}: signed as {identifier!r}, expected {bundle_id!r}.')
    if team != TEAM_ID:
        problems.append(f'{name}: team {team!r}, expected {TEAM_ID}.')
    if not authorities or not authorities[0].startswith(DISTRIBUTION):
        problems.append(f'{name}: signed by {authorities[:1]!r}, expected an Apple Distribution certificate.')
    for key, want in (('application-identifier', f'{TEAM_ID}.{bundle_id}'),
                      ('com.apple.developer.team-identifier', TEAM_ID)):
        if entitlements.get(key) != want:
            problems.append(f'{name}: entitlement {key} is {entitlements.get(key)!r}, expected {want!r}.')
    if entitlements.get('get-task-allow'):
        problems.append(f'{name}: get-task-allow is set, so this is a development signature.')
    return problems + check_group(name, entitlements)


def check_profile(name, bundle_id, profile):
    """Problems with an embedded provisioning profile (a dict): it must be an App Store profile for this app."""
    entitlements = profile.get('Entitlements', {})
    problems = []
    if 'ProvisionedDevices' in profile or profile.get('ProvisionsAllDevices'):
        problems.append(f'{name}: the profile lists devices, so it is not an App Store profile.')
    if entitlements.get('get-task-allow'):
        problems.append(f'{name}: the profile allows get-task-allow.')
    if TEAM_ID not in profile.get('TeamIdentifier', []):
        problems.append(f'{name}: the profile is not team {TEAM_ID}\'s.')
    if entitlements.get('application-identifier') != f'{TEAM_ID}.{bundle_id}':
        problems.append(f'{name}: the profile is for {entitlements.get("application-identifier")!r}.')
    if APP_GROUP not in entitlements.get('com.apple.security.application-groups', []):
        problems.append(f'{name}: the profile has no {APP_GROUP}.')
    return problems


# ---------------------------------------------------------------- running tools

def run(command, secret=(), **kwargs):
    """Run a command, logging it with any `secret` word replaced."""
    shown = ' '.join('***' if str(part) in secret else str(part) for part in command)
    print('+ ' + shown, flush=True)
    result = subprocess.run([str(part) for part in command], **kwargs)
    if result.returncode:
        raise ReleaseError(f'{Path(str(command[0])).name} failed with exit status {result.returncode}.')
    return result


def capture(command, **kwargs):
    return subprocess.run([str(part) for part in command], capture_output=True, **kwargs)


def developer_dir():
    """The Xcode to build with: DEVELOPER_DIR if set, else the newest Xcode 27 or later under /Applications."""
    import ci_build
    try:
        return str(ci_build.select_xcode(minimum=MIN_XCODE))
    except ci_build.BuildError as error:
        raise ReleaseError(f'No Xcode {MIN_XCODE} or later on this runner. Set the repository variable '
                           f'RELEASE_RUNNER_IOS to an image that has one. ({error})')


def embedded_profile(name, bundle):
    """(the provisioning profile embedded in `bundle` as a dict, problems). The decoder (`security cms -D`) must succeed and
    print a property list that is a dictionary: a failed decode with output that still parses, or a dictionary that is
    empty, is not a profile that was validated."""
    decoded = capture(['security', 'cms', '-D', '-i', Path(bundle) / 'embedded.mobileprovision'])
    if decoded.returncode:
        return {}, [f'{name}: the embedded.mobileprovision could not be decoded (security cms exited {decoded.returncode}).']
    try:
        profile = plistlib.loads(decoded.stdout)
    except Exception:
        return {}, [f'{name}: no readable embedded.mobileprovision.']
    if not isinstance(profile, dict):
        return {}, [f'{name}: the embedded.mobileprovision is not a property list dictionary.']
    return profile, []


def entitlements_of(bundle):
    result = capture(['codesign', '-d', '--entitlements', ':-', bundle])
    try:
        return plistlib.loads(result.stdout)
    except Exception:
        raise ReleaseError(f'{Path(bundle).name} has no readable entitlements.')


def read_plist(path):
    with open(path, 'rb') as file:
        return plistlib.load(file)


def bundles(app):
    """(name, bundle path, bundle id) of the app and its Share extension."""
    return [('app', Path(app), APP_ID), ('extension', Path(app) / 'PlugIns/CrescentShare.appex', EXTENSION_ID)]


def fail_with(problems):
    if problems:
        raise ReleaseError('\n'.join(problems))


# ---------------------------------------------------------------- commands

def command_check(args):
    values = check(os.environ)
    lines = ''.join(f'{key}={value}\n' for key, value in values.items())
    if os.environ.get('GITHUB_OUTPUT'):
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as output:
            output.write(lines)
    print(lines, end='')


def command_archive(args):
    ios = ROOT / 'ios'
    out = Path(args.output).resolve()
    out.mkdir(parents=True, exist_ok=True)
    archive = out / 'Crescent.xcarchive'
    if archive.exists():
        raise ReleaseError(f'{archive} exists already; give an empty output folder.')
    local = ios / 'Config/Local.xcconfig'  # the uncommitted per-developer file (docs/signing.md)
    if not local.exists():
        local.write_text(f'DEVELOPMENT_TEAM = {TEAM_ID}\n')
    env = {**os.environ, 'DEVELOPER_DIR': developer_dir()}
    run(['xcodegen', 'generate'], cwd=ios, env=env)
    run(['xcodebuild', 'archive', '-project', 'CrescentMobile.xcodeproj', '-scheme', 'CrescentMobile',
         '-configuration', 'Release', '-destination', 'generic/platform=iOS', '-archivePath', archive,
         '-derivedDataPath', out / 'DerivedData', f'MARKETING_VERSION={args.version}',
         f'CURRENT_PROJECT_VERSION={args.build}', 'CODE_SIGNING_ALLOWED=NO', 'CODE_SIGNING_REQUIRED=NO',
         'CODE_SIGN_IDENTITY='], cwd=ios, env=env)
    app = archive / 'Products/Applications/Crescent.app'
    # The extension first: the app's signature covers it.
    for name, path, _ in reversed(bundles(app)):
        run(['codesign', '--force', '--sign', '-', '--entitlements', ENTITLEMENTS[name], path], env=env)
    problems = []
    for name, path, bundle_id in bundles(app):
        problems += check_info(name, read_plist(path / 'Info.plist'), bundle_id, args.version, args.build)
        problems += check_group(name, entitlements_of(path))
    if not (archive / 'dSYMs').is_dir():
        problems.append('The archive has no dSYMs folder.')
    fail_with(problems)
    print(f'Archive ready: {archive} (version {args.version}, build {args.build}).')


def key_environment():
    """(key file, key id, issuer id) from the environment, checked, so that no command line holds them."""
    key_id, issuer = os.environ.get('ASC_KEY_ID', ''), os.environ.get('ASC_ISSUER_ID', '')
    key_dir = os.environ.get('API_PRIVATE_KEYS_DIR', '')
    if not KEY_ID.fullmatch(key_id) or not ISSUER_ID.fullmatch(issuer):
        raise ReleaseError('ASC_KEY_ID or ASC_ISSUER_ID is missing or malformed (App Store Connect, Users and Access, Integrations).')
    key = Path(key_dir) / f'AuthKey_{key_id}.p8'
    if not key_dir or not key.is_file():
        raise ReleaseError('The API key file is not where API_PRIVATE_KEYS_DIR says.')
    return key, key_id, issuer


def command_export(args):
    key, key_id, issuer = key_environment()
    archive, out = Path(args.archive).resolve(), Path(args.output).resolve()
    out.mkdir(parents=True, exist_ok=True)
    options = out.parent / 'ExportOptions.plist'
    options.write_bytes(plistlib.dumps(export_options()))
    env = {**os.environ, 'DEVELOPER_DIR': developer_dir()}
    run(['xcodebuild', '-exportArchive', '-archivePath', archive, '-exportPath', out, '-exportOptionsPlist', options,
         '-allowProvisioningUpdates', '-authenticationKeyPath', key, '-authenticationKeyID', key_id,
         '-authenticationKeyIssuerID', issuer], secret=(str(key), key_id, issuer), env=env)
    ipas = sorted(out.glob('*.ipa'))
    if len(ipas) != 1:
        raise ReleaseError(f'The export made {len(ipas)} IPA files, expected one.')
    print(f'Exported {ipas[0]}')


def command_check_ipa(args):
    ipa = Path(args.ipa).resolve()
    problems = []
    with tempfile.TemporaryDirectory() as temp:
        run(['ditto', '-x', '-k', ipa, temp])
        apps = list((Path(temp) / 'Payload').glob('*.app'))
        if len(apps) != 1:
            raise ReleaseError(f'The IPA holds {len(apps)} apps, expected one.')
        run(['codesign', '--verify', '--strict', '--deep', apps[0]])
        for name, path, bundle_id in bundles(apps[0]):
            details = capture(['codesign', '-dvv', path], text=True).stderr
            profile, unreadable = embedded_profile(name, path)
            problems += unreadable
            problems += check_info(name, read_plist(path / 'Info.plist'), bundle_id, args.version, args.build)
            problems += check_signature(name, bundle_id, details, entitlements_of(path))
            if not unreadable:
                problems += check_profile(name, bundle_id, profile)  # always: an empty profile fails every check of it
    fail_with(problems)
    print(f'{ipa.name}: both bundles are team {TEAM_ID}\'s, Apple Distribution signed, App Store profile, '
          f'version {args.version} build {args.build}.')


def command_upload(args):
    key, key_id, issuer = key_environment()
    ipa = Path(args.ipa).resolve()
    common = ['-f', ipa, '-t', 'ios', '--api-key', key_id, '--api-issuer', issuer]
    secret = (key_id, issuer)
    run(['xcrun', 'altool', '--validate-app', *common], secret=secret)
    if args.validate_only:
        print('Validated; not uploaded (--validate-only).')
        return
    run(['xcrun', 'altool', '--upload-app', *common], secret=secret)
    print('Uploaded. App Store Connect now processes the build (a few minutes), then it appears in TestFlight.')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('check').set_defaults(run=command_check)
    archive = commands.add_parser('archive')
    archive.add_argument('--version', required=True)
    archive.add_argument('--build', required=True)
    archive.add_argument('--output', required=True)
    archive.set_defaults(run=command_archive)
    export = commands.add_parser('export')
    export.add_argument('--archive', required=True)
    export.add_argument('--output', required=True)
    export.set_defaults(run=command_export)
    check_ipa = commands.add_parser('check-ipa')
    check_ipa.add_argument('--ipa', required=True)
    check_ipa.add_argument('--version', required=True)
    check_ipa.add_argument('--build', required=True)
    check_ipa.set_defaults(run=command_check_ipa)
    upload = commands.add_parser('upload')
    upload.add_argument('--ipa', required=True)
    upload.add_argument('--validate-only', action='store_true')
    upload.set_defaults(run=command_upload)
    args = parser.parse_args(argv)
    try:
        args.run(args)
    except ReleaseError as error:
        print(f'::error::{error}')
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
