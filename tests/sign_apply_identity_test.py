"""tools/release/sign_apply.py, the standalone macOS signer, signs only with Crescent's one identity: the pin is enforced inside
`apply`, before any `codesign` command is built or run, whoever calls it (the release builder, the command line, a script). The
same pin holds for the disk image the release builder signs before notarizing it (`sign_image`, `check_image_signature`).

No real tool is used: `subprocess.run` and `Popen` are stand-ins that fail the test when anything starts, so no `codesign`,
`security` or keychain is touched, and the app is a synthetic folder tree. The existing tests/sign_apply_test.py runs real ad hoc
`codesign` on throwaway apps and is not run with this one."""
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402
from release_identity_test import IDENTITY, TEAM, WRONG  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
import build_release  # noqa: E402
import sign_apply  # noqa: E402
from audit import Log  # noqa: E402


def quiet():
    return Log('test', stream=io.StringIO())


class NoProcess(unittest.TestCase):
    """A synthetic app in a temporary folder, and no process that can start."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-sign-identity-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.app = fixtures.build_app(self.root / 'src')
        self.calls = []

        def started(command, *args, **kwargs):
            self.calls.append(command)
            raise AssertionError(f'a process was started: {command}')

        for patcher in (mock.patch.object(subprocess, 'run', started), mock.patch.object(subprocess, 'Popen', started)):
            patcher.start()
            self.addCleanup(patcher.stop)


class Pin(NoProcess):
    def test_the_pin_is_the_one_the_builder_and_the_docs_use(self):
        self.assertEqual((sign_apply.IDENTITY, sign_apply.TEAM_ID), (IDENTITY, TEAM))
        self.assertEqual((build_release.IDENTITY, build_release.TEAM_ID), (IDENTITY, TEAM))
        self.assertIn(IDENTITY, (ROOT / 'docs/signing.md').read_text())

    def test_every_other_identity_is_refused_before_anything_is_built_or_run(self):
        for label, identity, team in WRONG:
            for execute in (False, True):
                for verify_only in (False, True):
                    with self.subTest(label, execute=execute, verify_only=verify_only):
                        entitlements = self.root / 'entitlements'
                        with self.assertRaises(sign_apply.SignError) as refused:
                            sign_apply.apply(self.app, identity, execute=execute, verify_only=verify_only, team_id=team,
                                             entitlements_dir=entitlements, log=quiet())
                        self.assertRegex(str(refused.exception), '--identity|--team-id')
                        self.assertFalse(entitlements.exists(), 'entitlement files were written')
        self.assertEqual(self.calls, [])

    def test_the_check_comes_first_even_for_an_app_that_is_not_there_and_a_machine_without_codesign(self):
        with mock.patch.object(sign_apply.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(sign_apply.SignError, '--identity'):
                sign_apply.apply(self.root / 'absent.app', 'Apple Development: Someone Else (ABCDE12345)', execute=True,
                                 team_id='ABCDE12345', log=quiet())

    def test_the_command_line_refuses_the_same_things(self):
        for label, identity, team in WRONG:
            with self.subTest(label), mock.patch('sys.stdout', io.StringIO()) as out:
                argv = [str(self.app), '--identity', identity, '--execute', *(['--team-id', team] if team else [])]
                self.assertEqual(sign_apply.main(argv), 1)
                self.assertIn('failed', out.getvalue())
        self.assertEqual(self.calls, [])

    def test_the_one_identity_with_its_team_and_ad_hoc_get_their_commands(self):
        report = sign_apply.apply(self.app, IDENTITY, team_id=TEAM, entitlements_dir=self.root / 'e1', log=quiet())
        self.assertTrue(report['steps'] and all(f"'{IDENTITY}'" in step['command'] or IDENTITY in step['command']
                                                for step in report['steps']))
        self.assertTrue(all(' --timestamp ' in step['command'] for step in report['steps']))
        adhoc = sign_apply.apply(self.app, '-', entitlements_dir=self.root / 'e2', log=quiet())
        self.assertTrue(all('--timestamp=none' in step['command'] for step in adhoc['steps']))
        self.assertEqual(self.calls, [])  # dry runs: nothing started


class SecureTimestamp(NoProcess):
    """A signature counts as time-stamped only when its `Timestamp=` line has a value: one rule, for the app and for the image."""

    DISPLAY = ('Identifier=x\nFormat=bundle with Mach-O thin (arm64)\nCodeDirectory v=20500 size=300 flags=0x10000(runtime)\n'
               'Authority={authority}\nAuthority=Developer ID Certification Authority\nAuthority=Apple Root CA\n{stamp}'
               'TeamIdentifier={team}\n')

    def fields(self, stamp):
        return sign_apply.parse_display(self.DISPLAY.format(authority=IDENTITY, team=TEAM, stamp=stamp))

    def test_only_a_timestamp_line_with_a_value_counts(self):
        for stamp, expected in (('Timestamp=Dec 2, 2026 at 10:00:00\n', True), ('', False), ('Timestamp=\n', False),
                                ('Timestamp=none\n', False), ('Timestamp=None\n', False), ('Timestamp= \n', False)):
            with self.subTest(stamp=stamp):
                self.assertEqual(sign_apply.has_secure_timestamp(self.fields(stamp)), expected)
                self.assertEqual(sign_apply.image_problems(self.fields(stamp), IDENTITY, TEAM) == [], expected)

    def test_the_app_check_refuses_the_same_unstamped_signatures(self):
        step = {'path': 'Crescent Browser.app', 'role': 'main', 'kind': 'bundle', 'hardenedRuntime': True, 'entitlements': [],
                'identifier': 'x'}

        class Reads:
            def __init__(self, stamp):
                self.stamp = stamp

            def run(self, name, argv, execute=True, **kwargs):
                if 'inspect' in name:
                    return subprocess.CompletedProcess(argv, 0, '', SecureTimestamp.DISPLAY.format(
                        authority=IDENTITY, team=TEAM, stamp=self.stamp))
                return subprocess.CompletedProcess(argv, 0, '', '')

        for stamp, ok in (('Timestamp=Dec 2, 2026 at 10:00:00\n', True), ('Timestamp=\n', False), ('Timestamp=none\n', False),
                          ('', False)):
            with self.subTest(stamp=stamp):
                found = sign_apply.check_item(self.root / 'Crescent Browser.app', step, IDENTITY, TEAM, Reads(stamp), True)
                self.assertEqual('no secure timestamp' in ' '.join(found), not ok, found)


class ImagePin(NoProcess):
    """The disk image is signed with the same one identity, and refuses every other before a command exists."""

    def setUp(self):
        super().setUp()
        self.image = self.root / 'Crescent-0.1.0-arm64.dmg'
        self.image.write_bytes(b'an image')
        self.built = mock.patch.object(sign_apply, 'image_command', side_effect=AssertionError('an image command was built'))
        self.built.start()
        self.addCleanup(self.built.stop)

    def test_every_other_identity_is_refused_for_an_image_before_a_command_is_built_or_run(self):
        # the other teams, the Apple Development certificate, a certificate hash, the right name without its team: and ad hoc,
        # which an app may be signed with for a local copy and an image never is
        for label, identity, team in [*WRONG, ('ad hoc', '-', None), ('ad hoc with the team', '-', TEAM)]:
            for execute in (False, True):
                with self.subTest(label, execute=execute):
                    with self.assertRaises(sign_apply.SignError) as refused:
                        sign_apply.sign_image(self.image, identity, team_id=team, execute=execute, log=quiet())
                    self.assertRegex(str(refused.exception), '--identity|--team-id|ad hoc')
            with self.subTest(label, check='read back'):
                with self.assertRaises(sign_apply.SignError):
                    sign_apply.check_image_signature(self.image, identity, team, log=quiet())
        self.assertEqual(self.calls, [])
        self.assertEqual(self.image.read_bytes(), b'an image')

    def test_the_image_check_comes_first_even_for_an_image_that_is_not_there_and_a_machine_without_codesign(self):
        with mock.patch.object(sign_apply.shutil, 'which', return_value=None):
            for call in (lambda: sign_apply.sign_image(self.root / 'absent.dmg', 'Apple Development: Someone Else (ABCDE12345)',
                                                       team_id='ABCDE12345', execute=True, log=quiet()),
                         lambda: sign_apply.check_image_signature(self.root / 'absent.dmg', IDENTITY, 'ZZZZZZZZZZ', log=quiet())):
                with self.assertRaisesRegex(sign_apply.SignError, '--identity|--team-id'):
                    call()

    def test_the_one_identity_gets_the_exact_command_in_a_dry_run_and_nothing_starts(self):
        self.built.stop()  # the command is built here, for the pinned identity
        self.addCleanup(self.built.start)
        out = io.StringIO()
        report = sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, log=Log('test', stream=out))
        self.assertEqual(report['executed'], False)
        self.assertEqual(sign_apply.image_command(self.image, IDENTITY), ['codesign', '--timestamp', '--sign', IDENTITY, str(self.image)])
        self.assertIn(f"codesign --timestamp --sign '{IDENTITY}' {self.image}", out.getvalue())
        self.assertEqual(self.calls, [])  # a dry run starts no process

    def test_the_command_has_no_force_runtime_or_entitlements_and_is_not_made_for_a_name_that_is_not_an_image(self):
        self.built.stop()
        self.addCleanup(self.built.start)
        command = sign_apply.image_command(self.image, IDENTITY)
        for forbidden in ('--force', '--options', '--entitlements', '--identifier', '--timestamp=none'):
            self.assertNotIn(forbidden, command)
        self.assertIn('--timestamp', command)
        with self.assertRaisesRegex(sign_apply.SignError, 'Not a disk image'):
            sign_apply.sign_image(self.root / 'Crescent.pkg', IDENTITY, team_id=TEAM, log=quiet())

    def test_the_image_is_not_signed_through_a_link(self):
        self.built.stop()
        self.addCleanup(self.built.start)
        link = self.root / 'link.dmg'
        link.symlink_to(self.image)
        with mock.patch.object(sign_apply.shutil, 'which', return_value='/stand-in/codesign'), \
                self.assertRaisesRegex(sign_apply.SignError, 'Not a disk image'):
            sign_apply.sign_image(link, IDENTITY, team_id=TEAM, execute=True, log=quiet())
        self.assertEqual(self.calls, [])


if __name__ == '__main__':
    unittest.main()
