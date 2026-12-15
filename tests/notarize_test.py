"""Notarization runner tests against a fake `xcrun` first on PATH; Apple is never contacted.

The fake records its calls, prints its own arguments to stderr (as a chatty tool
might) and puts the credential into the notarization log, so the tests can show
that no credential reaches anything notarize.py prints or writes."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/release/notarize.py'
SUBMISSION = '2f0c3c1e-5b1a-4f39-9d7e-0a1b2c3d4e5f'
PROFILE = 'secret-profile-7f3a91'
KEY = {'CRESCENT_NOTARY_API_KEY_PATH': '/protected/AuthKey_SECRETKEYID9.p8',
       'CRESCENT_NOTARY_API_KEY_ID': 'SECRETKEYID9', 'CRESCENT_NOTARY_API_ISSUER': 'issuer-0b9d-secret'}

FAKE = textwrap.dedent('''\
    #!{python}
    import json, os, sys
    from pathlib import Path
    state = Path(os.environ['FAKE_XCRUN_STATE'])
    scenario = os.environ.get('FAKE_XCRUN_SCENARIO', 'accepted')
    args = sys.argv[1:]
    with (state / 'calls.jsonl').open('a') as stream:
        stream.write(json.dumps(args) + '\\n')
    sys.stderr.write('fake xcrun called with: ' + ' '.join(args) + '\\n')
    tool, command = args[0], args[1]
    stapled = state / 'stapled'
    if tool == 'stapler':
        if command == 'validate':
            sys.exit(0 if stapled.exists() and scenario != 'validate-fails' else 65)
        if command == 'staple':
            if scenario == 'stapler-fails':
                sys.stderr.write('CloudKit query for Crescent.dmg failed due to "Record not found".\\n')
                sys.exit(65)
            stapled.write_text('yes')
            with open(args[2], 'ab') as image:
                image.write(b'stapled-ticket')
            sys.exit(0)
    if tool == 'notarytool':
        if command in ('submit', 'wait'):
            if scenario == 'network':
                sys.stderr.write('Error: HTTP status code: -1009. The Internet connection appears to be offline.\\n')
                sys.exit(1)
            status = {{'invalid': 'Invalid', 'in-progress': 'In Progress'}}.get(scenario, 'Accepted')
            print(json.dumps({{'id': '{submission}', 'status': status, 'message': 'Processing complete'}}))
            sys.exit(1 if status == 'In Progress' else 0)
        if command == 'log':
            issues = [] if scenario != 'invalid' else [
                {{'severity': 'error', 'path': 'Crescent.dmg/Crescent Browser.app/Contents/MacOS/Crescent Browser',
                  'message': 'The signature does not include a secure timestamp.'}}]
            secret = ' '.join(a for a in args if not a.startswith('--'))
            Path(args[-1]).write_text(json.dumps({{'status': 'Invalid' if issues else 'Accepted', 'issues': issues,
                                                   'echo': secret}}))
            sys.exit(0)
    sys.exit(64)
''')


class Notarize(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        self.state = self.root / 'state'
        self.state.mkdir()
        fake = self.bin / 'xcrun'
        fake.write_text(FAKE.format(python=sys.executable, submission=SUBMISSION))
        fake.chmod(0o755)
        self.dmg = self.root / 'Crescent-0.1.0-arm64.dmg'
        self.dmg.write_bytes(b'not a real disk image')
        self.path = str(self.bin) + os.pathsep + '/usr/bin' + os.pathsep + '/bin'
        # Never let a test reach the real xcrun.
        self.assertEqual(shutil.which('xcrun', path=self.path), str(fake))

    def tearDown(self):
        self.temp.cleanup()

    def run_tool(self, *args, scenario='accepted', env=None):
        environment = {key: value for key, value in os.environ.items() if not key.startswith('CRESCENT_NOTARY_')}
        environment.update({'PATH': self.path, 'FAKE_XCRUN_STATE': str(self.state),
                            'FAKE_XCRUN_SCENARIO': scenario, **(env or {})})
        log = self.root / 'audit.jsonl'
        result = subprocess.run([sys.executable, '-B', str(TOOL), str(self.dmg), '--log', str(log),
                                 '--log-dir', str(self.root / 'logs'), *args],
                                capture_output=True, text=True, env=environment)
        written = log.read_text() if log.exists() else ''
        for path in (self.root / 'logs').glob('*') if (self.root / 'logs').exists() else []:
            written += path.read_text()
        for secret in [PROFILE, *KEY.values()]:
            self.assertNotIn(secret, result.stdout + result.stderr + written, 'a credential leaked')
        return result

    def calls(self):
        path = self.state / 'calls.jsonl'
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def commands(self):
        return [' '.join(call[:2]) for call in self.calls()]

    def test_accepted_submits_waits_fetches_the_log_staples_and_validates(self):
        (self.root / 'logs').mkdir()
        result = self.run_tool('--execute', '--keychain-profile', PROFILE)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.commands(), ['stapler validate', 'notarytool submit', 'notarytool log',
                                           'stapler staple', 'stapler validate'])
        submit = self.calls()[1]
        self.assertEqual(submit[submit.index('--keychain-profile') + 1], PROFILE)  # reaches notarytool only
        self.assertIn('--wait', submit)
        self.assertEqual(submit[submit.index('--output-format') + 1], 'json')
        self.assertIn('<redacted>', result.stdout + result.stderr)
        facts = json.loads(result.stdout[result.stdout.index('{\n'):])
        self.assertEqual((facts['status'], facts['submission']), ('Accepted', SUBMISSION))
        self.assertTrue(self.dmg.read_bytes().endswith(b'stapled-ticket'))

    def test_api_key_credentials_from_the_environment(self):
        result = self.run_tool('--execute', env=KEY)
        self.assertEqual(result.returncode, 0, result.stderr)
        submit = self.calls()[1]
        self.assertEqual(submit[submit.index('--key') + 1], KEY['CRESCENT_NOTARY_API_KEY_PATH'])
        self.assertEqual(submit[submit.index('--key-id') + 1], KEY['CRESCENT_NOTARY_API_KEY_ID'])
        self.assertEqual(submit[submit.index('--issuer') + 1], KEY['CRESCENT_NOTARY_API_ISSUER'])

    def test_invalid_fetches_the_log_and_fails_without_stapling(self):
        result = self.run_tool('--execute', '--keychain-profile', PROFILE, scenario='invalid')
        self.assertEqual(result.returncode, 1)
        self.assertIn('Notarization Invalid', result.stdout)
        self.assertIn('secure timestamp', result.stdout)
        self.assertNotIn('stapler staple', self.commands())
        saved = self.root / 'logs' / f'notarization-{SUBMISSION}.json'
        self.assertIn('<redacted>', saved.read_text())

    def test_in_progress_after_the_timeout_says_how_to_resume(self):
        result = self.run_tool('--execute', '--keychain-profile', PROFILE, '--timeout', '1m', scenario='in-progress')
        self.assertEqual(result.returncode, 1)
        self.assertIn('--submission-id ' + SUBMISSION, result.stdout)
        self.assertNotIn('stapler staple', self.commands())
        resumed = self.run_tool('--execute', '--keychain-profile', PROFILE, '--submission-id', SUBMISSION)
        self.assertEqual(resumed.returncode, 0, resumed.stdout)
        self.assertIn(['notarytool', 'wait', SUBMISSION], [call[:3] for call in self.calls()])

    def test_network_error(self):
        result = self.run_tool('--execute', '--keychain-profile', PROFILE, scenario='network')
        self.assertEqual(result.returncode, 1)
        self.assertIn('network or service error', result.stdout)
        self.assertIn('offline', result.stdout)
        self.assertNotIn('notarytool log', self.commands())

    def test_stapler_failure(self):
        result = self.run_tool('--execute', '--keychain-profile', PROFILE, scenario='stapler-fails')
        self.assertEqual(result.returncode, 1)
        self.assertIn('stapler staple failed', result.stdout)
        self.assertEqual(self.commands()[-1], 'stapler staple')

    def test_validate_failure_after_stapling(self):
        result = self.run_tool('--execute', '--keychain-profile', PROFILE, scenario='validate-fails')
        self.assertEqual(result.returncode, 1)
        self.assertIn('stapler validate failed', result.stdout)

    def test_missing_or_partial_credentials_stop_before_xcrun(self):
        result = self.run_tool('--execute')
        self.assertEqual(result.returncode, 1)
        self.assertIn('No notarization credential', result.stdout)
        partial = self.run_tool('--execute', env={'CRESCENT_NOTARY_API_KEY_ID': KEY['CRESCENT_NOTARY_API_KEY_ID']})
        self.assertEqual(partial.returncode, 1)
        self.assertIn('Incomplete API key credential', partial.stdout)
        both = self.run_tool('--execute', '--keychain-profile', PROFILE, env=KEY)
        self.assertEqual(both.returncode, 1)
        self.assertEqual(self.calls(), [])

    def test_already_stapled_is_not_submitted_again(self):
        (self.state / 'stapled').write_text('yes')
        result = self.run_tool('--execute', '--keychain-profile', PROFILE)
        self.assertEqual(result.returncode, 0)
        self.assertIn('up-to-date', result.stdout)
        self.assertEqual(self.commands(), ['stapler validate'])

    def test_dry_run_runs_nothing_and_redacts(self):
        result = self.run_tool('--keychain-profile', PROFILE)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.calls(), [])
        self.assertIn('notarytool submit', result.stdout)
        self.assertIn('--keychain-profile <redacted>', result.stdout)
        unconfigured = self.run_tool()
        self.assertEqual(unconfigured.returncode, 0)
        self.assertIn('credentials: not configured', unconfigured.stdout)

    def test_bad_arguments(self):
        self.assertEqual(self.run_tool('--execute', '--keychain-profile', PROFILE, '--timeout', 'forever')
                         .returncode, 1)
        self.assertEqual(self.run_tool('--execute', '--keychain-profile', PROFILE, '--submission-id', 'x;rm')
                         .returncode, 1)
        self.dmg.unlink()
        self.dmg.symlink_to(self.root / 'elsewhere.dmg')
        self.assertEqual(self.run_tool('--execute', '--keychain-profile', PROFILE).returncode, 1)
        self.assertEqual(self.calls(), [])


if __name__ == '__main__':
    unittest.main()
