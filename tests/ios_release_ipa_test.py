"""`ios_release.py check-ipa` validates the provisioning profile embedded in each bundle: the decoder (`security cms -D`) must
succeed, and what it prints must be a profile dictionary that passes check_profile, however empty or odd (review 3 item 9).
Every Apple tool is a stand-in; nothing is signed, decoded or uploaded. Standard library only. (A small addition beside
tests/ios_release_test.py, which belongs to the iOS release work.)"""
import contextlib
import io
from pathlib import Path
import plistlib
import subprocess
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
sys.path.insert(0, str(ROOT / 'tests'))
import ios_release as ir  # noqa: E402
from ios_release_test import details, good_entitlements, good_info, good_profile  # noqa: E402

ZZ = 'ZZZZZZZZZZ'  # another team's identifier, an obviously fake one


class CheckIpa(unittest.TestCase):
    """check-ipa on an IPA that is only a name: the tools it runs answer from `self.profile_result`."""

    def setUp(self):
        self.calls = []
        self.profile_result = None  # None: each bundle's own good profile; else one (exit status, output) for both

    def run_check(self):
        def run(command, secret=(), **kwargs):
            self.calls.append([str(part) for part in command])
            if command[0] == 'ditto':
                (Path(command[-1]) / 'Payload/Crescent.app').mkdir(parents=True)
            return subprocess.CompletedProcess(command, 0)

        def capture(command, **kwargs):
            self.calls.append([str(part) for part in command])
            if command[0] == 'codesign':
                bundle_id = ir.EXTENSION_ID if str(command[-1]).endswith('.appex') else ir.APP_ID
                return subprocess.CompletedProcess(command, 0, stdout='', stderr=details(bundle_id))
            if command[:3] == ['security', 'cms', '-D']:
                bundle_id = ir.EXTENSION_ID if '.appex' in str(command[-1]) else ir.APP_ID
                code, out = self.profile_result or (0, plistlib.dumps(good_profile(bundle_id)))
                return subprocess.CompletedProcess(command, code, stdout=out, stderr=b'')
            raise AssertionError(f'unexpected tool {command}')

        def read_plist(path):
            return good_info(ir.EXTENSION_ID if 'appex' in str(path) else ir.APP_ID)

        def entitlements_of(path):
            return good_entitlements(ir.EXTENSION_ID if str(path).endswith('.appex') else ir.APP_ID)

        output = io.StringIO()
        args = mock.Mock(ipa='Crescent.ipa', version='1.0.0', build='12')
        with mock.patch.object(ir, 'run', run), mock.patch.object(ir, 'capture', capture), \
                mock.patch.object(ir, 'read_plist', read_plist), mock.patch.object(ir, 'entitlements_of', entitlements_of), \
                contextlib.redirect_stdout(output):
            try:
                ir.command_check_ipa(args)
                return None, output.getvalue()
            except ir.ReleaseError as error:
                return str(error), output.getvalue()

    def test_a_good_profile_passes_both_bundles(self):
        problem, shown = self.run_check()
        self.assertIsNone(problem)
        self.assertIn('App Store profile', shown)
        self.assertEqual(len([c for c in self.calls if c[:3] == ['security', 'cms', '-D']]), 2)  # app and extension

    def test_a_decoder_that_fails_is_a_problem_even_when_its_output_is_a_good_profile(self):
        self.profile_result = (1, plistlib.dumps(good_profile()))
        problem, _ = self.run_check()
        self.assertIn('could not be decoded (security cms exited 1)', problem)
        self.assertEqual(problem.count('could not be decoded'), 2)  # both bundles

    def test_an_empty_profile_is_not_a_validated_one(self):
        # What the old code let through: the decoder succeeded and printed an empty dictionary, which skipped check_profile.
        self.profile_result = (0, plistlib.dumps({}))
        problem, _ = self.run_check()
        for fragment in (f"not team {ir.TEAM_ID}'s", 'is for None', f'no {ir.APP_GROUP}'):
            self.assertIn(fragment, problem)

    def test_a_profile_of_another_team_or_for_development_is_still_refused(self):
        for change, fragment in (({'TeamIdentifier': [ZZ]}, 'team'), ({'ProvisionedDevices': ['x']}, 'not an App Store profile')):
            with self.subTest(change=change):
                self.profile_result = (0, plistlib.dumps({**good_profile(), **change}))
                problem, _ = self.run_check()
                self.assertIn(fragment, problem)

    def test_output_that_is_not_a_dictionary_or_not_a_plist_is_refused(self):
        for output, fragment in ((plistlib.dumps(['a list']), 'not a property list dictionary'), (b'', 'no readable'),
                                 (b'\x00\xffnot a plist', 'no readable')):
            with self.subTest(output=output[:12]):
                self.profile_result = (0, output)
                problem, _ = self.run_check()
                self.assertIn(fragment, problem)

    def test_embedded_profile_reports_each_failure_without_a_dictionary(self):
        with mock.patch.object(ir, 'capture', return_value=subprocess.CompletedProcess([], 2, stdout=b'<dict/>', stderr=b'')):
            self.assertEqual(ir.embedded_profile('app', Path('x'))[0], {})
        with mock.patch.object(ir, 'capture', return_value=subprocess.CompletedProcess([], 0, stdout=plistlib.dumps({}), stderr=b'')):
            self.assertEqual(ir.embedded_profile('app', Path('x')), ({}, []))  # decoded fine: validated by the caller


if __name__ == '__main__':
    unittest.main()
