"""Does the keychain recognise the next build of a signed Crescent app as the same app?

When macOS asks "Crescent Browser wants to use your confidential information stored in
"... Safe Storage"" and the person clicks Always Allow, the keychain remembers the app by
its *designated requirement*. An ad-hoc signature's requirement is that one build's code
hash (`cdhash H"..."`), so every new build is a stranger and asks for the login password
again. A signature by a certificate gets a requirement that names the bundle ID and the
certificate (for Developer ID, its team), so every later build signed the same way is the
same app to the keychain and is let in without asking.

Used by tools/package-macos-dev.py (development and QA apps signed with the Crescent team's
identity), tools/install-qa-app.py, and tools/release/verify.py (a release must keep the
keychain access of the one before it). This module never reads a private key or a password:
it reads public certificates, a keychain's locked/unlocked state and `codesign` output.
"""
import ctypes
import ctypes.util
import re
import subprocess
from pathlib import Path

from sign_apply import parse_display  # noqa: E402  (tools/release is on sys.path)

TEAM = re.compile(r'[A-Z0-9]{10}')


class IdentityError(ValueError):
    pass


def designated_requirement(text):
    """The requirement in `codesign -d -r-` output, or None."""
    for line in text.splitlines():
        line = line.strip().removeprefix('#').strip()
        if line.startswith('designated =>'):
            return line.removeprefix('designated =>').strip()
    return None


_TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[()]|[^\s()"]+')
_UNQUOTE = r'"?([^"]*)"?'


def clauses(requirement):
    """The requirement's top-level `and` clauses (comments removed), or None when its top level
    has an `or` (then no single clause has to hold, and this check does not try to evaluate it)."""
    text = re.sub(r'/\*.*?\*/', ' ', requirement, flags=re.DOTALL)
    found, current, depth = [], [], 0
    for token in _TOKEN.findall(text):
        depth += (token == '(') - (token == ')')
        if depth == 0 and token == 'or':
            return None
        if depth == 0 and token == 'and':
            found.append(' '.join(current))
            current = []
        else:
            current.append(token)
    found.append(' '.join(current))
    return [clause for clause in found if clause]


def requirement_problems(text, bundle_id, team, *, team_in_requirement=True, certificate_name=None):
    """Why the keychain would not recognise the next build signed like this one ([] if it would).

    `text` is `codesign -d -r-` output. Every top-level clause must be one the next build signed
    the same way meets: `anchor apple generic`, `identifier "<bundle_id>"`, a certificate field
    that exists (`certificate 1[field.…]`), and the team, `certificate leaf[subject.OU] = <team>`
    (codesign's own requirement for a Developer ID signature). `team_in_requirement=False` also
    accepts `certificate leaf[subject.CN] = "<certificate_name>"` (an Apple Development
    certificate's requirement) when that is the signer's own certificate; the caller then checks
    the team from `codesign -dv`. Anything else (an `or` at the top level, a group, another
    clause) is refused rather than guessed at.
    """
    requirement = designated_requirement(text)
    if requirement is None:
        return ['no designated requirement (is it signed?)']
    if re.search(r'\bcdhash\b', re.sub(r'/\*.*?\*/', ' ', requirement, flags=re.DOTALL)):
        return ['the requirement is this build\'s own code hash, so every new build is a new app '
                'to the keychain (ad-hoc signature)']
    parts = clauses(requirement)
    if parts is None:
        return ['the requirement has an "or" at its top level; only codesign\'s own form is checked']
    problems = []
    identifiers, teams, names = [], [], []
    for clause in parts:
        if match := re.fullmatch(r'identifier ' + _UNQUOTE, clause):
            identifiers.append(match.group(1))
        elif match := re.fullmatch(r'certificate leaf\[subject\.OU\] = ' + _UNQUOTE, clause):
            teams.append(match.group(1))
        elif match := re.fullmatch(r'certificate leaf\[subject\.CN\] = ' + _UNQUOTE, clause):
            names.append(match.group(1))
        elif clause != 'anchor apple generic' and not re.fullmatch(r'certificate (leaf|root|\d+)\[field\.[0-9.]+\]', clause):
            problems.append(f'the requirement has a clause the next build may not meet: {clause}')
    if 'anchor apple generic' not in parts:
        problems.append('the requirement does not need a certificate issued through Apple (anchor apple generic)')
    if identifiers != [bundle_id]:
        problems.append(f'the requirement does not name the bundle ID {bundle_id} (it names {identifiers or "none"})')
    signer_certificate = not team_in_requirement and certificate_name and names == [certificate_name] and not teams
    if teams != [team] and not signer_certificate:
        problems.append(f'the requirement does not name the team {team}'
                        + (f' (it names {", ".join(teams + names)})' if teams or names else ''))
    if teams == [team] and names:
        problems.append(f'the requirement also names a certificate: {", ".join(names)}')
    return problems


def signer(text):
    """{'adhoc', 'team', 'authority'} from `codesign -dv --verbose=2` output."""
    fields = parse_display(text)
    adhoc = fields.get('Signature') == 'adhoc' or 'adhoc' in fields.get('flags', set())
    team = fields.get('TeamIdentifier')
    return {'adhoc': adhoc, 'team': None if team in (None, 'not set') else team,
            'authority': (fields['Authority'] or [None])[0]}


def certificate_names(subject):
    """{'CN', 'OU'} from `openssl x509 -noout -subject` (either `a=b, c=d` or `/a=b/c=d`)."""
    text = subject.strip().removeprefix('subject=').strip()
    parts = re.split(r',\s*(?=[A-Za-z.0-9]+\s*=)|/(?=[A-Za-z.0-9]+=)', text)
    names = {}
    for part in parts:
        if '=' in part:
            key, value = part.split('=', 1)
            names.setdefault(key.strip(), value.strip())
    return {'CN': names.get('CN'), 'OU': names.get('OU')}


def identities(find_identity_output):
    """Names of the valid code-signing identities `security find-identity -v -p codesigning` lists."""
    return re.findall(r'^\s*\d+\)\s+[0-9A-F]{40}\s+"(.+)"\s*$', find_identity_output, re.MULTILINE)


def keychain_unlocked(path):
    """True/False for the keychain file's lock state; None when it can't be read. Never prompts."""
    library = ctypes.util.find_library('Security')
    if not library:
        return None
    security = ctypes.CDLL(library)
    reference = ctypes.c_void_p()
    if security.SecKeychainOpen(str(path).encode(), ctypes.byref(reference)) != 0:
        return None
    status = ctypes.c_uint32()
    try:
        if security.SecKeychainGetStatus(reference, ctypes.byref(status)) != 0:
            return None
        return bool(status.value & 1)  # kSecUnlockStateStatus
    finally:
        ctypes.CDLL(ctypes.util.find_library('CoreFoundation')).CFRelease(reference)


def _run(*args, input=None):
    return subprocess.run(list(args), input=input, capture_output=True, text=True)


def find_identity(name, team, *, run=_run, unlocked=keychain_unlocked):
    """{'name', 'team', 'keychain'} for a code-signing identity named in full, or IdentityError.

    Checks, before anything is signed: the team is a team ID; exactly one keychain on the
    user's search list holds a valid identity with exactly this name; that identity's
    certificate belongs to `team` (its subject OU), so another team's identity is refused
    even when someone passes its name; and that keychain is unlocked, so `codesign` will not
    stop to ask for its password (the person unlocks it, never this tool).
    """
    if not TEAM.fullmatch(team or ''):
        raise IdentityError(f'--team-id must be a 10-character Apple team ID, not {team!r}')
    if not name or name == '-' or re.fullmatch(r'[0-9A-Fa-f]{40}', name):
        raise IdentityError('Name the signing identity in full, e.g. "Developer ID Application: <name> (<team>)" '
                            '(docs/signing.md); ad hoc and certificate hashes are not accepted here.')
    listed = run('security', 'list-keychains', '-d', 'user')
    keychains = [line.strip().strip('"') for line in listed.stdout.splitlines() if line.strip()]
    holders = [keychain for keychain in keychains
               if name in identities(run('security', 'find-identity', '-v', '-p', 'codesigning', keychain).stdout)]
    if not holders:
        raise IdentityError(f'No valid code-signing identity named {name!r} in {", ".join(keychains) or "any keychain"}.')
    if len(holders) > 1:
        raise IdentityError(f'{name!r} is in more than one keychain ({", ".join(holders)}); keep one.')
    keychain = holders[0]
    found = run('security', 'find-certificate', '-a', '-c', name, '-p', keychain).stdout
    teams = set()
    for pem in re.findall(r'-----BEGIN CERTIFICATE-----.+?-----END CERTIFICATE-----', found, re.DOTALL):
        names = certificate_names(run('openssl', 'x509', '-noout', '-subject', input=pem).stdout)
        if names['CN'] == name:
            teams.add(names['OU'])
    if teams != {team}:
        raise IdentityError(f'{name!r} belongs to team {", ".join(sorted(str(t) for t in teams)) or "unknown"}, '
                            f'not {team}: refusing to sign with another team\'s identity.')
    state = unlocked(keychain)
    if state is not True:
        raise IdentityError(f'The keychain holding {name!r} is {"locked" if state is False else "unreadable"}: '
                            f'{keychain}. Unlock it yourself (security unlock-keychain {keychain}) and run '
                            'this again; this tool never asks for or takes its password.')
    return {'name': name, 'team': team, 'keychain': keychain}


def signer_problems(bundle, identity, *, run=_run):
    """Problems with who signed `bundle`, against `identity` (from find_identity); [] when right."""
    display = run('codesign', '-dv', '--verbose=2', str(bundle))
    who = signer(display.stdout + display.stderr)
    problems = []
    if who['adhoc']:
        problems.append(f'{Path(bundle).name}: ad-hoc signature')
    if who['team'] != identity['team']:
        problems.append(f'{Path(bundle).name}: team {who["team"]}, not {identity["team"]}')
    if who['authority'] != identity['name']:
        problems.append(f'{Path(bundle).name}: signed by {who["authority"]!r}, not {identity["name"]!r}')
    return problems


def signed_problems(app, bundle_id, identity, *, team_in_requirement=False, run=_run):
    """signer_problems for the app, plus whether the keychain will know its next build."""
    problems = signer_problems(app, identity, run=run)
    requirement = run('codesign', '-d', '-r-', str(app))
    problems += [f'{Path(app).name}: {p}' for p in requirement_problems(
        requirement.stdout + requirement.stderr, bundle_id, identity['team'], team_in_requirement=team_in_requirement,
        certificate_name=identity['name'])]
    return problems
