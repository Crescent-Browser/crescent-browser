#!/usr/bin/env python3
"""Sign a copy of a built Crescent macOS app from the signing plan, then check it.

Runs the `codesign` commands of tools/release/sign_plan.py, innermost first,
each with its step's entitlements, hardened runtime and identifier, and stops at
the first one that fails. Then verifies the whole app with
`codesign --verify --deep --strict` and compares every signed item with the
plan: its identifier, the `runtime` flag, its entitlements (read back with
`codesign -d --entitlements`), and the kind of signature (ad-hoc only for the
identity `-`; otherwise the named authority, team and a secure timestamp).

Dry run by default: prints the exact commands. `--execute` signs. The original
build directory (a GN output folder, or anything under .cache/chromium/src) is
refused unless `--in-place` is passed: sign a copy (`cp -cR` clones on APFS).

The identity is `-` (ad-hoc, for local copies that are never released) or Crescent's one signing identity,
IDENTITY, with its team TEAM_ID: any other (another team's Developer ID, an Apple Development certificate, a
certificate hash, the right name without its team) is refused inside `apply`, before any `codesign` command is
built or run, whoever calls it (docs/signing.md). This tool reads no keychain, certificate or credential: the
protected release builder supplies the identity at run time. An ad-hoc signature carries no secure timestamp, so
`--timestamp` becomes `--timestamp=none` for `-` and no network is used.

The release builder also signs the disk image (`sign_image`: Apple asks for a signed image before it is notarized) and
reads the signature back (`check_image_signature`). Both take exactly the same identity and team as `apply`, refuse every
other one before any command exists, and refuse `-`: an image is signed with Crescent's identity or not at all.
"""
import argparse
import json
import plistlib
import re
import shlex
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sign_plan  # noqa: E402
from audit import Log  # noqa: E402

TOOL = 'sign-apply'
# The one Apple identity Crescent is signed with, and its team (docs/signing.md). A computer can hold other teams'
# identities and an Apple Development certificate; whatever the arguments say, no other one signs here.
IDENTITY = 'Developer ID Application: Minyu Gao (RKS6P2346W)'
TEAM_ID = 'RKS6P2346W'


class SignError(Exception):
    pass


def build_directory(app):
    """The compiler output folder holding `app`, or None. A folder is one when it
    (or one above it) holds GN's args.gn and build.ninja, or when the path runs
    through .cache/chromium/src."""
    path = Path(app).resolve()
    parts = path.parts
    for index in range(len(parts) - 2):
        if parts[index:index + 3] == ('.cache', 'chromium', 'src'):
            return Path(*parts[:index + 3])
    for parent in [path] + list(path.parents):
        if (parent / 'args.gn').is_file() and (parent / 'build.ninja').is_file():
            return parent
    return None


def check_identity(identity):
    if not identity or identity != identity.strip() or any(ch in identity for ch in '\r\n\0'):
        raise SignError('Pass the signing identity with --identity (`-` for ad-hoc).')
    return identity


def identity_problems(identity, team_id):
    """Why `identity` and `team_id` may not sign here: `-` (ad hoc, a local copy that is never released) or exactly IDENTITY
    with TEAM_ID. A certificate hash, another Developer ID, the Apple Development certificate and any other team's identity
    are refused."""
    if identity == '-':
        return []
    found = []
    if identity != IDENTITY:
        found.append(f'--identity {identity!r} is not Crescent\'s one signing identity, {IDENTITY!r}: no other Developer ID, '
                     'certificate hash or Apple Development certificate signs here (docs/signing.md)')
    if team_id != TEAM_ID:
        found.append(f'--team-id must be {TEAM_ID}, the team of that identity (got {team_id!r})')
    return found


def commands_for(app, steps, identity, entitlement_files):
    commands = sign_plan.codesign_commands(app, steps, identity, entitlement_files)
    if identity == '-':
        # Ad-hoc signatures cannot carry a secure timestamp; never ask Apple's server.
        commands = [['--timestamp=none' if part == '--timestamp' else part for part in command]
                    for command in commands]
    return commands


def bundle_identifier(path):
    """CFBundleIdentifier of a bundle (app-like or framework), else None."""
    if (path / 'Contents/Info.plist').is_file():
        return sign_plan.read_plist(path / 'Contents/Info.plist').get('CFBundleIdentifier')
    if (path / 'Resources/Info.plist').is_file():
        return sign_plan.read_plist(path / 'Resources/Info.plist').get('CFBundleIdentifier')
    return None


def parse_display(text):
    """`codesign -d --verbose=2` output as {key: value}; Authority may repeat."""
    fields = {'Authority': []}
    for line in text.splitlines():
        if '=' not in line:
            continue
        key, value = line.split('=', 1)
        if key == 'Authority':
            fields['Authority'].append(value)
        elif key == 'CodeDirectory v':
            match = re.search(r'flags=0x[0-9a-f]+\(([^)]*)\)', value)
            fields['flags'] = set(match.group(1).split(',')) if match and match.group(1) else set()
        else:
            fields.setdefault(key, value)
    return fields


def has_secure_timestamp(fields):
    """The signature (`parse_display` fields) carries a secure timestamp: a `Timestamp=` line with a value. An unstamped signature
    prints no such line (or an empty one, or a `none` marker), and none of those counts."""
    return fields.get('Timestamp', '').strip().lower() not in ('', 'none')


def check_item(app, step, identity, team_id, log, execute):
    """Problems (strings) found comparing one signed item with its plan step."""
    path = app.parent / step['path']
    display = log.run('inspect ' + step['role'], ['codesign', '-d', '--verbose=2', path], execute)
    entitled = log.run('entitlements ' + step['role'],
                       ['codesign', '-d', '--entitlements', '-', '--xml', path], execute)
    if not execute:
        return []
    problems = []
    if display.returncode:
        return [f'{step["path"]}: not signed ({display.stderr.strip()[-200:]})']
    fields = parse_display(display.stderr + display.stdout)
    want_id = step.get('identifier') or (bundle_identifier(path) if step['kind'] == 'bundle' else None)
    if want_id and fields.get('Identifier') != want_id:
        problems.append(f'{step["path"]}: identifier {fields.get("Identifier")!r}, plan wants {want_id!r}')
    if not fields.get('Identifier'):
        problems.append(f'{step["path"]}: no identifier')
    flags = fields.get('flags', set())
    if step['hardenedRuntime'] and 'runtime' not in flags:
        problems.append(f'{step["path"]}: hardened runtime flag missing (flags {sorted(flags)})')
    if 'linker-signed' in flags:
        problems.append(f'{step["path"]}: still only linker-signed')
    if identity == '-':
        if 'adhoc' not in flags or fields.get('Signature') != 'adhoc':
            problems.append(f'{step["path"]}: expected an ad-hoc signature')
    else:
        if 'adhoc' in flags or fields.get('Signature') == 'adhoc':
            problems.append(f'{step["path"]}: ad-hoc signature where {identity!r} was asked for')
        if not re.fullmatch(r'[0-9A-Fa-f]{40}', identity) and fields['Authority'][:1] != [identity]:
            problems.append(f'{step["path"]}: signed by {fields["Authority"][:1]}, not {identity!r}')
        if team_id and fields.get('TeamIdentifier') != team_id:
            problems.append(f'{step["path"]}: team {fields.get("TeamIdentifier")!r}, not {team_id!r}')
        if not has_secure_timestamp(fields):
            problems.append(f'{step["path"]}: no secure timestamp')
    if entitled.returncode:
        problems.append(f'{step["path"]}: could not read entitlements')
    else:
        xml = entitled.stdout.strip()
        try:
            got = plistlib.loads(xml.encode()) if xml else {}
        except (plistlib.InvalidFileException, ValueError):
            got = None
        want = {key: True for key in step['entitlements']}
        if got != want:
            problems.append(f'{step["path"]}: entitlements {got}, plan wants {want}')
    return problems


def apply(app, identity, *, execute=False, in_place=False, entitlements_dir=None, team_id=None,
          policy=None, log=None, verify_only=False, target=sign_plan.DEFAULT_TARGET):
    """Sign (or, dry, print) and verify `app`. Returns a report; raises SignError."""
    log = log or Log(TOOL)
    app = Path(app)
    identity = check_identity(identity)
    problems = identity_problems(identity, team_id)  # before anything else, and before any codesign command exists
    if problems:
        raise SignError('; '.join(problems))
    if app.is_symlink() or not app.is_dir():
        raise SignError(f'Not an app bundle: {app}')
    built = build_directory(app)
    if built is not None and not in_place:
        raise SignError(f'{app} is in the build directory {built}; sign a copy (cp -cR) or pass --in-place.')
    if execute and shutil.which('codesign') is None:
        raise SignError('codesign is not available (macOS only).')
    try:
        steps = sign_plan.plan(app, sign_plan.load_policy(policy) if policy else None, target)
        sign_plan.check_order(steps)
    except (ValueError, OSError, KeyError) as error:
        raise SignError(str(error))
    log.event('plan', 'ok', message=f'{len(steps)} steps, innermost first', app=str(app),
              identity=identity, inPlace=bool(built and in_place))
    temporary = None
    if entitlements_dir is None:
        temporary = Path(tempfile.mkdtemp(prefix='crescent-entitlements-'))
        entitlements_dir = temporary
    files = sign_plan.write_entitlements(steps, entitlements_dir)
    report = {'app': str(app), 'identity': identity, 'executed': execute, 'steps': [], 'problems': []}
    try:
        commands = commands_for(app, steps, identity, files)
        if not verify_only:
            for index, (step, command) in enumerate(zip(steps, commands), 1):
                result = log.run(f'sign {index}/{len(steps)} {step["role"]}', command, execute)
                report['steps'].append({'path': step['path'], 'command': shlex.join(command),
                                        'exitCode': None if result is None else result.returncode})
                if result is not None and result.returncode:
                    raise SignError(f'Signing stopped at step {index} ({step["path"]}): '
                                    + (result.stderr.strip() or f'exit {result.returncode}'))
        verified = log.run('verify app', ['codesign', '--verify', '--deep', '--strict', '--verbose=2', app], execute)
        if verified is not None and verified.returncode:
            report['problems'].append('codesign --verify --deep --strict failed: ' + verified.stderr.strip()[-500:])
        for step in steps:
            report['problems'] += check_item(app, step, identity, team_id, log, execute)
        if report['problems']:
            for problem in report['problems']:
                log.event('compare', 'failed', message=problem)
            raise SignError(f'{len(report["problems"])} signed item(s) differ from the plan.')
        log.event('compare', 'ok' if execute else 'dry-run',
                  message=(f'{len(steps)} items match the plan' if execute else 'nothing was signed'))
        return report
    finally:
        if temporary is not None:
            if execute:
                shutil.rmtree(temporary, ignore_errors=True)
            else:
                log.event('entitlements', 'kept', message=f'entitlement files for the printed commands: {temporary}')


def image_command(dmg, identity):
    """The one `codesign` command that signs a disk image: the identity and a secure timestamp. No hardened runtime and
    no entitlements (they are for code), and never `--force`: a signature already on an image is never replaced."""
    return ['codesign', '--timestamp', '--sign', identity, str(dmg)]


def image_signature(dmg, log):
    """What the code signature of a disk image says now: its `codesign -d --verbose=2` fields (`parse_display`), or None for an
    image with no signature at all. Anything else codesign cannot read is an error, not a reason to sign over it."""
    result = log.run('inspect image', ['codesign', '-d', '--verbose=2', dmg])
    text = result.stderr + result.stdout
    if result.returncode:
        if 'not signed at all' in text:
            return None
        raise SignError(f'{Path(dmg).name}: codesign cannot read its signature ({text.strip()[-200:]})')
    return parse_display(text)


def image_problems(fields, identity, team_id):
    """Why the signature of a disk image, as `image_signature` read it, is not Crescent's: another authority, another team, an ad
    hoc signature, or no secure timestamp. Apple notarizes an image only when it carries a Developer ID signature with one."""
    problems = []
    if fields.get('Signature') == 'adhoc' or 'adhoc' in fields.get('flags', set()):
        problems.append('an ad hoc signature')
    if fields['Authority'][:1] != [identity]:
        problems.append(f'signed by {fields["Authority"][:1]}, not {identity!r}')
    if fields.get('TeamIdentifier') != team_id:
        problems.append(f'team {fields.get("TeamIdentifier")!r}, not {team_id!r}')
    if not has_secure_timestamp(fields):
        problems.append('no secure timestamp')
    return problems


def pinned_image_identity(identity, team_id):
    """`identity` as the one that may sign or vouch for a disk image, or SignError: exactly IDENTITY with TEAM_ID, checked by the
    same code as `apply`, and never `-` (an ad hoc signature on an image is pointless: it is never notarized or staged)."""
    identity = check_identity(identity)
    problems = identity_problems(identity, team_id)
    if identity == '-':
        problems.append('a disk image is signed with Crescent\'s one signing identity or not at all (an ad hoc signature on an '
                        'image is never made)')
    if problems:
        raise SignError('; '.join(problems))
    return identity


def check_image_signature(dmg, identity, team_id, log=None, fields=None):
    """The disk image carries Crescent's signature: `codesign --verify --strict` passes, the first Authority is the one pinned
    identity, the team is its team and there is a secure timestamp. Returns the fields; raises SignError. Run after the image
    was signed and again, on the bytes that are to be shipped, once it has been stapled."""
    log = log or Log(TOOL)
    identity = pinned_image_identity(identity, team_id)  # before any codesign command, whoever calls
    dmg = Path(dmg)
    if shutil.which('codesign') is None:
        raise SignError('codesign is not available (macOS only).')
    if fields is None:
        fields = image_signature(dmg, log)
    if fields is None:
        raise SignError(f'{dmg.name} is not code-signed.')
    problems = image_problems(fields, identity, team_id)
    verified = log.run('verify image', ['codesign', '--verify', '--strict', '--verbose=2', dmg])
    if verified.returncode:
        problems.append('codesign --verify --strict failed: ' + (verified.stderr.strip() or verified.stdout.strip())[-300:])
    if problems:
        raise SignError(f'{dmg.name}: ' + '; '.join(problems))
    return fields


def sign_image(dmg, identity, *, team_id=None, execute=False, log=None):
    """Code-sign a disk image with Crescent's one identity before it is notarized (Apple asks for a signed image), and read the
    signature back. Dry, it only prints the command. An image that carries no signature is signed; one that already carries
    Crescent's is kept ('up-to-date'); one signed any other way (another authority or team, ad hoc, no timestamp, a signature
    that does not verify) is refused and never replaced: remove the image and make it again. The identity and team are checked
    first, before any command is built or run, whoever calls. Returns {'status': 'signed'|'up-to-date', ...}; raises SignError."""
    log = log or Log(TOOL)
    identity = pinned_image_identity(identity, team_id)
    dmg = Path(dmg)
    if dmg.suffix != '.dmg':
        raise SignError(f'Not a disk image file: {dmg}')
    if not execute:
        log.run('sign image', image_command(dmg, identity), execute=False)
        return {'dmg': str(dmg), 'executed': False}
    if dmg.is_symlink() or not dmg.is_file():
        raise SignError(f'Not a disk image file: {dmg}')
    if shutil.which('codesign') is None:
        raise SignError('codesign is not available (macOS only).')
    before = image_signature(dmg, log)
    if before is not None:
        try:
            check_image_signature(dmg, identity, team_id, log, before)
        except SignError as error:
            raise SignError(f'The disk image is already signed, and not as expected ({error}). A signature on an image is never '
                            'replaced: remove the image and run the dmg step again.')
        log.event('sign image', 'up-to-date', message=f'{dmg.name} already carries Crescent\'s signature')
        return {'dmg': str(dmg), 'executed': True, 'status': 'up-to-date'}
    result = log.run('sign image', image_command(dmg, identity))
    if result.returncode:
        raise SignError(f'Signing {dmg.name} failed: ' + (result.stderr.strip() or f'exit {result.returncode}')[-500:])
    check_image_signature(dmg, identity, team_id, log)
    log.event('sign image', 'signed', message=f'{dmg.name} is signed with {identity}')
    return {'dmg': str(dmg), 'executed': True, 'status': 'signed'}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=Path, help='a copy of a built Crescent Browser.app')
    parser.add_argument('--identity', required=True, help='`-` for ad-hoc, or the identity the protected builder signs with')
    parser.add_argument('--execute', action='store_true', help='sign (default: print the commands only)')
    parser.add_argument('--verify-only', action='store_true', help='do not sign; only verify against the plan')
    parser.add_argument('--in-place', action='store_true', help='allow signing inside the original build directory')
    parser.add_argument('--team-id', help='expected TeamIdentifier for a real identity')
    parser.add_argument('--entitlements-dir', type=Path)
    parser.add_argument('--policy', type=Path)
    parser.add_argument('--target', default=sign_plan.DEFAULT_TARGET, help='the release target the app was built for '
                        '(default: %(default)s)')
    parser.add_argument('--log', type=Path, help='append the audit log (JSON lines) here')
    parser.add_argument('--report', type=Path, help='write the JSON report here')
    args = parser.parse_args(argv)
    log = Log(TOOL, args.log)
    try:
        report = apply(args.app, args.identity, execute=args.execute or args.verify_only, in_place=args.in_place,
                       entitlements_dir=args.entitlements_dir, team_id=args.team_id, policy=args.policy, log=log,
                       verify_only=args.verify_only, target=args.target)
    except SignError as error:
        log.event('result', 'failed', message=str(error))
        return 1
    if args.report:
        args.report.write_text(json.dumps(report, indent=2) + '\n')
    log.event('result', 'ok', message='signed and verified' if args.execute else
              ('verified' if args.verify_only else 'dry run; nothing was signed'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
