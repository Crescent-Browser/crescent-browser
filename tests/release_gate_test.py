"""Publication-boundary tests; no native signing, upload, or browser launch.

A new release is made only under a desktop-v* tag; the first release, browser-v0.1.0, was made under the old name and stays
in the history that the build-number floor reads (see tools/release/tags.py)."""
import base64, copy, hashlib, importlib.util, json, os, subprocess, sys, tempfile, time, unittest
from pathlib import Path
from unittest.mock import patch
spec = importlib.util.spec_from_file_location('release_verify', Path(__file__).parents[1] / 'tools/release/verify.py')
verify = importlib.util.module_from_spec(spec); spec.loader.exec_module(verify)
ROOT = Path(__file__).parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import update_manifest as um

# A stand-in for `gh`: it answers the two calls the release run makes, from the releases in FAKE_GH.
FAKE_GH = """#!{python}
import json, os, shutil, sys
from pathlib import Path
root, args = Path(os.environ['FAKE_GH']), sys.argv[1:]
repo = 'Crescent-Browser/crescent-browser'
if args == ['api', '--paginate', '--slurp', f'repos/{{repo}}/releases?per_page=100']:
    sys.stdout.write((root / 'releases.json').read_text())
elif args[:2] == ['release', 'download'] and args[3:6] == ['--repo', repo, '--pattern'] and args[7] == '--output':
    shutil.copyfile(root / args[2] / args[6], args[8])
else:
    sys.exit(f'unexpected gh call: {{args}}')
"""


@unittest.skipUnless(um.available_backends() and os.name != 'nt', 'needs an Ed25519 backend and a POSIX fake gh')
class PreviousRelease(unittest.TestCase):
    """The build number must be above the last published release's, which the release run fetches itself."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.root = Path(self.temp.name)
        self.ed = um.backend(); self.private = self.ed.generate()
        self.keys = self.root / 'keys.json'
        self.keys.write_text(json.dumps({'schemaVersion': 1, 'keys': [{'keyId': 'test-key', 'status': 'active',
            'publicKey': base64.b64encode(self.ed.public_key(self.private)).decode()}]}))
        self.github = self.root / 'github'; self.github.mkdir(); self.releases = []
        (self.root / 'bin').mkdir(); (self.root / 'bin/gh').write_text(FAKE_GH.format(python=sys.executable))
        (self.root / 'bin/gh').chmod(0o755)
    def tearDown(self):
        self.temp.cleanup()
    def manifest(self, path, version, build, payload=b'dmg', age_days=0, private=None, tag=None):
        tag = tag or 'desktop-v' + version  # the release the manifest is published under
        name = f'Crescent-Browser-v{version}-macos-arm64.dmg'
        manifest = um.make_manifest(version=version, build=build, channel='stable', platform='macos', arch='arm64',
            url=verify.update_manifest_url(tag, name), size=len(payload),
            sha256=hashlib.sha256(payload).hexdigest(), minimum_system_version='15.4',
            release_notes=f'https://github.com/Crescent-Browser/crescent-browser/releases/tag/{tag}', rollout=1,
            issued_at=int(time.time()) - age_days * 86400)
        keys = um.load_keys(self.keys)
        if private:  # a signature under the pinned key's id by another key
            keys['test-key'] = {'publicKey': self.ed.public_key(private), 'status': 'active'}
        path.write_bytes(um.dumps(um.sign_envelope({'manifest': manifest, 'signatures': []}, 'test-key',
                                                   private or self.private, keys, self.ed)))
        return name
    def publish(self, tag, build=None, draft=False, prerelease=False, **manifest):
        assets = []
        (self.github / tag).mkdir()
        if build is not None:
            version = tag.split('-v', 1)[1]
            name = f'Crescent-Browser-v{version}-macos-arm64.dmg.update.json'
            self.manifest(self.github / tag / name, version, build, tag=tag, **manifest)
            assets = [{'name': name}]
        self.releases.append({'tag_name': tag, 'draft': draft, 'prerelease': prerelease, 'assets': assets})
    def fetch(self, *extra):
        # Two pages, as `gh api --paginate --slurp` returns them.
        (self.github / 'releases.json').write_text(json.dumps([self.releases[:2], self.releases[2:]]))
        output = self.root / 'previous.update.json'; output.unlink(missing_ok=True)
        env = dict(os.environ, FAKE_GH=str(self.github), PATH=str(self.root / 'bin') + os.pathsep + os.environ['PATH'])
        result = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/release/previous_manifest.py'), '--target',
                                 'macos-arm64', '--keys', str(self.keys), '--output', str(output), *extra],
                                env=env, capture_output=True, text=True)
        return result, (json.loads(output.read_text())['manifest'] if output.exists() else None)

    def test_the_highest_published_build_is_fetched_even_when_it_has_expired(self):
        self.publish('browser-v0.1.0', 7, age_days=200)      # the first release, under the old tag name
        self.publish('desktop-v0.2.0', 12, age_days=100)
        self.publish('desktop-v0.1.1', 8, age_days=10)       # published later, a lower build
        self.publish('desktop-v0.3.0', 40, draft=True)       # a draft is not out: nobody has its build
        self.publish('desktop-v0.3.1')                       # no macOS installer in it
        self.publish('ios-v9.0.0', 99)
        result, found = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((found['version'], found['build']), ('0.2.0', 12))
        self.assertEqual(verify.previous_build(self.root / 'previous.update.json', um.load_keys(self.keys)), 12)
        self.publish('desktop-v0.4.0', 13, prerelease=True)  # published, so installed somewhere
        self.assertEqual(self.fetch()[1]['build'], 13)

    def test_the_first_release_under_the_old_tag_name_is_still_the_last_release(self):
        # browser-v0.1.0 (build 1) is the only release: the next one must be build 2 or more, however it is named.
        self.publish('browser-v0.1.0', 1)
        self.publish('ios-v1.0.0', 99)
        result, found = self.fetch()
        self.assertEqual((result.returncode, found['version'], found['build']), (0, '0.1.0', 1), result.stderr)
        self.assertIn('browser-v0.1.0, build 1', result.stdout)
        result, found = self.fetch('--build', '2')
        self.assertEqual((result.returncode, found['build']), (0, 1), result.stderr)
        for build in ('1', '0'):
            with self.subTest(build=build):
                result, found = self.fetch('--build', build)
                self.assertEqual((result.returncode, found), (1, None))
                self.assertIn('is not above the last release', result.stderr)
                self.assertIn('browser-v0.1.0 is build 1', result.stderr)

    def test_no_earlier_release_needs_the_first_release_to_be_said(self):
        self.publish('browser-v0.1.0', 3, draft=True)
        self.publish('desktop-v0.1.1', 4, draft=True)
        self.publish('hub-v1.0.0')
        result, found = self.fetch()
        self.assertEqual((result.returncode, found), (1, None))
        self.assertIn('--first-release', result.stderr)
        result, found = self.fetch('--first-release')
        self.assertEqual((result.returncode, found), (0, None), result.stderr)

    def test_first_release_cannot_skip_the_comparison_once_there_is_one(self):
        self.publish('browser-v0.1.0', 3, age_days=300)
        result, found = self.fetch('--first-release')
        self.assertEqual((result.returncode, found), (1, None))
        self.assertIn('not the first release', result.stderr)

    def test_what_cannot_be_checked_stops_the_run(self):
        self.publish('browser-v0.1.0', 3)
        self.publish('desktop-v0.2.0', 9, private=self.ed.generate())
        result, found = self.fetch()
        self.assertEqual((result.returncode, found), (1, None))
        self.assertIn('bad-signature', result.stderr)
        self.releases[-1]['assets'] = []
        (self.github / 'browser-v0.1.0' / 'Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json').write_text('not json')
        self.assertEqual(self.fetch()[0].returncode, 1)
        (self.root / 'bin/gh').write_text('#!/bin/sh\necho "HTTP 502" >&2\nexit 1\n')
        for extra in ((), ('--first-release',)):  # a listing that fails is not an empty one
            result, found = self.fetch(*extra)
            self.assertEqual((result.returncode, found), (1, None))
            self.assertIn('HTTP 502', result.stderr)

    def test_an_expired_previous_manifest_bounds_the_build_without_blocking(self):
        previous = self.root / 'old.update.json'
        self.manifest(previous, '0.1.0', 50, age_days=400)
        release = self.root / 'release-input'; release.mkdir()
        for build, ok in ((51, True), (50, False), (1, False)):
            name = self.manifest(release / 'new.json', '0.2.0', build, payload=b'new')
            (release / 'new.json').replace(release / (name + '.update.json'))
            (release / name).write_bytes(b'new')
            data = {'tag': 'desktop-v0.2.0', 'targets': {'macos-arm64': {'file': name, 'sha256': hashlib.sha256(b'new').hexdigest()}}}
            with self.subTest(build=build):
                if ok:
                    verify.verify_update_manifests(release, data, self.keys, previous=previous)
                else:
                    with self.assertRaisesRegex(ValueError, 'rollback'):
                        verify.verify_update_manifests(release, data, self.keys, previous=previous)
        # Only expiry is overlooked: the signature must still verify.
        self.manifest(previous, '0.1.0', 50, age_days=400, private=self.ed.generate())
        with self.assertRaisesRegex(ValueError, 'bad-signature'):
            verify.previous_build(previous, um.load_keys(self.keys))
        previous.write_text('{"manifest": [], "signatures": []}')
        with self.assertRaisesRegex(ValueError, 'does not verify'):
            verify.previous_build(previous, um.load_keys(self.keys))

    def test_the_macos_check_needs_the_previous_manifest_or_the_first_release(self):
        release = self.root / 'release-input'; release.mkdir()
        name = self.manifest(release / 'new.json', '0.2.0', 5)
        (release / 'new.json').replace(release / (name + '.update.json')); (release / name).write_bytes(b'dmg')
        (release / 'release-input.json').write_text(json.dumps({'tag': 'desktop-v0.2.0', 'sourceCommit': 'a' * 40,
            'buildType': 'official', 'componentBuild': False,
            'targets': {'macos-arm64': {'file': name, 'sha256': hashlib.sha256(b'dmg').hexdigest()}}}))
        previous = self.root / 'old.update.json'; self.manifest(previous, '0.1.0', 4)
        env = {k: v for k, v in os.environ.items() if k != 'MACOS_TEAM_ID'}
        def run(*extra):
            return subprocess.run([sys.executable, '-B', str(ROOT / 'tools/release/verify.py'), str(release), '--tag',
                'desktop-v0.2.0', '--commit', 'a' * 40, '--platform', 'macos', '--update-keys', str(self.keys), *extra],
                capture_output=True, text=True, env=env)
        neither = run()
        self.assertNotEqual(neither.returncode, 0)
        self.assertNotIn('Verified update manifest', neither.stdout)
        self.assertIn('--previous-manifest', neither.stderr)
        for extra in (('--previous-manifest', str(previous)), ('--first-release',)):
            with self.subTest(extra=extra[0]):
                self.assertIn('Verified update manifest', run(*extra).stdout)
        both = run('--previous-manifest', str(previous), '--first-release')
        self.assertNotIn('Verified update manifest', both.stdout)

class TagFamilies(unittest.TestCase):
    """tools/release/tags.py: the one definition of the two desktop tag families (desktop-v* makes releases; browser-v* is
    the first release's old name and is read as history only)."""
    def test_a_new_release_is_made_only_under_desktop_v(self):
        import make_dmg, tags
        self.assertEqual(tags.new_version('desktop-v0.1.1'), 'v0.1.1')
        self.assertEqual(tags.new_bare_version('desktop-v10.20.30'), '10.20.30')
        self.assertEqual(tags.tag_for('0.1.1'), 'desktop-v0.1.1')
        self.assertEqual(tags.new_version(tags.tag_for('3.14.15')), 'v3.14.15')
        # The bounds make_dmg.py enforces after the build: each part is 0 or 1-5 digits without a leading zero.
        for tag in ['desktop-v0.0.0', 'desktop-v99999.99999.99999', 'desktop-v10.0.10']:
            with self.subTest(tag=tag):
                self.assertEqual(tags.new_version(tag), tag[len('desktop-'):])
                self.assertTrue(make_dmg.VERSION.fullmatch(tags.new_bare_version(tag)))
        for tag in ['browser-v0.1.0', 'ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'v0.1.0', 'desktop-v0.1', 'desktop-v0.1.0-rc.1',
                    'desktop-v0.1.0+1', 'Desktop-v0.1.0', 'xdesktop-v0.1.0', 'desktop-0.1.0', 'desktop-v0.1.0\n', 'desktop-v0.1.0 ',
                    'desktop-v\u0661.0.0', 'desktop-v0.01.1', 'desktop-v01.0.0', 'desktop-v0.1.00', 'desktop-v0.100000.1',
                    'desktop-v100000.0.0', 'browser-v0.01.0', '', None, 7]:  # (\u0661 is an Arabic-Indic digit: \d would take it, [0-9] does not)
            with self.subTest(tag=tag):
                self.assertIsNone(tags.new_version(tag))
                with self.assertRaises(ValueError):
                    tags.new_bare_version(tag)
    def test_history_reads_both_families_and_nothing_else(self):
        import tags
        for tag, version in {'desktop-v0.1.1': 'v0.1.1', 'browser-v0.1.0': 'v0.1.0', 'browser-v12.0.3': 'v12.0.3'}.items():
            with self.subTest(tag=tag):
                self.assertEqual(tags.history_version(tag), version)
        self.assertEqual(tags.legacy_version('browser-v0.1.0'), 'v0.1.0')
        self.assertIsNone(tags.legacy_version('desktop-v0.1.1'))
        for tag in ['ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'v0.1.0', 'browser-v0.1', 'browser-v0.1.0-rc.1', 'xbrowser-v0.1.0',
                    'browser-0.1.0', 'browser-v0.1.0\n', 'desktop-browser-v0.1.0', '', None]:
            with self.subTest(tag=tag):
                self.assertIsNone(tags.history_version(tag))
    def test_the_installer_name_and_the_manifest_url_follow_the_tag_they_are_published_under(self):
        # Installer names carry the bare version under both families; the download URL carries the actual tag.
        for tag in ['browser-v0.1.0', 'desktop-v0.1.0']:
            with self.subTest(tag=tag):
                expect = verify.previous_expectation('macos-arm64', tag)
                self.assertEqual(expect['version'], '0.1.0')
                self.assertEqual(expect['url'], f'https://github.com/Crescent-Browser/crescent-browser/releases/download/{tag}/'
                                 'Crescent-Browser-v0.1.0-macos-arm64.dmg')
        for tag in ['ios-v1.0.0', 'v0.1.0', 'browser-v0.1']:
            with self.subTest(tag=tag), self.assertRaisesRegex(ValueError, 'Not a stable desktop tag'):
                verify.previous_expectation('macos-arm64', tag)

class ReleaseGate(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.root = Path(self.temp.name)
        self.tag = 'desktop-v0.1.0'; self.commit = 'a' * 40
        self.filename = 'Crescent-Browser-v0.1.0-macos-arm64.dmg'
        self.payload = b'not an installer; contract-only fixture'
        (self.root / self.filename).write_bytes(self.payload)
        self.data = {'tag': self.tag, 'sourceCommit': self.commit, 'buildType': 'official', 'componentBuild': False, 'targets': {'macos-arm64': {'file': self.filename, 'sha256': hashlib.sha256(self.payload).hexdigest()}}}
    def tearDown(self):
        self.temp.cleanup()
    def write(self):
        (self.root / 'release-input.json').write_text(json.dumps(self.data))
    def inspect(self):
        self.write(); return verify.inspect(self.root, self.tag, self.commit)
    def test_contract_then_requires_real_platform_verification(self):
        self.assertEqual(self.inspect()['tag'], self.tag)
        with patch.dict(os.environ, {'MACOS_TEAM_ID': ''}), self.assertRaises(ValueError):
            verify.verify_platform(self.root, self.data, 'macos')
    def test_an_unsigned_windows_installer_passes_only_when_it_is_asked_for(self):
        data = {'targets': {'windows-x64': {'file': 'Crescent-Browser-v0.1.0-windows-x64.exe', 'sha256': ''}}}
        with patch.dict(os.environ, {'WINDOWS_SIGNER_SHA256': ''}), patch.object(verify.subprocess, 'run') as run, \
                patch('builtins.print'):
            with self.assertRaisesRegex(ValueError, 'WINDOWS_SIGNER_SHA256'):
                verify.verify_platform(self.root, data, 'windows')
            run.assert_not_called()
            verify.verify_platform(self.root, data, 'windows', unsigned_windows=True)
        self.assertIn("-ne 'NotSigned'", run.call_args.args[0][-1])  # a broken or foreign signature is no unsigned installer
        self.assertTrue(run.call_args.kwargs['check'])
    def test_a_windows_installer_needs_its_update_manifest_too(self):
        installer = 'Crescent-Browser-v0.1.0-windows-x64.exe'
        data = {'tag': self.tag, 'targets': {'windows-x64': {'file': installer, 'sha256': '0' * 64}}}
        (self.root / 'keys.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'Missing regular update manifest: ' + installer):
            verify.verify_update_manifests(self.root, data, self.root / 'keys.json')
        self.assertEqual(verify.verify_update_manifests(self.root, data, self.root / 'keys.json', platform='macos'), [])  # each platform checks its own
        result = subprocess.run([sys.executable, str(ROOT / 'tools/release/verify.py'), str(self.root), '--tag', self.tag, '--commit', self.commit,
                                 '--platform', 'windows'], capture_output=True, text=True)
        self.assertIn('needs --previous-manifest or --first-release', result.stderr)
    def test_only_the_windows_check_takes_the_unsigned_choice(self):
        result = subprocess.run([sys.executable, str(ROOT / 'tools/release/verify.py'), str(self.root), '--tag', self.tag, '--commit', self.commit,
                                 '--platform', 'macos', '--first-release', '--unsigned-windows'], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('--unsigned-windows is for --platform windows', result.stderr)
    def test_the_release_app_needs_the_release_names_and_data_folder(self):
        release = dict(verify.PRODUCTION_NAMES)
        self.assertEqual(release, {'CrProductDirName': 'Crescent', 'CFBundleName': 'Crescent',
                                   'CFBundleDisplayName': 'Crescent Browser'})
        self.assertEqual(verify.production_name_problems(release), [])
        for key in release:
            for value in ('Crescent Dev', 'Crescent QA', None):
                with self.subTest(key=key, value=value):
                    info = dict(release)
                    if value is None:
                        del info[key]
                    else:
                        info[key] = value
                    problems = verify.production_name_problems(info)
                    self.assertEqual(len(problems), 1)
                    self.assertTrue(problems[0].startswith(key))
    def test_rejects_component_and_development_builds(self):
        for field, value in [('componentBuild', True), ('buildType', 'qa'), ('buildType', 'development')]:
            with self.subTest(field=field, value=value):
                original = copy.deepcopy(self.data); self.data[field] = value
                with self.assertRaises(ValueError): self.inspect()
                self.data = original
    def test_rejects_other_commit(self):
        self.data['sourceCommit'] = 'b' * 40
        with self.assertRaises(ValueError): self.inspect()
    def test_rejects_modified_binary(self):
        (self.root / self.filename).write_bytes(b'modified')
        with self.assertRaises(ValueError): self.inspect()
    def test_rejects_path_traversal(self):
        self.data['targets']['macos-arm64']['file'] = '../other.dmg'
        with self.assertRaises(ValueError): self.inspect()
    def test_rejects_symlink(self):
        (self.root / self.filename).unlink(); (self.root / 'other').write_bytes(self.payload)
        (self.root / self.filename).symlink_to('other')
        with self.assertRaises(ValueError): self.inspect()
    def test_rejects_source_only_and_unknown_platforms(self):
        self.data['targets'] = {}
        with self.assertRaises(ValueError): self.inspect()
        self.data['targets'] = {'ios-arm64': {}}
        with self.assertRaises(ValueError): self.inspect()
    def test_rejects_prerelease_tag(self):
        self.tag = 'desktop-v1.0.0-beta.1'; self.data['tag'] = self.tag
        with self.assertRaises(ValueError): self.inspect()
    def test_macos_installers_need_pinned_update_keys_and_a_manifest(self):
        with self.assertRaisesRegex(ValueError, 'update-signing-keys.json'):
            verify.verify_update_manifests(self.root, self.inspect(), self.root / 'no-keys.json')
        (self.root / 'keys.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'Missing regular update manifest'):
            verify.verify_update_manifests(self.root, self.inspect(), self.root / 'keys.json')
    def test_only_a_desktop_tag_makes_the_desktop_release(self):
        for tag in ['v0.1.0', 'ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'desktop-0.1.0', 'xdesktop-v0.1.0', 'Desktop-v0.1.0',
                    'desktop-v0.1', 'desktop-v0.1.0\n', 'desktop-v0.1.0-rc.1']:
            with self.subTest(tag=tag):
                self.tag = tag; self.data['tag'] = tag
                with self.assertRaises(ValueError): self.inspect()
    def test_the_old_tag_name_cannot_make_a_new_release(self):
        # browser-v0.1.0 was the first release's name; a release is no longer made under it, with any of its files.
        for tag in ['browser-v0.1.0', 'browser-v0.1.1', 'browser-v1.0.0']:
            with self.subTest(tag=tag):
                self.tag = tag; self.data['tag'] = tag
                with self.assertRaisesRegex(ValueError, r'desktop-vMAJOR\.MINOR\.PATCH.*browser-v\* is the first release'):
                    self.inspect()
    def test_installer_names_carry_the_version_not_the_tag_prefix(self):
        self.data['targets']['macos-arm64']['file'] = 'Crescent-Browser-' + self.tag + '-macos-arm64.dmg'
        with self.assertRaises(ValueError): self.inspect()
    def test_source_step_accepts_only_a_desktop_tag_before_anything_else(self):
        script = str(Path(__file__).parents[1] / 'tools/release/source.py')
        def run(tag):
            env = {k: v for k, v in os.environ.items() if not k.startswith('GITHUB_')}
            env.update(GH_REPO='Crescent-Browser/crescent-browser', RELEASE_TAG=tag, PLATFORMS='macos', BUILD_NUMBER='1')
            return subprocess.run([sys.executable, '-B', script], env=env, capture_output=True, text=True)
        for tag in ['v0.1.0', 'ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'desktop-v0.1', 'desktop-v0.1.0-rc.1']:
            with self.subTest(tag=tag):
                result = run(tag)
                self.assertNotEqual(result.returncode, 0); self.assertIn('desktop tag', result.stderr)
                self.assertNotIn('old name', result.stderr)
        for tag in ['browser-v0.1.0', 'browser-v0.1.1']:  # the first release's old name: refused, and the message says why
            with self.subTest(tag=tag):
                result = run(tag)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('desktop tag', result.stderr); self.assertIn('desktop-vMAJOR.MINOR.PATCH', result.stderr)
                self.assertIn('browser-v* is the old name of the first release', result.stderr)
        accepted = run('desktop-v0.1.1')  # passes the tag check, then stops: the run was not dispatched from the tag
        self.assertNotEqual(accepted.returncode, 0); self.assertIn('Use workflow from', accepted.stderr)
    def test_rejects_unexpected_metadata_before_it_can_be_published(self):
        self.data['unreviewedField'] = 'not part of the release contract'
        with self.assertRaises(ValueError): self.inspect()

if __name__ == '__main__': unittest.main()
