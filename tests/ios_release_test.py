"""Tests of the iPhone release tool (tools/release/ios_release.py) and of the workflow that calls it
(.github/workflows/release-ios.yml). No account, key or upload is involved: the Apple tools are stand-ins that record what they
were asked, so what is pinned is the wiring, the checks and what never reaches a log. Standard library only."""
import contextlib
import io
import os
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
sys.path.insert(0, str(ROOT / 'tests'))
import ios_release as ir  # noqa: E402
from release_workflows_test import jobs, section, text  # noqa: E402

WORKFLOW = ROOT / '.github/workflows/release-ios.yml'
KEY_ID, ISSUER = 'ABCDE12345', '01234567-89ab-cdef-0123-456789abcdef'
P8_TEXT = 'stand-in private key'


class Check(unittest.TestCase):
    """`check` against a real throwaway repository: main (tagged ios-v1.0.0) and a side branch (tagged ios-v1.1.0)."""

    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.repo = cls.temp.name

        def git(*args):
            return subprocess.run(['git', '-C', cls.repo, '-c', 'user.name=t', '-c', 'user.email=t@example.com', *args],
                                  capture_output=True, text=True, check=True).stdout.strip()
        git('init', '-q', '-b', 'main')
        git('commit', '-q', '--allow-empty', '-m', 'on main')
        cls.main = git('rev-parse', 'HEAD')
        git('update-ref', 'refs/remotes/origin/main', cls.main)
        git('tag', 'ios-v1.0.0')
        git('tag', 'ios-v1.2.3-beta.4')
        git('checkout', '-q', '-b', 'side')
        git('commit', '-q', '--allow-empty', '-m', 'only on a side branch')
        cls.side = git('rev-parse', 'HEAD')
        git('tag', 'ios-v1.1.0')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def git(self, *args):
        return subprocess.run(['git', '-C', self.repo, *args], capture_output=True, text=True)

    def env(self, tag='ios-v1.0.0', sha=None, **over):
        values = {'GH_REPO': ir.REPOSITORY, 'GITHUB_EVENT_NAME': 'push', 'RELEASE_TAG': tag, 'GITHUB_REF_TYPE': 'tag',
                  'GITHUB_REF_NAME': tag, 'GITHUB_SHA': sha or self.main, 'BUILD_NUMBER': '12'}
        values.update(over)
        return values

    def check(self, **kwargs):
        return ir.check(self.env(**kwargs), git=self.git)

    def refused(self, fragment, **kwargs):
        with self.assertRaises(ir.ReleaseError) as caught:
            self.check(**kwargs)
        self.assertIn(fragment, str(caught.exception))

    def test_a_stable_tag_on_main(self):
        self.assertEqual(self.check(), {'commit': self.main, 'version': '1.0.0', 'build': '12', 'release': 'true'})

    def test_a_pre_release_tag_is_the_same_version(self):
        self.assertEqual(self.check(tag='ios-v1.2.3-beta.4')['version'], '1.2.3')

    def test_a_manual_run_is_a_test_build(self):
        values = ir.check(self.env(GITHUB_EVENT_NAME='workflow_dispatch', RELEASE_TAG='some-branch', GITHUB_REF_TYPE='branch',
                                   GITHUB_REF_NAME='some-branch', GITHUB_SHA=self.side), git=self.git)
        self.assertEqual(values, {'commit': self.side, 'version': '0.0.0', 'build': '12', 'release': 'false'})

    def test_tag_names(self):
        for tag in ('ios-v1.0', 'ios-v1.0.0-alpha.1', 'ios-v1.0.0-beta', 'ios-v1.0.0-beta.0', 'ios-v01.0.0', 'ios-v1.0.0\n',
                    'ios-v1.0.0-rc.1-x', 'browser-v1.0.0', 'desktop-v1.0.0', 'android-v1.0.0', 'v1.0.0', 'ios-v10000.0.0', ''):
            with self.subTest(tag=tag):
                self.refused('ios-vMAJOR.MINOR.PATCH', tag=tag)

    def test_only_a_tag_push_releases(self):
        self.refused('ios-vMAJOR.MINOR.PATCH', GITHUB_EVENT_NAME='pull_request')
        self.refused('itself, not from a branch', GITHUB_REF_TYPE='branch')
        self.refused('itself, not from a branch', GITHUB_REF_NAME='ios-v1.0.1')

    def test_the_repository(self):
        self.refused('releases', GH_REPO='someone/else')
        self.refused('releases', GH_REPO='')

    def test_the_build_number(self):
        for build in ('', '0', '-1', '1.5', 'x', '1000000000', '01'):
            with self.subTest(build=build):
                self.refused('build number', BUILD_NUMBER=build)

    def test_the_commit(self):
        self.refused('no commit', GITHUB_SHA='abc')
        self.refused("not building the tag's commit", sha=self.side)
        self.refused('not on main', tag='ios-v1.1.0', sha=self.side)
        self.refused('does not resolve', tag='ios-v9.9.9')

    def test_main_must_be_known(self):
        subprocess.run(['git', '-C', self.repo, 'update-ref', '-d', 'refs/remotes/origin/main'], check=True)
        try:
            self.refused('no origin/main')
        finally:
            subprocess.run(['git', '-C', self.repo, 'update-ref', 'refs/remotes/origin/main', self.main], check=True)


def good_entitlements(bundle_id):
    return {'application-identifier': f'{ir.TEAM_ID}.{bundle_id}', 'com.apple.developer.team-identifier': ir.TEAM_ID,
            'com.apple.security.application-groups': [ir.APP_GROUP], 'beta-reports-active': True}


def details(bundle_id=ir.APP_ID, team=ir.TEAM_ID, authority='Apple Distribution: Minyu Gao (RKS6P2346W)'):
    return (f'Executable=/x/Crescent\nIdentifier={bundle_id}\nFormat=app bundle\nAuthority={authority}\n'
            f'Authority=Apple Worldwide Developer Relations Certification Authority\nAuthority=Apple Root CA\n'
            f'TeamIdentifier={team}\n')


def good_profile(bundle_id=ir.APP_ID):
    return {'TeamIdentifier': [ir.TEAM_ID],
            'Entitlements': {'application-identifier': f'{ir.TEAM_ID}.{bundle_id}', 'get-task-allow': False,
                             'com.apple.security.application-groups': [ir.APP_GROUP]}}


def good_info(bundle_id=ir.APP_ID):
    return {'CFBundleIdentifier': bundle_id, 'CFBundleShortVersionString': '1.0.0', 'CFBundleVersion': '12',
            'MinimumOSVersion': '17.0', 'DTPlatformName': 'iphoneos'}


class Checks(unittest.TestCase):
    def test_a_good_distribution_signature_has_no_problem(self):
        for name, bundle_id in (('app', ir.APP_ID), ('extension', ir.EXTENSION_ID)):
            self.assertEqual(ir.check_signature(name, bundle_id, details(bundle_id), good_entitlements(bundle_id)), [])
            self.assertEqual(ir.check_profile(name, bundle_id, good_profile(bundle_id)), [])
            self.assertEqual(ir.check_info(name, good_info(bundle_id), bundle_id, '1.0.0', '12'), [])

    def problems(self, **over):
        entitlements = {**good_entitlements(ir.APP_ID), **over.pop('entitlements', {})}
        entitlements = {key: value for key, value in entitlements.items() if value is not None}
        return ir.check_signature('app', ir.APP_ID, details(**over), entitlements)

    def test_each_signature_problem_is_reported(self):
        cases = [
            ({'authority': 'Apple Development: Example Developer (ABCDE12345)'}, 'Apple Distribution'),
            ({'authority': 'Developer ID Application: Minyu Gao (RKS6P2346W)'}, 'Apple Distribution'),
            ({'team': 'ZZZZZZZZZZ'}, 'team'),
            ({'bundle_id': 'com.crescentbrowser.ios.dev'}, 'signed as'),
            ({'entitlements': {'get-task-allow': True}}, 'get-task-allow'),
            ({'entitlements': {'com.apple.security.application-groups': None}}, 'App Group'),
            ({'entitlements': {'com.apple.security.application-groups': ['group.other']}}, 'App Group'),
            ({'entitlements': {'application-identifier': 'ZZZZZZZZZZ.com.crescentbrowser.ios'}}, 'application-identifier'),
            ({'entitlements': {'com.apple.developer.team-identifier': 'ZZZZZZZZZZ'}}, 'team-identifier'),
        ]
        for over, fragment in cases:
            with self.subTest(over=over):
                self.assertTrue(any(fragment in problem for problem in self.problems(**over)), self.problems(**over))

    def test_the_accepted_authority_names(self):
        self.assertEqual(self.problems(authority='iPhone Distribution: Minyu Gao (RKS6P2346W)'), [])

    def test_ad_hoc_output_without_a_team_is_refused(self):
        adhoc = 'Executable=/x\nIdentifier=com.crescentbrowser.ios\nSignature=adhoc\nTeamIdentifier=not set\n'
        self.assertTrue(ir.check_signature('app', ir.APP_ID, adhoc, {}))

    def test_profile_problems(self):
        for change, fragment in (({'ProvisionedDevices': ['x']}, 'not an App Store profile'),
                                 ({'ProvisionsAllDevices': True}, 'not an App Store profile'),
                                 ({'TeamIdentifier': ['ZZZZZZZZZZ']}, 'team'),
                                 ({'Entitlements': {**good_profile()['Entitlements'], 'get-task-allow': True}}, 'get-task-allow'),
                                 ({'Entitlements': {**good_profile()['Entitlements'], 'application-identifier': 'X.y'}}, 'is for'),
                                 ({'Entitlements': {'application-identifier': f'{ir.TEAM_ID}.{ir.APP_ID}'}}, ir.APP_GROUP)):
            with self.subTest(change=change):
                problems = ir.check_profile('app', ir.APP_ID, {**good_profile(), **change})
                self.assertTrue(any(fragment in problem for problem in problems), problems)

    def test_info_problems(self):
        for key, value in (('CFBundleShortVersionString', '1.0.1'), ('CFBundleVersion', '13'), ('MinimumOSVersion', '18.0'),
                           ('CFBundleIdentifier', 'com.example.x'), ('DTPlatformName', 'iphonesimulator')):
            with self.subTest(key=key):
                problems = ir.check_info('app', {**good_info(), key: value}, ir.APP_ID, '1.0.0', '12')
                self.assertTrue(any(key in problem for problem in problems), problems)

    def test_export_options(self):
        options = ir.export_options()
        self.assertEqual(options, {'method': 'app-store-connect', 'teamID': 'RKS6P2346W', 'signingStyle': 'automatic',
                                   'destination': 'export', 'manageAppVersionAndBuildNumber': False, 'uploadSymbols': True})
        self.assertEqual(plistlib.loads(plistlib.dumps(options)), options)  # a plist Xcode can read

    @unittest.skipUnless(sys.platform == 'darwin', 'codesign output')
    def test_real_codesign_output_of_an_ad_hoc_binary_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / 'ls'
            binary.write_bytes(Path('/bin/ls').read_bytes())
            binary.chmod(0o755)
            subprocess.run(['codesign', '--force', '--sign', '-', '--identifier', ir.APP_ID, binary], check=True,
                           capture_output=True)
            shown = subprocess.run(['codesign', '-dvv', binary], capture_output=True, text=True).stderr
        self.assertEqual(ir.parse_codesign(shown)[0], ir.APP_ID)
        problems = ir.check_signature('app', ir.APP_ID, shown, {})
        self.assertTrue(any('team' in problem for problem in problems))
        self.assertTrue(any('Apple Distribution' in problem for problem in problems))


class Stubs(unittest.TestCase):
    """`export` and `upload` with stand-ins for xcodebuild and xcrun that record their arguments."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        root = Path(self.temp.name)
        self.bin, self.keys, self.log = root / 'bin', root / 'keys', root / 'calls.log'
        self.bin.mkdir()
        self.keys.mkdir()
        (self.keys / f'AuthKey_{KEY_ID}.p8').write_text(P8_TEXT)
        for name, body in (('xcodebuild', 'case " $* " in *" -exportArchive "*) shift; while [ $# -gt 0 ]; do '
                                          'if [ "$1" = -exportPath ]; then mkdir -p "$2"; : > "$2/Crescent.ipa"; fi; shift; done;; esac\n'),
                           ('xcrun', '')):
            tool = self.bin / name
            tool.write_text('#!/bin/sh\necho "' + name + ' $*" >> "$STUB_LOG"\n' + body + 'exit "${STUB_EXIT:-0}"\n')
            tool.chmod(tool.stat().st_mode | stat.S_IXUSR)
        self.archive = root / 'Crescent.xcarchive'
        self.archive.mkdir()
        self.out = root / 'work' / 'ipa'
        self.env = {'PATH': f'{self.bin}:{os.environ["PATH"]}', 'STUB_LOG': str(self.log), 'DEVELOPER_DIR': str(root),
                    'ASC_KEY_ID': KEY_ID, 'ASC_ISSUER_ID': ISSUER, 'API_PRIVATE_KEYS_DIR': str(self.keys)}

    def tearDown(self):
        self.temp.cleanup()

    def main(self, *argv, **env):
        output = io.StringIO()
        with mock.patch.dict(os.environ, {**self.env, **env}), contextlib.redirect_stdout(output):
            code = ir.main(list(argv))
        return code, output.getvalue()

    def calls(self):
        return self.log.read_text().splitlines() if self.log.exists() else []

    def test_export_signs_with_the_key_and_never_shows_it(self):
        code, shown = self.main('export', '--archive', str(self.archive), '--output', str(self.out))
        self.assertEqual(code, 0, shown)
        (call,) = self.calls()
        for flag in ('-exportArchive', '-allowProvisioningUpdates', '-authenticationKeyPath', f'AuthKey_{KEY_ID}.p8',
                     '-authenticationKeyID', f'-authenticationKeyIssuerID {ISSUER}'):
            self.assertIn(flag, call)
        for secret in (KEY_ID, ISSUER, P8_TEXT):
            self.assertNotIn(secret, shown)
        self.assertIn('***', shown)
        options = plistlib.loads((self.out.parent / 'ExportOptions.plist').read_bytes())
        self.assertEqual(options['teamID'], ir.TEAM_ID)
        self.assertEqual(options['method'], 'app-store-connect')

    def test_export_fails_when_xcodebuild_does(self):
        code, shown = self.main('export', '--archive', str(self.archive), '--output', str(self.out), STUB_EXIT='1')
        self.assertEqual(code, 1)
        self.assertIn('::error::', shown)

    def test_export_needs_exactly_one_ipa(self):
        (self.bin / 'xcodebuild').write_text('#!/bin/sh\nexit 0\n')
        code, shown = self.main('export', '--archive', str(self.archive), '--output', str(self.out))
        self.assertEqual(code, 1)
        self.assertIn('expected one', shown)

    def test_the_key_must_be_there_and_well_formed(self):
        for env, fragment in (({'ASC_KEY_ID': ''}, 'ASC_KEY_ID'), ({'ASC_ISSUER_ID': 'nope'}, 'ASC_ISSUER_ID'),
                              ({'ASC_KEY_ID': 'ZZZZZZZZZZ'}, 'API key file'), ({'API_PRIVATE_KEYS_DIR': ''}, 'API key file')):
            with self.subTest(env=env):
                code, shown = self.main('export', '--archive', str(self.archive), '--output', str(self.out), **env)
                self.assertEqual(code, 1)
                self.assertIn(fragment, shown)
        self.assertEqual(self.calls(), [])

    def test_upload_validates_then_uploads(self):
        ipa = Path(self.temp.name) / 'Crescent.ipa'
        ipa.write_text('x')
        code, shown = self.main('upload', '--ipa', str(ipa))
        self.assertEqual(code, 0, shown)
        validate, upload = self.calls()
        self.assertIn('--validate-app', validate)
        self.assertIn('--upload-app', upload)
        for call in (validate, upload):
            self.assertIn(f'--api-key {KEY_ID} --api-issuer {ISSUER}', call)
        for secret in (KEY_ID, ISSUER, P8_TEXT):
            self.assertNotIn(secret, shown)

    def test_a_failed_validation_uploads_nothing(self):
        ipa = Path(self.temp.name) / 'Crescent.ipa'
        ipa.write_text('x')
        code, _ = self.main('upload', '--ipa', str(ipa), STUB_EXIT='1')
        self.assertEqual(code, 1)
        self.assertEqual(len(self.calls()), 1)
        self.assertIn('--validate-app', self.calls()[0])

    def test_validate_only_does_not_upload(self):
        ipa = Path(self.temp.name) / 'Crescent.ipa'
        ipa.write_text('x')
        code, _ = self.main('upload', '--ipa', str(ipa), '--validate-only')
        self.assertEqual(code, 0)
        self.assertEqual([('--validate-app' in call) for call in self.calls()], [True])


class Workflow(unittest.TestCase):
    def setUp(self):
        self.source = text(WORKFLOW)
        self.jobs = jobs(self.source)

    def test_it_starts_from_an_ios_tag_or_by_hand_and_nothing_else(self):
        on = section(self.source, 'on')
        self.assertIn("- 'ios-v*'", on)
        self.assertIn('workflow_dispatch:', on)
        self.assertNotIn('pull_request', on)
        self.assertNotIn('branches', on)
        self.assertNotIn("'browser-v", on)
        self.assertNotIn("'desktop-v", on)

    def test_a_tag_starts_one_run(self):
        self.assertNotIn("- 'ios-v*'", section(text(ROOT / '.github/workflows/release.yml'), 'on'))

    def test_the_jobs(self):
        self.assertEqual(list(self.jobs), ['source', 'archive', 'publish'])
        self.assertIn('needs: source', self.jobs['archive'])
        self.assertIn('needs: [source, archive]', self.jobs['publish'])
        self.assertIn("if: needs.source.outputs.release == 'true'", self.jobs['publish'])

    def test_only_the_publish_job_has_the_environment_and_the_secrets(self):
        for name, job in self.jobs.items():
            with self.subTest(job=name):
                if name == 'publish':
                    self.assertIn('environment: ios-release', job)
                    self.assertRegex(job, r'secrets\.ASC_KEY_P8')
                else:
                    self.assertNotIn('secrets.', job)
                    self.assertNotIn('environment:', job)

    def test_no_secret_in_the_job_environment_or_the_environment_file(self):
        publish = self.jobs['publish']
        self.assertNotRegex(publish, r'(?m)^    env:')  # a job-level env would hand it to every step
        for line in publish.splitlines():
            if 'GITHUB_ENV' in line:
                self.assertNotRegex(line, r'secrets\.|KEY_P8|KEY_ID|ISSUER|ASC_', line)  # a folder name is fine, a key or an id is not
        for step in re.split(r'(?m)^      - ', publish):
            if 'secrets.' in step and 'name: Write the App Store Connect API key' not in step:
                self.assertRegex(step, r'name: (Export|Validate)')  # the steps that need the identifiers, and no other

    def test_the_key_is_written_first_and_always_removed(self):
        publish = self.jobs['publish']
        self.assertLess(publish.index('name: Write the App Store Connect API key'), publish.index('ios_release.py export'))
        self.assertLess(publish.index('ios_release.py export'), publish.index('ios_release.py check-ipa'))
        self.assertLess(publish.index('ios_release.py check-ipa'), publish.index('ios_release.py upload'))
        last = publish[publish.index('name: Remove the key'):]
        self.assertIn('if: always()', last)
        self.assertIn('rm -rf "$API_PRIVATE_KEYS_DIR"', last)
        self.assertIn('umask 077', publish)

    def test_it_never_writes_to_the_repository_or_releases_anything(self):
        self.assertIn('permissions:\n  contents: read\n', self.source)
        code = '\n'.join(line for line in self.source.splitlines() if not line.lstrip().startswith('#'))
        for forbidden in ('contents: write', 'gh release', 'publish.py', 'submit'):
            self.assertNotIn(forbidden, code)

    def test_what_is_built_is_what_was_checked(self):
        archive = self.jobs['archive']
        self.assertIn('ref: ${{ needs.source.outputs.commit }}', archive)
        self.assertIn('VERSION: ${{ needs.source.outputs.version }}', archive)
        self.assertIn('BUILD_NUMBER: ${{ needs.source.outputs.build }}', archive)
        self.assertIn('ref: ${{ needs.source.outputs.commit }}', self.jobs['publish'])
        self.assertIn('BUILD_NUMBER: ${{ github.run_number }}', self.jobs['source'])
        self.assertIn('fetch-depth: 0', self.jobs['source'])

    def test_a_test_build_uploads_no_archive(self):
        archive = self.jobs['archive']
        self.assertEqual(archive.count("if: needs.source.outputs.release == 'true'"), 2)  # packing it and uploading it

    def test_xcodegen_is_pinned_by_its_checksum(self):
        archive = self.jobs['archive']
        self.assertRegex(archive, r'XCODEGEN_SHA256: [0-9a-f]{64}\n')
        self.assertIn('shasum -a 256 -c -', archive)
        self.assertLess(archive.index('shasum -a 256 -c -'), archive.index('unzip'))

    def test_ci_runs_this_test(self):
        self.assertIn('python3 -B tests/ios_release_test.py', text(ROOT / '.github/workflows/ci.yml'))


if __name__ == '__main__':
    unittest.main()
