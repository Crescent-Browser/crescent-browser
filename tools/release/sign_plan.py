#!/usr/bin/env python3
"""Plan, never perform, the code signing of a Crescent macOS app bundle.

Walks a built .app, finds every piece of code in it (nested apps, frameworks,
XPC services, extensions, libraries, executables), orders them innermost first
(a bundle is signed after everything inside it, the app last), and gives each
its hardened-runtime option, entitlements and, where the policy says so, signing
identifier from release/signing-policy.json. Code the policy does not name by
its place in the app, a library it does not list for the release target or a
listed one that is missing, an entitlement it does not allow, a framework with an
old version left in it, or a piece of code the plan would miss stops the plan:
signing the wrong thing, or leaving code unsigned, is how a signed build ends up
crashing every page or failing notarization.

This tool signs nothing and reads no keychain, credential or identity: the
protected release builder takes the plan (--json) or the commands it prints
(--entitlements-dir writes the entitlement files they use) and runs them with
its own identity. See docs/releases.md.
"""
import argparse
import fnmatch
import json
import plistlib
import re
import shlex
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
POLICY = ROOT / 'release/signing-policy.json'
# The one macOS release target Crescent builds (release-macos.yml); others need their own library list in the policy.
DEFAULT_TARGET = 'macos-arm64'
# Mach-O magic numbers (thin 32/64-bit either byte order, and fat archives).
MACHO = {b'\xfe\xed\xfa\xce', b'\xfe\xed\xfa\xcf', b'\xce\xfa\xed\xfe', b'\xcf\xfa\xed\xfe',
         b'\xca\xfe\xba\xbe', b'\xbe\xba\xfe\xca', b'\xca\xfe\xba\xbf', b'\xbf\xba\xfe\xca'}
# Folders that are bundles whatever their name's case; any other folder holding
# Contents/Info.plist is one too.
BUNDLE_SUFFIXES = ('.app', '.framework', '.xpc', '.appex', '.bundle', '.plugin', '.systemextension',
                   '.qlgenerator', '.mdimporter', '.saver', '.kext', '.driver')


def load_policy(path=POLICY):
    policy = json.loads(Path(path).read_text())
    if policy.get('hardenedRuntime') is not True:
        raise ValueError('The policy must sign with the hardened runtime: notarization refuses anything else.')
    allowed = set(policy['allowedEntitlements'])
    never = set(policy['neverEntitled'])
    if allowed & never:
        raise ValueError('Policy allows an entitlement it also forbids: ' + ', '.join(sorted(allowed & never)))
    libraries = policy['libraries']
    entitlement_sets = [policy['mainApp']['entitlements'], libraries['entitlements']]
    entitlement_sets += [r['entitlements'] for r in policy['rules']]
    for entitlements in entitlement_sets:
        for key in entitlements:
            if key in never or key not in allowed:
                raise ValueError('Entitlement not allowed by the policy: ' + key)
    for path in [rule['path'] for rule in policy['rules']] + [libraries['folder']]:
        if any(ch in path for ch in '[]?') or path.startswith('/') or '..' in path.split('/') or '*' in path.split('/')[-1]:
            raise ValueError('A rule path may only use `*` for one folder name, never for what is signed: ' + path)
    for target, names in libraries['targets'].items():
        if not names or len(set(names)) != len(names) or \
                not all(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._+-]*\.dylib', name) for name in names):
            raise ValueError(f'The libraries of {target} are a list of distinct .dylib file names: {names}')
    return policy


def library_rules(policy, target):
    """One rule for each library the policy lists for `target`."""
    libraries = policy['libraries']
    if target not in libraries['targets']:
        raise ValueError(f'The signing policy lists no libraries for {target}: add them to release/signing-policy.json '
                         'from a real build of that target.')
    return [{'path': libraries['folder'] + '/' + name, 'role': libraries['role'], 'entitlements': libraries['entitlements']}
            for name in libraries['targets'][target]]


def is_macho(path):
    try:
        with path.open('rb') as stream:
            return stream.read(4) in MACHO
    except OSError:
        return False


def is_bundle(path):
    """A folder that is a bundle: a known bundle suffix (any case), or one holding
    Contents/Info.plist."""
    return path.is_dir() and not path.is_symlink() and (
        path.suffix.lower() in BUNDLE_SUFFIXES or (path / 'Contents/Info.plist').is_file())


def discover(app):
    """Every piece of code under `app` (real files only; links are never followed),
    as (path, kind) with kind 'bundle' or 'macho'. The app itself is included."""
    app = Path(app)
    if app.suffix.lower() != '.app' or not app.is_dir() or app.is_symlink():
        raise ValueError('Not an app bundle: ' + str(app))
    found = [(app, 'bundle')]
    for path in sorted(app.rglob('*')):
        if path.is_symlink():
            continue
        if is_bundle(path):
            found.append((path, 'bundle'))
        elif path.is_file() and is_macho(path):
            found.append((path, 'macho'))
    return found


def order(items):
    """Innermost first: what is deeper is signed before what holds it; ties by
    path so the plan is the same every time."""
    return sorted(items, key=lambda item: (-len(item[0].parts), str(item[0])))


def path_matches(pattern, relative):
    """Whether `relative` (a path from the app's folder) matches `pattern`, segment by
    segment: no `*` ever crosses a folder."""
    want, have = pattern.split('/'), relative.split('/')
    return len(want) == len(have) and all(fnmatch.fnmatchcase(h, w) for w, h in zip(want, have))


def rule_for(path, app, rules):
    relative = path.relative_to(app).as_posix()
    for rule in rules:
        if path_matches(rule['path'], relative):
            return rule
    return None


def read_plist(path):
    try:
        return plistlib.loads(path.read_bytes())
    except (OSError, plistlib.InvalidFileException, ValueError):
        return {}


def bundle_executable(bundle):
    """The path of a bundle's own executable (signed with the bundle), or None when it
    names none. App-like bundles: Contents/MacOS/<CFBundleExecutable>; a
    framework: Versions/<Current>/<CFBundleExecutable>."""
    if (bundle / 'Contents/Info.plist').is_file():
        name = read_plist(bundle / 'Contents/Info.plist').get('CFBundleExecutable')
        return bundle / 'Contents/MacOS' / name if name else None
    current = bundle / 'Versions/Current'
    if current.is_symlink():
        version = (bundle / 'Versions' / current.readlink()) if current.readlink().parts else None
        name = read_plist(version / 'Resources/Info.plist').get('CFBundleExecutable') if version else None
        return version / name if name else None
    return None


def check_frameworks(app):
    """A framework's `Versions` holds `Current` and what it points at, nothing else:
    signing the framework signs only the current version, so an old one left in
    it would ship unsigned."""
    for framework in sorted(app.rglob('*')):
        versions = framework / 'Versions'
        if framework.is_symlink() or framework.suffix.lower() != '.framework' or not versions.is_dir():
            continue
        current = versions / 'Current'
        target = current.readlink().name if current.is_symlink() else None
        extra = sorted(p.name for p in versions.iterdir() if p.name not in ('Current', target))
        if extra:
            raise ValueError(f'{framework.relative_to(app.parent)} holds old versions that signing the framework '
                             f'would leave unsigned: {", ".join(extra)}')


def plan(app, policy=None, target=DEFAULT_TARGET):
    """The signing steps for `app`, a build of the release target `target`, innermost
    first. Raises ValueError for code the policy doesn't name by its place (a library:
    by its name for that target), a listed library the app does not hold, or an old
    framework version."""
    policy = policy or load_policy()
    libraries = library_rules(policy, target)
    rules = policy['rules'] + libraries
    app = Path(app)
    check_frameworks(app)
    bundle_id = read_plist(app / 'Contents/Info.plist').get('CFBundleIdentifier', '')
    steps = []
    unknown = []
    signed = set()  # the paths of the library rules a Mach-O file matched
    for path, kind in order(discover(app)):
        relative = path.relative_to(app.parent)
        identifier = None
        if path == app:
            role, entitlements = policy['mainApp']['role'], policy['mainApp']['entitlements']
        else:
            rule = rule_for(path, app, rules)
            if rule in libraries:
                if kind == 'macho':
                    signed.add(rule['path'])
                else:
                    rule = None  # a bundle under a library's name is not that library
            if rule is None:
                # A bundle's own executable is signed with the bundle: only that exact file.
                if kind == 'macho':
                    holder = next((p for p in path.parents if p != app.parent and is_bundle(p)), None)
                    if holder is not None and bundle_executable(holder) == path:
                        continue
                unknown.append(str(relative))
                continue
            role, entitlements = rule['role'], rule['entitlements']
            if rule.get('identifier'):
                if not bundle_id:
                    raise ValueError('The app names no CFBundleIdentifier for ' + rule['identifier'])
                identifier = rule['identifier'].replace('{bundleId}', bundle_id)
        step = {'path': str(relative), 'kind': kind, 'role': role,
                'entitlements': list(entitlements), 'hardenedRuntime': policy['hardenedRuntime']}
        if identifier:
            step['identifier'] = identifier
        steps.append(step)
    if unknown:
        raise ValueError('Code the signing policy does not name at that place (add it to release/signing-policy.json '
                         'on purpose):\n  ' + '\n  '.join(unknown))
    missing = [rule['path'] for rule in libraries if rule['path'] not in signed]
    if missing:
        raise ValueError(f'The app does not hold libraries the signing policy lists for {target} (change '
                         'release/signing-policy.json on purpose if the build no longer makes them):\n  '
                         + '\n  '.join(missing))
    return steps


def write_entitlements(steps, directory):
    """One entitlements file per role that has any, in `directory`; returns {role: path}."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    files = {}
    for step in steps:
        if step['entitlements'] and step['role'] not in files:
            path = directory / (step['role'] + '.entitlements.plist')
            path.write_bytes(plistlib.dumps({key: True for key in step['entitlements']}))
            files[step['role']] = str(path)
    return files


def codesign_commands(app, steps, identity, entitlements):
    """The `codesign` argument lists a builder would run, in order. `identity` is
    whatever the builder's protected environment signs with; it is only placed
    in the argument lists, never read or checked here. `entitlements` maps a role
    to its entitlements file (write_entitlements)."""
    commands = []
    for step in steps:
        command = ['codesign', '--force', '--timestamp', '--sign', identity]
        if step['hardenedRuntime']:
            command += ['--options', 'runtime']
        if step.get('identifier'):
            command += ['--identifier', step['identifier']]
        if step['entitlements']:
            command += ['--entitlements', entitlements[step['role']]]
        command.append(str(Path(app).parent / step['path']))
        commands.append(command)
    return commands


def check_order(steps):
    """Raises ValueError unless every step comes after everything inside it."""
    for index, step in enumerate(steps):
        holder = Path(step['path'])
        for later in steps[index + 1:]:
            if holder in Path(later['path']).parents:
                raise ValueError(step['path'] + ' is signed before ' + later['path'] + ', which is inside it.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path, help='a built Crescent Browser.app')
    parser.add_argument('--target', default=DEFAULT_TARGET, help='the release target the app was built for: its library '
                        'list in the policy applies (default: %(default)s)')
    parser.add_argument('--json', action='store_true', help='print the plan as JSON (the builder\'s interface)')
    parser.add_argument('--identity', default='<signing identity>', help='shown in the commands only')
    parser.add_argument('--entitlements-dir', type=Path,
                        help='write the entitlement files here and print runnable commands that use them')
    args = parser.parse_args()
    try:
        steps = plan(args.app, target=args.target)
        check_order(steps)
    except (ValueError, OSError, KeyError) as error:
        sys.exit(str(error))
    if args.json:
        print(json.dumps(steps, indent=2))
    elif args.entitlements_dir is None:
        sys.exit(f'{len(steps)} steps, innermost first; pass --json for the plan or --entitlements-dir for commands. '
                 'Nothing was signed.')
    else:
        files = write_entitlements(steps, args.entitlements_dir)
        for command in codesign_commands(args.app, steps, args.identity, files):
            print(shlex.join(command))
        print(f'{len(steps)} steps, innermost first; nothing was signed.', file=sys.stderr)
