"""The disk image of a release is code-signed with Crescent's one identity before it is notarized, and the release verifier checks
that signature before the notarization and Gatekeeper checks (tools/release/sign_apply.py `sign_image` and
`check_image_signature`, tools/release/verify.py `check_disk_image`).

Nothing real is used: the only `codesign` that can start is the stand-in of tests/release_fixtures.py (it keeps a signature as a
trailer on the image's bytes, so signing changes them, as it does), `hdiutil`, `xcrun` and `spctl` are recording stand-ins, and PATH
holds nothing else, so the real tools cannot be reached (and a test fails if the stand-in is not the one that PATH leads to).
The release builder's own sequence is tests/release_builder_flow_test.py; the pin for every other identity is
tests/sign_apply_identity_test.py."""
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402
from release_identity_test import IDENTITY, TEAM  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
import sign_apply  # noqa: E402
import verify as release_verify  # noqa: E402
from audit import Log  # noqa: E402

OTHER, OTHER_TEAM = 'Developer ID Application: Someone Else (ZZZZZZZZZZ)', 'ZZZZZZZZZZ'
# A stand-in for the other Apple tools verify.py runs: it records its arguments and exits 1 for a tool named in FAKE_TOOLS_FAIL.
RECORDER = textwrap.dedent('''\
    #!@PYTHON@
    import json, os, sys
    from pathlib import Path
    tool = Path(sys.argv[0]).name
    with (Path(os.environ['FAKE_CODESIGN_STATE']) / 'tools.jsonl').open('a') as stream:
        stream.write(json.dumps([tool, *sys.argv[1:]]) + '\\n')
    if tool in os.environ.get('FAKE_TOOLS_FAIL', '').split(','):
        sys.stderr.write(tool + ': failed on purpose\\n')
        sys.exit(1)
    sys.exit(0)
''').replace('@PYTHON@', sys.executable)


class Standins(unittest.TestCase):
    """An image under a temporary folder, the stand-in tools first and alone on PATH."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-dmg-signing-test-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.bin, self.state = self.root / 'bin', self.root / 'state'
        env = fixtures.install_image_codesign(self.bin, self.state)
        for name in ('hdiutil', 'xcrun', 'spctl'):
            tool = self.bin / name
            tool.write_text(RECORDER)
            tool.chmod(0o755)
        patcher = mock.patch.dict(os.environ, {'PATH': str(self.bin), **env, 'FAKE_TOOLS_FAIL': ''})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.assertEqual(Path(shutil.which('codesign')), self.bin / 'codesign', 'the real codesign could be reached')
        self.image = self.root / 'Crescent-0.1.0-arm64.dmg'
        self.image.write_bytes(b'stand-in disk image')
        self.log = Log('test', stream=io.StringIO())

    def signs(self):
        return fixtures.signing_calls(self.state)

    def tools(self):
        path = self.state / 'tools.jsonl'
        return [json.loads(line) for line in path.read_text().splitlines()] if path.is_file() else []

    def signed_as(self, authority, team, **extra):
        fixtures.stand_in_sign(self.image, authority, team, **extra)


class SigningAnImage(Standins):
    def test_an_unsigned_image_is_signed_with_the_pinned_identity_a_timestamp_and_nothing_else(self):
        before = self.image.read_bytes()
        result = sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.assertEqual(result['status'], 'signed')
        self.assertEqual(self.signs(), [['--timestamp', '--sign', IDENTITY, str(self.image)]])
        self.assertNotEqual(self.image.read_bytes(), before)  # signing changes the image's bytes
        fields = sign_apply.check_image_signature(self.image, IDENTITY, TEAM, self.log)  # and it reads back as Crescent's
        self.assertEqual((fields['Authority'][:1], fields['TeamIdentifier']), ([IDENTITY], TEAM))
        self.assertIn('Timestamp', fields)

    def test_an_image_that_carries_the_signature_is_kept_and_not_signed_again(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        signed = self.image.read_bytes()
        result = sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.assertEqual(result['status'], 'up-to-date')
        self.assertEqual(len(self.signs()), 1)
        self.assertEqual(self.image.read_bytes(), signed)

    def test_a_stapled_image_still_carries_the_signature_it_was_stapled_onto(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        with self.image.open('ab') as stream:
            stream.write(b' + stapled ticket')  # after the signature, as the stapler adds it
        sign_apply.check_image_signature(self.image, IDENTITY, TEAM, self.log)
        self.assertEqual(sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)['status'], 'up-to-date')

    def test_a_signature_that_is_not_crescents_is_refused_and_never_replaced(self):
        cases = {'another team\'s Developer ID': (OTHER, OTHER_TEAM, {}),
                 'an Apple Development certificate': ('Apple Development: Minyu Gao (RKS6P2346W)', TEAM, {}),
                 'the right authority and another team': (IDENTITY, OTHER_TEAM, {}),
                 'the right team and another authority': ('Developer ID Application: Other Name (RKS6P2346W)', TEAM, {}),
                 'an ad hoc signature': ('-', 'not set', {'adhoc': True}),
                 'the right identity without a secure timestamp': (IDENTITY, TEAM, {'timestamp': False}),
                 'an empty Timestamp field': (IDENTITY, TEAM, {'timestamp': ''}),
                 'a Timestamp marker of none': (IDENTITY, TEAM, {'timestamp': 'none'})}
        for label, (authority, team, extra) in cases.items():
            with self.subTest(label):
                fixtures.stand_in_unsigned(self.image)
                self.signed_as(authority, team, **extra)
                foreign = self.image.read_bytes()
                for call in (lambda: sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log),
                             lambda: sign_apply.check_image_signature(self.image, IDENTITY, TEAM, self.log)):
                    with self.assertRaises(sign_apply.SignError):
                        call()
                self.assertEqual(self.signs(), [], 'a signature was put over it')
                self.assertEqual(self.image.read_bytes(), foreign)

    def test_the_right_signature_on_changed_bytes_does_not_verify(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.image.write_bytes(b'changed before the signature' + self.image.read_bytes())
        tampered = self.image.read_bytes()
        with self.assertRaisesRegex(sign_apply.SignError, 'already signed, and not as expected.*codesign --verify --strict failed'):
            sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        with self.assertRaisesRegex(sign_apply.SignError, 'codesign --verify --strict failed'):
            sign_apply.check_image_signature(self.image, IDENTITY, TEAM, self.log)
        self.assertEqual(len(self.signs()), 1)  # the first signing only
        self.assertEqual(self.image.read_bytes(), tampered)

    def test_an_image_with_no_signature_is_not_a_signed_one(self):
        with self.assertRaisesRegex(sign_apply.SignError, 'not code-signed'):
            sign_apply.check_image_signature(self.image, IDENTITY, TEAM, self.log)

    def test_a_signature_codesign_cannot_read_is_not_signed_over(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        with mock.patch.dict(os.environ, {'FAKE_CODESIGN_FAIL': 'display'}):
            with self.assertRaisesRegex(sign_apply.SignError, 'cannot read its signature'):
                sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.assertEqual(len(self.signs()), 1)

    def test_a_signing_that_fails_is_an_error_and_leaves_the_image_as_it_was(self):
        before = self.image.read_bytes()
        with mock.patch.dict(os.environ, {'FAKE_CODESIGN_FAIL': 'sign'}):
            with self.assertRaisesRegex(sign_apply.SignError, 'Signing Crescent-0.1.0-arm64.dmg failed.*errSecInternalComponent'):
                sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.assertEqual(self.image.read_bytes(), before)

    def test_what_a_chatty_tool_prints_is_redacted_from_the_log_like_everything_else(self):
        self.log.secret('secret-profile-7f3a91')
        with mock.patch.dict(os.environ, {'FAKE_CODESIGN_ECHO': 'secret-profile-7f3a91'}):
            sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        logged = json.dumps(self.log.events)
        self.assertIn('stand-in codesign says', logged)
        self.assertNotIn('secret-profile-7f3a91', logged + self.log.stream.getvalue())


class VerifyingAnImageAtRelease(Standins):
    """tools/release/verify.py, on the macOS verification job: the image is code-signed with Crescent's one identity and team, and
    that is checked before the stapled ticket and Gatekeeper."""

    def check(self):
        order = []

        def recording(*argv):
            order.append(' '.join(argv[:3] if argv[0] == 'codesign' else argv[:2]))
            return release_verify.run(*argv)

        try:
            release_verify.check_disk_image(self.image, recording)
        finally:
            self.order = order

    def test_a_signed_stapled_image_passes_with_the_signature_checked_before_the_ticket_and_gatekeeper(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.check()
        self.assertEqual(self.order, ['hdiutil verify', 'codesign --verify --strict', 'codesign -d --verbose=2',
                                      'xcrun stapler', 'spctl --assess'])
        spctl = [call for call in self.tools() if call[0] == 'spctl'][0]
        self.assertEqual(spctl[1:-1], ['--assess', '--type', 'open', '--context', 'context:primary-signature', '--verbose=2'])
        self.assertEqual(spctl[-1], str(self.image))  # the image itself, in the form for a disk image
        self.assertIn(['xcrun', 'stapler', 'validate', str(self.image)], self.tools())

    def test_the_default_runner_works_too(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        release_verify.check_disk_image(self.image)

    def test_an_unsigned_image_is_refused_before_the_ticket_and_gatekeeper_are_looked_at(self):
        with self.assertRaisesRegex(ValueError, 'not validly code-signed'):
            self.check()
        self.assertEqual(self.order, ['hdiutil verify', 'codesign --verify --strict'])
        self.assertEqual([call[0] for call in self.tools()], ['hdiutil'])

    def test_an_image_signed_by_another_team_or_in_another_way_is_refused_before_the_ticket(self):
        cases = {'another team\'s Developer ID': (OTHER, OTHER_TEAM, {}),
                 'an Apple Development certificate': ('Apple Development: Minyu Gao (RKS6P2346W)', TEAM, {}),
                 'the right authority and another team': (IDENTITY, OTHER_TEAM, {}),
                 'the right team and another authority': ('Developer ID Application: Other Name (RKS6P2346W)', TEAM, {}),
                 'an ad hoc signature': ('-', 'not set', {'adhoc': True}),
                 'no secure timestamp': (IDENTITY, TEAM, {'timestamp': False}),
                 'an empty Timestamp field': (IDENTITY, TEAM, {'timestamp': ''}),
                 'a Timestamp marker of none': (IDENTITY, TEAM, {'timestamp': 'none'})}
        for label, (authority, team, extra) in cases.items():
            with self.subTest(label):
                fixtures.stand_in_unsigned(self.image)
                self.signed_as(authority, team, **extra)
                (self.state / 'tools.jsonl').unlink(missing_ok=True)
                with self.assertRaisesRegex(ValueError, 'not signed as Crescent\'s release installer'):
                    self.check()
                self.assertEqual([call[0] for call in self.tools()], ['hdiutil'])  # no ticket, no Gatekeeper

    def test_an_image_changed_after_it_was_signed_is_refused(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.image.write_bytes(b'x' + self.image.read_bytes())
        with self.assertRaisesRegex(ValueError, 'not validly code-signed'):
            self.check()

    def platform_check(self, team):
        data = {'tag': 'desktop-v0.1.0', 'targets': {'macos-arm64': {'file': self.image.name, 'sha256': '0' * 64}}}
        with mock.patch.dict(os.environ, {'MACOS_TEAM_ID': team}):
            release_verify.verify_platform(self.root, data, 'macos')

    def test_the_job_variable_neither_rejects_a_genuine_image_nor_widens_what_is_accepted(self):
        # the image is held to the pinned identity and team, never to MACOS_TEAM_ID (which still names the team the app is held to)
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        self.check()  # no team to give: the pinned one
        with self.assertRaisesRegex(ValueError, 'DMG must contain one production app'):  # past the image checks, to the mount
            self.platform_check(OTHER_TEAM)  # a mistyped variable
        # and a variable that names another team makes that team's image no more acceptable
        fixtures.stand_in_unsigned(self.image)
        self.signed_as(OTHER, OTHER_TEAM)
        with self.assertRaisesRegex(ValueError, 'not signed as Crescent\'s release installer'):
            self.platform_check(OTHER_TEAM)
        fixtures.stand_in_unsigned(self.image)
        self.signed_as(IDENTITY, OTHER_TEAM)  # the pinned name, another team in the certificate
        with self.assertRaisesRegex(ValueError, "team 'ZZZZZZZZZZ', not 'RKS6P2346W'"):
            self.platform_check(OTHER_TEAM)

    def test_the_ticket_and_gatekeeper_still_decide_after_the_signature(self):
        sign_apply.sign_image(self.image, IDENTITY, team_id=TEAM, execute=True, log=self.log)
        for tool in ('xcrun', 'spctl', 'hdiutil'):
            with self.subTest(tool), mock.patch.dict(os.environ, {'FAKE_TOOLS_FAIL': tool}):
                with self.assertRaises(subprocess.CalledProcessError):
                    self.check()

    def test_the_platform_check_looks_at_the_image_first(self):
        data = {'tag': 'desktop-v0.1.0', 'targets': {'macos-arm64': {'file': self.image.name, 'sha256': '0' * 64}}}
        seen = []
        with mock.patch.dict(os.environ, {'MACOS_TEAM_ID': TEAM}), \
                mock.patch.object(release_verify, 'check_disk_image', side_effect=lambda *a: seen.append(a) or 1 / 0), \
                mock.patch.object(release_verify, 'run', side_effect=AssertionError('something ran before the image was checked')):
            with self.assertRaises(ZeroDivisionError):
                release_verify.verify_platform(self.root, data, 'macos')
        self.assertEqual(seen, [(self.image,)])
        # and once the image passes, the next thing is the mount
        with mock.patch.dict(os.environ, {'MACOS_TEAM_ID': TEAM}), mock.patch.object(release_verify, 'check_disk_image'), \
                mock.patch.object(release_verify, 'run', side_effect=lambda *a: 1 / 0) as run:
            with self.assertRaises(ZeroDivisionError):
                release_verify.verify_platform(self.root, data, 'macos')
        self.assertEqual(run.call_args.args[:2], ('hdiutil', 'attach'))


if __name__ == '__main__':
    unittest.main()
