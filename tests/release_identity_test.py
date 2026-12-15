"""The local release builder signs with Crescent's one Apple identity only, and a test manifest never with a production
update key (tools/release/build_release.py).

Nothing real is used: `subprocess.run` is a stand-in that fails the test when anything like codesign, security,
notarytool or hdiutil is started, no private key exists (the update-key path names a file that is never opened), and the
public keys in the key lists are fixed test values or the committed production pins, which are public. The existing
tests/build_release_test.py makes signing keys and is not run here."""
import base64
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
import build_release  # noqa: E402
import ci_build  # noqa: E402
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

IDENTITY = 'Developer ID Application: Minyu Gao (RKS6P2346W)'
TEAM = 'RKS6P2346W'
# Another team's Developer ID, an Apple Development certificate and a certificate hash: what a Mac that holds several
# teams' certificates can offer by mistake. None of these is a real identity.
WRONG = [
    ('another team\'s Developer ID', 'Developer ID Application: Someone Else (ZZZZZZZZZZ)', 'ZZZZZZZZZZ'),
    ('an Apple Development certificate', 'Apple Development: Someone Else (ABCDE12345)', 'ABCDE12345'),
    ('the Apple Development certificate with the right team', 'Apple Development: Minyu Gao (RKS6P2346W)', TEAM),
    ('a certificate hash', 'A' * 40, TEAM),
    ('a Developer ID of the right team but another name', 'Developer ID Application: Other Name (RKS6P2346W)', TEAM),
    ('the name without the team', 'Developer ID Application: Minyu Gao', TEAM),
    ('an identity with a space after it', IDENTITY + ' ', TEAM),
    ('the right identity and another team', IDENTITY, 'ZZZZZZZZZZ'),
    ('the right identity and no team', IDENTITY, None),
]
FORBIDDEN = ('codesign', 'security', 'xcrun', 'notarytool', 'stapler', 'hdiutil', 'spctl', 'cp', 'ditto')
PRODUCTION = json.loads((ROOT / 'release/update-signing-keys.json').read_text())['keys'][0]


def b64(raw):
    return base64.b64encode(raw).decode()


def key_list(directory, *entries):
    path = Path(directory) / 'keys.json'
    path.write_text(json.dumps({'schemaVersion': 1, 'keys': [
        {'keyId': key_id, 'publicKey': public, 'status': 'active'} for key_id, public in entries]}))
    return path


class Pins(unittest.TestCase):
    def test_the_identity_is_the_one_the_other_tools_and_the_docs_pin(self):
        self.assertEqual((build_release.IDENTITY, build_release.TEAM_ID), (IDENTITY, TEAM))
        self.assertEqual(ci_build.IDENTITY, build_release.IDENTITY)  # the workflow's check-identity
        install = (ROOT / 'tools/install-qa-app.py').read_text()
        self.assertEqual(re.findall(r"^RELEASE_TEAM = '(\w+)'", install, re.M), [build_release.TEAM_ID])
        self.assertIn(IDENTITY, (ROOT / 'docs/signing.md').read_text())
        workflow = (ROOT / '.github/workflows/release-macos.yml').read_text()
        self.assertIn(f"SIGNING_IDENTITY: '{IDENTITY}'", workflow)
        self.assertIn(f'TEAM_ID: {TEAM}', workflow)

    def test_each_wrong_identity_is_named_and_the_right_one_and_ad_hoc_are_not(self):
        self.assertEqual(build_release.identity_problems(IDENTITY, TEAM), [])
        self.assertEqual(build_release.identity_problems('-', None), [])  # a local test copy, never staged
        for label, identity, team in WRONG:
            with self.subTest(label):
                self.assertTrue(build_release.identity_problems(identity, team), label)


class Harness(unittest.TestCase):
    """build_release.main on a small synthetic app, with nothing able to start a real tool."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-identity-test-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.app = fixtures.build_app(self.root / 'src', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                      minimum_system='15.4')
        self.work = self.root / 'work'
        self.never_opened = self.root / 'update-private-key.pem'  # not created: nothing may read it
        self.calls, self.reads = [], []

    def builder(self, *extra, execute=True, steps='plan,sign,dmg,notarize,manifest,stage'):
        argv = ['--app', self.app, '--work-dir', self.work, '--version', '0.1.0', '--build', 5, '--arch', 'arm64',
                '--steps', steps, '--first-release', *extra, *(['--execute'] if execute else [])]
        calls, reads, root = self.calls, self.reads, self.root

        def fake(command, *args, **kwargs):
            calls.append([str(part) for part in command])
            raise AssertionError(f'a real tool was started: {command}')

        read_text = Path.read_text

        def watching(path, *args, **kwargs):
            reads.append(Path(path))
            return read_text(path, *args, **kwargs)

        output = io.StringIO()
        with mock.patch.object(subprocess, 'run', fake), mock.patch.object(subprocess, 'Popen', fake), \
                mock.patch.object(Path, 'read_text', watching), mock.patch('sys.stdout', output):
            code = build_release.main([str(part) for part in argv])
        return code, output.getvalue()

    def refused_before_anything_runs(self, code, output):
        self.assertEqual(code, 1, output)
        self.assertEqual(self.calls, [], 'a tool was started')
        self.assertFalse((self.work / 'app').exists(), 'a signed copy was made')
        self.assertFalse((self.work / 'state.json').exists())
        self.assertNotIn(self.never_opened, self.reads, 'the private key was opened')
        self.assertTrue(output.count('preflight') >= 1, output)


class Identity(Harness):
    def test_no_wrong_identity_reaches_codesign_in_any_step(self):
        for label, identity, team in WRONG:
            for steps in ('sign', 'dmg', 'plan,sign,dmg,notarize,manifest,stage', 'notarize', 'stage'):  # `dmg` signs the image
                with self.subTest(label, steps=steps):
                    shutil.rmtree(self.work, ignore_errors=True)
                    self.calls.clear()
                    code, output = self.builder('--identity', identity, *(['--team-id', team] if team else []),
                                                '--source-commit', 'a' * 40, '--build-args', self.root / 'args.gn',
                                                steps=steps)
                    self.refused_before_anything_runs(code, output)
                    self.assertIn('--identity' if identity != IDENTITY else '--team-id', output)

    def test_a_dry_run_names_the_same_problem_and_prints_no_signing_command_for_it(self):
        code, output = self.builder('--identity', 'Apple Development: Someone Else (ABCDE12345)', '--team-id', 'ABCDE12345',
                                    execute=False, steps='plan,sign')
        self.assertEqual(code, 1, output)
        self.assertIn('not Crescent\'s one signing identity', output)
        self.assertEqual(self.calls, [])

    def test_the_one_identity_is_signed_with_and_verified_against_its_own_team(self):
        signed = []

        def apply(app, identity, **kwargs):
            signed.append((identity, kwargs.get('team_id')))
            return {}

        def clone(log, source, destination):
            shutil.copytree(source, destination, symlinks=True)

        # a release is bound from its first step: the commit, the build record, the archive and the settings
        commit = 'a' * 40
        settings = self.root / 'args.gn'
        settings.write_text('is_component_build=false\nis_official_build=true\n')
        archive = fixtures.app_archive(self.app, self.root / 'archive')  # the app that is signed is the one this archive holds
        record = fixtures.build_record(self.root / 'build.json', archive, settings, commit)
        with mock.patch.object(build_release.sign_apply, 'apply', apply), mock.patch.object(build_release, 'clone', clone):
            code, output = self.builder('--identity', IDENTITY, '--team-id', TEAM, '--source-commit', commit,
                                        '--build-record', record, '--app-archive', archive, '--build-args', settings,
                                        steps='plan,sign')
        self.assertEqual(code, 0, output)
        self.assertEqual(signed, [(IDENTITY, TEAM)])

    def test_an_ad_hoc_copy_is_still_signed_for_local_tests(self):
        code, output = self.builder(execute=False, steps='plan,sign')
        self.assertEqual(code, 0, output)
        self.assertIn('--sign -', output)

    def test_an_ad_hoc_run_prints_no_image_signing_command_and_the_one_identity_prints_it_once(self):
        code, output = self.builder(execute=False, steps='plan,sign,dmg')
        self.assertEqual(code, 0, output)
        self.assertIn('sign image: skipped', output)  # an ad hoc image signature is pointless: the image is never staged
        self.assertNotRegex(output, r'--sign - [^\n]*\.dmg')
        code, output = self.builder('--identity', IDENTITY, '--team-id', TEAM, '--source-commit', 'a' * 40, '--build-args',
                                    self.root / 'args.gn', execute=False, steps='dmg')
        self.assertIn(f"codesign --timestamp --sign '{IDENTITY}' ", output)
        self.assertEqual(output.count('sign image: dry-run'), 1)


class ThrowawayKey(Harness):
    """--allow-unvetted-manifest signs a manifest for an image nobody vetted: only with a throwaway key."""

    TEST_PUBLIC = b64(os.urandom(32))  # random for this run: a public-key-sized value, not a key anyone holds

    def keys(self, *entries):
        return key_list(self.root, *entries)

    def unvetted(self, keys, key_id='test-key', **kwargs):
        return self.builder('--allow-unvetted-manifest', '--update-key-id', key_id, '--update-private-key',
                            self.never_opened, '--update-keys', keys, steps='manifest', **kwargs)

    def test_the_production_pin_is_refused_by_key_and_by_id_before_the_private_key_is_read(self):
        cases = {
            'the production key and id': [(PRODUCTION['keyId'], PRODUCTION['publicKey'])],
            'the production key under another id': [('test-copy', PRODUCTION['publicKey'])],
            'the production id with another key': [(PRODUCTION['keyId'], self.TEST_PUBLIC)],
            'a test key beside the production one': [('test-key', self.TEST_PUBLIC),
                                                     (PRODUCTION['keyId'], PRODUCTION['publicKey'])],
        }
        for label, entries in cases.items():
            with self.subTest(label):
                self.calls.clear()
                code, output = self.unvetted(self.keys(*entries), key_id=entries[0][0])
                self.refused_before_anything_runs(code, output)
                self.assertIn('production pin', output)

    def test_the_committed_production_file_is_refused_as_it_is(self):
        code, output = self.unvetted(release_verify.UPDATE_KEYS, key_id=PRODUCTION['keyId'])
        self.refused_before_anything_runs(code, output)
        self.assertIn('production pin', output)

    def test_a_key_that_is_not_called_a_throwaway_is_refused(self):
        code, output = self.unvetted(self.keys(('release-2027', self.TEST_PUBLIC)), key_id='release-2027')
        self.refused_before_anything_runs(code, output)
        self.assertIn('not a throwaway', output)

    def test_the_signing_key_id_must_be_a_throwaway_too(self):
        code, output = self.unvetted(self.keys(('test-key', self.TEST_PUBLIC)), key_id='release-2027')
        self.refused_before_anything_runs(code, output)
        self.assertIn('not a throwaway', output)

    def test_without_the_production_pins_nothing_is_known_to_be_harmless(self):
        with mock.patch.object(release_verify, 'UPDATE_KEYS', self.root / 'missing.json'):
            code, output = self.unvetted(self.keys(('test-key', self.TEST_PUBLIC)))
        self.refused_before_anything_runs(code, output)
        self.assertIn('cannot be read', output)

    def test_a_throwaway_key_passes_the_check(self):
        keys = self.keys(('test-key', self.TEST_PUBLIC))
        self.assertEqual(build_release.throwaway_key_problems(keys, 'test-key'), [])
        self.assertEqual(build_release.throwaway_key_problems(keys, None), [])
        # and the whole check, on its own, finds nothing in a list of two test keys
        both = self.keys(('test-key', self.TEST_PUBLIC), ('test-other', b64(os.urandom(32))))
        self.assertEqual(build_release.throwaway_key_problems(both, 'test-other'), [])

    def test_a_release_signing_run_is_not_in_test_mode(self):
        # Without --allow-unvetted-manifest the key is the production one by design: this check does not apply.
        code, output = self.builder('--update-key-id', PRODUCTION['keyId'], '--update-private-key', self.never_opened,
                                    '--update-keys', release_verify.UPDATE_KEYS, steps='manifest', execute=False)
        self.assertNotIn('production pin', output)


del Harness  # the shared harness holds no tests of its own

if __name__ == '__main__':
    unittest.main()
