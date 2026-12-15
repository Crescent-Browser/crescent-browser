#!/usr/bin/env python3
"""Notarize and staple a Crescent disk image: the protected release builder's runner.

Runs `xcrun notarytool submit <dmg> --wait`, reads its JSON result, fetches the
notarization log (always; on failure its issues are shown), then
`xcrun stapler staple` and `xcrun stapler validate`. An image that already
validates as stapled is not submitted again. A submission that is still in
progress when the wait times out can be resumed with `--submission-id`.

Credentials are never read here; notarytool reads them in the protected
builder. They are given as one of:
  --keychain-profile NAME          (or CRESCENT_NOTARY_KEYCHAIN_PROFILE)
  CRESCENT_NOTARY_API_KEY_PATH + CRESCENT_NOTARY_API_KEY_ID + CRESCENT_NOTARY_API_ISSUER
                                   (an App Store Connect API key file and its ids)
An Apple ID password is deliberately not accepted: it would sit in the process
list. The values are redacted from everything this tool prints or logs,
including what xcrun prints.

Dry run by default (prints redacted commands); `--execute` runs them.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from audit import Log, REDACTED  # noqa: E402

TOOL = 'notarize'
PROFILE_ENV = 'CRESCENT_NOTARY_KEYCHAIN_PROFILE'
KEY_ENV = ('CRESCENT_NOTARY_API_KEY_PATH', 'CRESCENT_NOTARY_API_KEY_ID', 'CRESCENT_NOTARY_API_ISSUER')
CREDENTIAL_ENV = (PROFILE_ENV,) + KEY_ENV


class NotarizeError(Exception):
    pass


def credentials(profile=None, environ=None):
    """The notarytool credential arguments, or None when none are configured.
    Raises for a partial or doubled configuration."""
    environ = os.environ if environ is None else environ
    profile = profile or environ.get(PROFILE_ENV, '').strip() or None
    key = [environ.get(name, '').strip() for name in KEY_ENV]
    if any(key) and not all(key):
        missing = [name for name, value in zip(KEY_ENV, key) if not value]
        raise NotarizeError('Incomplete API key credential; also set ' + ', '.join(missing))
    if profile and any(key):
        raise NotarizeError('Give either a keychain profile or an API key, not both.')
    if profile:
        return ['--keychain-profile', profile]
    if all(key):
        return ['--key', key[0], '--key-id', key[1], '--issuer', key[2]]
    return None


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(chunk)
    return value.hexdigest()


def parse_json(text):
    """The last JSON object in notarytool's output, or None."""
    text = (text or '').strip()
    for start in [i for i, ch in enumerate(text) if ch == '{']:
        try:
            value = json.loads(text[start:])
            if isinstance(value, dict):
                return value
        except ValueError:
            continue
    return None


def wait_argv(dmg, submission_id, timeout, creds):
    if submission_id:
        return ['xcrun', 'notarytool', 'wait', submission_id, '--timeout', timeout, '--output-format', 'json', *creds]
    return ['xcrun', 'notarytool', 'submit', dmg, '--wait', '--timeout', timeout, '--output-format', 'json', *creds]


def fetch_log(log, submission, creds, log_dir):
    Path(log_dir).mkdir(parents=True, exist_ok=True)
    path = Path(log_dir) / f'notarization-{submission}.json'
    result = log.run('fetch log', ['xcrun', 'notarytool', 'log', submission, *creds, path])
    if result.returncode or not path.is_file():
        log.event('fetch log', 'failed', message='could not fetch the notarization log')
        return None, []
    text = log.redact(path.read_text())
    path.write_text(text)
    issues = (parse_json(text) or {}).get('issues') or []
    for issue in issues[:50]:
        log.event('issue', str(issue.get('severity', 'issue')),
                  message=f'{issue.get("path", "")}: {issue.get("message", "")}')
    return path, issues


def notarize(dmg, *, profile=None, execute=False, timeout='2h', submission_id=None, log_dir=None, log=None,
             environ=None):
    """Notarize and staple `dmg` (or print the commands). Returns facts; raises NotarizeError."""
    log = log or Log(TOOL)
    dmg = Path(dmg)
    if not re.fullmatch(r'[1-9]\d{0,4}[smh]', timeout):
        raise NotarizeError('--timeout is a duration such as 30m or 2h.')
    if submission_id is not None and not re.fullmatch(r'[0-9a-fA-F-]{36}', submission_id):
        raise NotarizeError('--submission-id is a notarytool submission UUID.')
    environ = os.environ if environ is None else environ
    for name in CREDENTIAL_ENV:
        log.secret(environ.get(name, '').strip())
    log.secret(profile)
    creds = credentials(profile, environ)
    for value in creds or []:
        if not value.startswith('--'):
            log.secret(value)
    if dmg.suffix != '.dmg' or (execute and (dmg.is_symlink() or not dmg.is_file())):
        raise NotarizeError(f'Not a disk image file: {dmg}')
    log_dir = Path(log_dir) if log_dir else dmg.parent
    shown = creds or ['<credentials: not configured>']
    if not execute:
        for argv in (['xcrun', 'stapler', 'validate', dmg], wait_argv(dmg, submission_id, timeout, shown),
                     ['xcrun', 'notarytool', 'log', '<submission id>', *shown, log_dir / 'notarization-<id>.json'],
                     ['xcrun', 'stapler', 'staple', dmg], ['xcrun', 'stapler', 'validate', dmg]):
            log.run('notarize', argv, execute=False)
        if creds is None:
            log.event('credentials', 'missing', message='an --execute run needs --keychain-profile or '
                      + ' + '.join(KEY_ENV))
        return {'dmg': str(dmg), 'executed': False}
    if creds is None:
        raise NotarizeError('No notarization credential: pass --keychain-profile NAME or set '
                            + PROFILE_ENV + ' (or ' + ' + '.join(KEY_ENV) + ').')
    if shutil.which('xcrun', path=(environ or os.environ).get('PATH')) is None:
        raise NotarizeError('xcrun is not available (macOS only).')
    log.event('input', 'ok', message=str(dmg), sha256=digest(dmg), xcrun=shutil.which('xcrun'))
    already = log.run('stapler validate (before)', ['xcrun', 'stapler', 'validate', dmg])
    if already.returncode == 0:
        log.event('result', 'up-to-date', message='already notarized and stapled; not submitted again')
        return {'dmg': str(dmg), 'executed': True, 'status': 'Accepted', 'reused': True, 'sha256': digest(dmg)}
    seconds = int(timeout[:-1]) * {'s': 1, 'm': 60, 'h': 3600}[timeout[-1]]
    try:
        result = log.run('wait' if submission_id else 'submit', wait_argv(dmg, submission_id, timeout, creds),
                         timeout=seconds + 600)
    except subprocess.TimeoutExpired:
        raise NotarizeError('notarytool did not return.')
    answer = parse_json(result.stdout) or parse_json(result.stderr)
    if not answer or not answer.get('id'):
        raise NotarizeError('notarytool gave no submission result (network or service error): '
                            + log.redact((result.stderr or result.stdout).strip()[-300:]))
    submission = str(answer['id'])
    if not re.fullmatch(r'[0-9a-fA-F-]{36}', submission):
        raise NotarizeError('notarytool returned an unexpected submission id.')
    status = str(answer.get('status', ''))
    log.event('status', status or 'unknown', message=log.redact(answer.get('message', '')), submission=submission)
    if status == 'In Progress' or (result.returncode and not status):
        raise NotarizeError(f'Submission {submission} is still in progress after {timeout}; resume with '
                            f'--submission-id {submission}.')
    log_path, issues = fetch_log(log, submission, creds, log_dir)
    if status != 'Accepted' or result.returncode:
        raise NotarizeError(f'Notarization {status or "failed"} for submission {submission}; '
                            f'{len(issues)} issue(s), log: {log_path or "not fetched"}')
    staple = log.run('staple', ['xcrun', 'stapler', 'staple', dmg])
    if staple.returncode:
        raise NotarizeError('stapler staple failed: ' + log.redact(staple.stderr.strip()[-300:]))
    validate = log.run('stapler validate', ['xcrun', 'stapler', 'validate', dmg])
    if validate.returncode:
        raise NotarizeError('stapler validate failed after stapling: ' + log.redact(validate.stderr.strip()[-300:]))
    facts = {'dmg': str(dmg), 'executed': True, 'status': status, 'submission': submission,
             'log': str(log_path) if log_path else None, 'issues': len(issues), 'sha256': digest(dmg), 'reused': False}
    log.event('result', 'ok', message='notarized and stapled', sha256=facts['sha256'], submission=submission)
    return facts


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('dmg', type=Path)
    parser.add_argument('--keychain-profile', metavar='NAME', help='notarytool keychain profile in the protected builder')
    parser.add_argument('--execute', action='store_true')
    parser.add_argument('--timeout', default='2h', help='how long notarytool waits (e.g. 30m, 2h)')
    parser.add_argument('--submission-id', help='resume waiting for an earlier submission')
    parser.add_argument('--log-dir', type=Path, help='where the notarization log is saved (default: beside the image)')
    parser.add_argument('--log', type=Path)
    args = parser.parse_args(argv)
    log = Log(TOOL, args.log)
    log.secret(args.keychain_profile)
    try:
        facts = notarize(args.dmg, profile=args.keychain_profile, execute=args.execute, timeout=args.timeout,
                         submission_id=args.submission_id, log_dir=args.log_dir, log=log)
    except (NotarizeError, OSError) as error:
        log.event('result', 'failed', message=str(error))
        return 1
    print(log.redact(json.dumps(facts, indent=2)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
