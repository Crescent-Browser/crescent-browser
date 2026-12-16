"""Release builder tests: the whole pipeline on a small synthetic app, ad-hoc signed,
with a fake `xcrun` for notarization and throwaway update keys; and the staged
release checked by tools/release/verify.py (update manifest signature and DMG hash)."""
import base64
import hashlib
import importlib.util
import io
import json
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402
from notarize_test import FAKE, SUBMISSION  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402
import build_release  # noqa: E402
import sign_apply  # noqa: E402
from audit import Log  # noqa: E402

TOOL = ROOT / 'tools/release/build_release.py'
BACKEND = unittest.skipUnless(um.available_backends(), 'no Ed25519 backend')
MAC = unittest.skipUnless(fixtures.is_macos() and fixtures.has_tools('hdiutil', 'codesign', 'clang', 'lipo'),
                          'needs macOS with hdiutil, codesign, clang and lipo')
COMMIT = 'c' * 40


def quiet():
    return Log('test', stream=io.StringIO())


def make_keys(directory, ed):
    private = ed.generate()
    key = Path(directory) / 'update.pem'
    key.write_text(private)
    keys = Path(directory) / 'update-signing-keys.json'
    keys.write_text(json.dumps({'schemaVersion': 1, 'keys': [
        {'keyId': 'test-key', 'publicKey': base64.b64encode(ed.public_key(private)).decode(), 'status': 'active'}]}))
    return key, keys


@BACKEND
class StagedReleaseIsVerified(unittest.TestCase):
    """stage_release output passes verify.py; each tampering is caught."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.ed = um.backend()
        self.key, self.keys = make_keys(self.root, self.ed)
        self.dmg = self.root / 'Crescent-0.1.0-arm64.dmg'
        self.dmg.write_bytes(b'stand-in disk image for the staging contract')
        self.stage(build_release.release_file('0.1.0', 'arm64'))

    def tearDown(self):
        self.temp.cleanup()

    def manifest(self, url, **changes):
        fields = dict(version='0.1.0', build=1, channel='stable', platform='macos', arch='arm64', url=url,
                      size=self.dmg.stat().st_size, sha256=um.file_sha256(self.dmg), minimum_system_version='15.4',
                      release_notes='https://github.com/Crescent-Browser/crescent-browser/releases/tag/desktop-v0.1.0',
                      rollout=1)
        fields.update(changes)
        envelope = um.sign_envelope({'manifest': um.make_manifest(**fields), 'signatures': []}, 'test-key',
                                    self.key.read_text(), um.load_keys(self.keys), self.ed)
        path = self.root / 'manifest.update.json'
        path.write_bytes(um.dumps(envelope))
        return path

    def stage(self, name, **changes):
        manifest = self.manifest(release_verify.update_manifest_url('desktop-v0.1.0', name), **changes)
        self.input = self.root / 'release-input'
        self.data = build_release.stage_release(self.input, self.dmg, manifest, '0.1.0', 'arm64', COMMIT, self.keys,
                                                quiet())

    def check(self):
        release_verify.inspect(self.input, 'desktop-v0.1.0', COMMIT)
        return release_verify.verify_update_manifests(self.input, self.data, self.keys)

    def test_the_staged_folder_passes_the_release_verifier(self):
        name = 'Crescent-Browser-v0.1.0-macos-arm64.dmg'
        self.assertEqual(sorted(p.name for p in self.input.iterdir()),
                         [name, name + '.update.json', 'release-input.json'])
        self.assertEqual([p.name for p in self.check()], [name + '.update.json'])

    def test_a_changed_installer_fails_both_hash_checks(self):
        (self.input / 'Crescent-Browser-v0.1.0-macos-arm64.dmg').write_bytes(b'tampered')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            release_verify.inspect(self.input, 'desktop-v0.1.0', COMMIT)
        with self.assertRaisesRegex(ValueError, 'size-mismatch|sha256-mismatch'):
            release_verify.verify_update_manifests(self.input, self.data, self.keys)

    def test_a_changed_manifest_fails_its_signature(self):
        path = self.input / 'Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json'
        envelope = json.loads(path.read_text())
        envelope['manifest']['rollout'] = 0.5
        path.write_text(json.dumps(envelope))
        with self.assertRaisesRegex(ValueError, 'bad-signature'):
            self.check()

    def test_missing_manifest_or_keys_are_refused(self):
        with self.assertRaisesRegex(ValueError, 'update-signing-keys.json'):
            release_verify.verify_update_manifests(self.input, self.data, self.root / 'absent.json')
        (self.input / 'Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing regular update manifest'):
            self.check()

    def test_a_manifest_for_another_url_or_channel_is_refused(self):
        with self.assertRaisesRegex(build_release.BuildError, 'wrong-target'):
            self.stage('Crescent-Browser-v0.1.0-macos-x64.dmg')
        with self.assertRaisesRegex(build_release.BuildError, 'wrong-target'):
            self.stage(build_release.release_file('0.1.0', 'arm64'), channel='beta')

    def test_an_unpinned_key_is_refused(self):
        other = um.backend().generate()
        other_keys = self.root / 'other.json'
        other_keys.write_text(json.dumps({'schemaVersion': 1, 'keys': [
            {'keyId': 'test-key', 'publicKey': base64.b64encode(self.ed.public_key(other)).decode(),
             'status': 'active'}]}))
        with self.assertRaisesRegex(ValueError, 'bad-signature'):
            release_verify.verify_update_manifests(self.input, self.data, other_keys)

    def pin(self, public_raw, key_id='vector-key'):
        path = self.root / 'pinned.json'
        path.write_text(json.dumps({'schemaVersion': 1, 'keys': [
            {'keyId': key_id, 'publicKey': base64.b64encode(public_raw).decode(), 'status': 'active'}]}))
        return path

    def test_a_published_test_key_cannot_be_pinned(self):
        vectors = json.loads((ROOT / 'tests/fixtures/update-manifest-vectors.json').read_text())
        published = base64.b64decode(vectors['keys']['keys'][0]['publicKey'])
        with self.assertRaisesRegex(ValueError, 'published test key'):
            release_verify.verify_update_manifests(self.input, self.data, self.pin(published))
        rfc = bytes.fromhex(vectors['rfc8032Test2']['publicKey'])
        with self.assertRaisesRegex(ValueError, 'published test key'):
            release_verify.verify_update_manifests(self.input, self.data, self.pin(rfc))
        # A key that is not published goes on to the signature check, which fails here (another key under the id).
        with self.assertRaisesRegex(ValueError, 'bad-signature'):
            release_verify.verify_update_manifests(self.input, self.data, self.pin(self.ed.public_key(self.ed.generate()), 'test-key'))

    def test_the_build_must_be_higher_than_the_last_releases(self):
        # The staged manifest is build 1.
        for build, ok in ((0, True), (1, False), (7, False)):
            previous = self.root / f'previous-{build}.update.json'
            if build:
                manifest = self.manifest(release_verify.update_manifest_url('desktop-v0.1.0', 'Crescent-Browser-v0.1.0-macos-arm64.dmg'),
                                         build=build)
                previous.write_bytes(manifest.read_bytes())
            else:
                previous = None
            with self.subTest(previous=build):
                if ok:
                    release_verify.verify_update_manifests(self.input, self.data, self.keys, previous=previous)
                else:
                    with self.assertRaisesRegex(ValueError, 'rollback'):
                        release_verify.verify_update_manifests(self.input, self.data, self.keys, previous=previous)
        broken = self.root / 'broken.update.json'
        broken.write_text('{"manifest": {}, "signatures": []}')
        with self.assertRaisesRegex(ValueError, 'previous release manifest does not verify'):
            release_verify.verify_update_manifests(self.input, self.data, self.keys, previous=broken)

    def test_the_verify_command_checks_manifests_before_the_platform_checks(self):
        def verify_command():
            env = {k: v for k, v in os.environ.items() if k != 'MACOS_TEAM_ID'}
            return subprocess.run([sys.executable, '-B', str(ROOT / 'tools/release/verify.py'), str(self.input),
                                   '--tag', 'desktop-v0.1.0', '--commit', COMMIT, '--platform', 'macos',
                                   '--update-keys', str(self.keys), '--first-release'], capture_output=True, text=True,
                                  env=env)
        result = verify_command()
        self.assertIn('Verified update manifest signatures and installer hashes', result.stdout)
        self.assertIn('MACOS_TEAM_ID', result.stderr)  # the DMG/codesign/notarization checks still follow
        self.assertNotEqual(result.returncode, 0)
        path = self.input / 'Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json'
        path.write_text(path.read_text().replace('"build":1', '"build":2'))
        result = verify_command()
        self.assertNotIn('Verified update manifest', result.stdout)
        self.assertIn('bad-signature', result.stderr)


def run_tool(*args, env=None):
    return subprocess.run([sys.executable, '-B', str(TOOL), *map(str, args)], capture_output=True, text=True,
                          env={**os.environ, **(env or {})})


class DryRun(unittest.TestCase):
    def test_a_dry_run_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = fixtures.build_app(Path(tmp) / 'src', minimum_system='15.4')
            work = Path(tmp) / 'work'
            result = run_tool('--app', app, '--work-dir', work, '--version', '0.1.0', '--build', 3, '--arch', 'arm64',
                              '--steps', 'plan,sign,dmg,notarize,manifest')
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertFalse(work.exists())
            self.assertIn('codesign --force --timestamp=none --sign -', result.stdout)
            self.assertIn('hdiutil create', result.stdout)
            self.assertIn('nothing was run or written', result.stdout)

    def test_preflight_refuses_to_stage_a_development_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = fixtures.build_app(Path(tmp) / 'src', minimum_system='15.4')
            work = Path(tmp) / 'work'
            result = run_tool('--app', app, '--work-dir', work, '--version', '0.1.0', '--build', 3, '--arch', 'arm64',
                              '--execute')
            self.assertEqual(result.returncode, 1)
            self.assertIn('not the production identity', result.stdout)
            self.assertIn('needs --source-commit', result.stdout)
            self.assertIn('ad-hoc builds are never staged', result.stdout)
            self.assertIn('--previous-manifest (the last release\'s update manifest) or --first-release', result.stdout)
            self.assertEqual([p.name for p in work.iterdir()], ['build-release.log.jsonl'])  # only the audit log

    def test_a_release_must_have_the_release_names_and_data_folder(self):
        # Right identifier and version, but a development copy's data folder and names: never staged.
        for key, value in (('CrProductDirName', 'Crescent Dev'), ('CFBundleName', 'Crescent Dev'),
                           ('CFBundleDisplayName', 'Crescent Dev')):
            with self.subTest(key), tempfile.TemporaryDirectory() as tmp:
                app = fixtures.build_app(Path(tmp) / 'src', minimum_system='15.4', bundle_id='com.crescentbrowser.macos',
                                         version='0.1.0')
                plist = app / 'Contents/Info.plist'
                info = plistlib.loads(plist.read_bytes())
                info[key] = value
                plist.write_bytes(plistlib.dumps(info))
                result = run_tool('--app', app, '--work-dir', Path(tmp) / 'work', '--version', '0.1.0', '--build', 3,
                                  '--arch', 'arm64', '--execute')
                self.assertEqual(result.returncode, 1)
                self.assertIn(f"{key} is 'Crescent Dev', not", result.stdout)
                self.assertNotIn('not the production identity', result.stdout)

    def test_the_work_directory_may_not_be_in_the_build_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = fixtures.build_app(Path(tmp) / 'src', minimum_system='15.4')
            result = run_tool('--app', app, '--work-dir', Path(tmp) / '.cache/chromium/src/out/w', '--version', '0.1.0',
                              '--build', 3, '--arch', 'arm64', '--steps', 'plan')
            self.assertEqual(result.returncode, 1)
            self.assertIn('outside the compiler output', result.stdout)


@MAC
@BACKEND
class Pipeline(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-release-test-')
        self.root = Path(self.temp.name)
        self.app = fixtures.build_app(self.root / 'src', real_code=True, bundle_id='com.crescentbrowser.macos',
                                      version='0.1.0', minimum_system='15.4')
        self.key, self.keys = make_keys(self.root, um.backend())
        self.work = self.root / 'work'
        self.build_args = self.root / 'args.gn'
        self.build_args.write_text('is_component_build=false\nis_official_build=true\n')
        # Every run is bound from its first step (the commit, the build job's record, the archive it names and the settings),
        # as the release workflow gives them; a work directory started without them could never be staged. The app that is signed is the
        # one extracted from the archive, and --app, given beside it, must be the very same tree.
        self.archive = fixtures.app_archive(self.app, self.root)  # a real archive of the app: it is what is extracted and signed
        self.record = fixtures.build_record(self.root / 'build.json', self.archive, self.build_args, COMMIT)
        self.common = ['--app', self.app, '--work-dir', self.work, '--version', '0.1.0', '--build', 5,
                       '--arch', 'arm64', '--volume-name', 'Crescent Test', '--update-key-id', 'test-key',
                       '--update-private-key', self.key, '--update-keys', self.keys,
                       '--build-args', self.build_args, '--source-commit', COMMIT, '--build-record', self.record,
                       '--app-archive', self.archive]

    def tearDown(self):
        self.temp.cleanup()

    def test_ad_hoc_pipeline_then_fake_notarization_and_staging(self):
        before = fixtures_tree(self.app)
        refused = run_tool(*self.common, '--steps', 'plan,sign,dmg,notarize,manifest', '--execute')
        self.assertEqual(refused.returncode, 1, refused.stdout)  # the update key does not sign for an ad-hoc image
        self.assertIn('a release needs a real identity', refused.stdout)
        self.assertFalse((self.work / 'manifest').exists())
        first = run_tool(*self.common, '--allow-unvetted-manifest', '--steps', 'plan,sign,dmg,notarize,manifest',
                         '--execute')
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        self.assertIn('notarize: skipped', first.stdout)
        dmg = self.work / 'dmg/Crescent-0.1.0-arm64.dmg'
        manifest = self.work / 'manifest/Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json'
        self.assertTrue(dmg.is_file() and manifest.is_file())
        um.verify(manifest.read_bytes(), um.load_keys(self.keys), installed_build=4, file=dmg)
        self.assertEqual(fixtures_tree(self.app), before, 'the source app was modified')

        second = run_tool(*self.common, '--allow-unvetted-manifest', '--steps', 'plan,sign,dmg,notarize,manifest',
                          '--execute')
        self.assertEqual(second.returncode, 0, second.stdout)
        for step in ('sign: up-to-date', 'make-dmg] result: up-to-date', 'manifest: up-to-date'):
            self.assertIn(step, second.stdout)

        # The protected builder's half. A Developer ID identity over the ad-hoc signed copy is refused: the
        # builder looks at what was signed, not at what it is told.
        bin_dir, state = self.root / 'bin', self.root / 'xcrun-state'
        bin_dir.mkdir()
        state.mkdir()
        (bin_dir / 'xcrun').write_text(FAKE.format(python=sys.executable, submission=SUBMISSION))
        (bin_dir / 'xcrun').chmod(0o755)
        unstapled = make_dmg_digest(dmg)
        # The fake xcrun first; then wherever the working openssl/node live (/usr/bin's LibreSSL lacks Ed25519).
        tools = [str(Path(shutil.which(name)).parent) for name in ('openssl', 'node') if shutil.which(name)]
        env = {'PATH': os.pathsep.join([str(bin_dir), *tools, '/usr/bin', '/bin', '/usr/sbin', '/sbin']), 'FAKE_XCRUN_STATE': str(state),
               'CRESCENT_NOTARY_KEYCHAIN_PROFILE': 'secret-profile-abc'}
        identity = build_release.IDENTITY  # the builder signs with Crescent's one identity only (release_identity_test.py)
        release = ['--identity', identity, '--team-id', build_release.TEAM_ID, '--build-args', self.build_args,
                   '--steps', 'notarize,manifest,stage', '--source-commit', COMMIT, '--execute', '--first-release']
        third = run_tool(*self.common, *release, env=env)
        self.assertEqual(third.returncode, 1, third.stdout)
        self.assertIn('was signed with', third.stdout)
        self.assertFalse((self.work / 'release-input').exists())
        self.assertEqual(make_dmg_digest(dmg), unstapled)  # nothing was notarized

        # With the signed copy's record saying that identity (the one thing a test cannot make: a real signature;
        # the signing check itself is stubbed, everything else runs), the rest of the chain goes through. The dmg step is part of it
        # now: it signs the image before it is notarized, and the manifest and stage refuse an image whose signature was never
        # recorded. The image's code signature is stubbed the same way (a real one needs the Developer ID key, and a stand-in
        # that changed this real image's bytes would corrupt it: tests/release_builder_flow_test.py runs the sequence with one).
        saved = json.loads((self.work / 'state.json').read_text())
        saved['sign']['inputs']['identity'] = identity
        (self.work / 'state.json').write_text(json.dumps(saved))
        with mock.patch.object(build_release.sign_apply, 'apply', return_value={}), \
                mock.patch.object(build_release.sign_apply, 'sign_image', return_value={'status': 'signed'}) as signing, \
                mock.patch.object(build_release.sign_apply, 'check_image_signature', return_value={}), \
                mock.patch.dict(os.environ, env), io.StringIO() as out, mock.patch('sys.stdout', out):
            code = build_release.main([str(a) for a in (*self.common, *release[:6], '--steps', 'dmg,notarize,manifest,stage',
                                                        *release[8:])])
            output = out.getvalue()
        self.assertEqual(signing.call_count, 1)  # the image is signed once, with the one identity and its team
        self.assertEqual((signing.call_args.args[1], signing.call_args.kwargs['team_id']), (identity, build_release.TEAM_ID))
        self.assertEqual(code, 0, output)
        self.assertNotIn('secret-profile-abc', output + (self.work / 'build-release.log.jsonl').read_text())
        self.assertNotEqual(make_dmg_digest(dmg), unstapled)  # the fake stapler appended its ticket
        self.assertEqual((self.work / 'dmg/Crescent-0.1.0-arm64.dmg.sha256').read_text().split()[0],
                         make_dmg_digest(dmg))
        staged = self.work / 'release-input'
        data = release_verify.inspect(staged, 'desktop-v0.1.0', COMMIT)
        release_verify.verify_update_manifests(staged, data, self.keys)
        self.assertEqual(data['targets']['macos-arm64']['sha256'], make_dmg_digest(dmg))
        self.assertEqual((data['buildType'], data['componentBuild']), ('official', False))
        log = [json.loads(line) for line in (self.work / 'build-release.log.jsonl').read_text().splitlines()]
        self.assertEqual({e['tool'] for e in log}, {'build-release', 'sign-apply', 'make-dmg', 'notarize'})

        # The image changed after it was notarized (its notarization no longer holds): the manifest and stage refuse.
        dmg.write_bytes(dmg.read_bytes() + b'x')
        with mock.patch.object(build_release.sign_apply, 'apply', return_value={}), mock.patch.dict(os.environ, env), \
                io.StringIO() as out, mock.patch('sys.stdout', out):
            code = build_release.main([str(a) for a in (*self.common, *release[:6], '--steps', 'manifest,stage',
                                                        '--source-commit', COMMIT, '--execute', '--first-release')])
            output = out.getvalue()
        self.assertEqual(code, 1)
        self.assertIn('notarized as it is now', output)

    def test_a_manifest_for_an_unsigned_or_component_build_is_refused(self):
        component = self.root / 'component.gn'
        component.write_text('is_component_build=true\nis_official_build=false\n')
        args = argparse_namespace(build_args=component)
        with self.assertRaisesRegex(build_release.BuildError, 'non-component'):
            build_release.check_build_type(args, self.app, quiet())
        with self.assertRaisesRegex(build_release.BuildError, 'Pass --build-args'):
            build_release.check_build_type(argparse_namespace(build_args=None), self.app, quiet())
        self.assertEqual(build_release.check_build_type(argparse_namespace(build_args=None, unverified=True), self.app,
                                                        quiet()), ('unverified', None))
        self.assertEqual(build_release.check_build_type(argparse_namespace(build_args=self.build_args), self.app, quiet()),
                         ('official', False))
        # A release-looking args.gn is not enough when the code loads libraries from beside the app.
        listing = 'x:\n\t@rpath/libblink_core.dylib (compatibility version 0.0.0)\n\t/usr/lib/libSystem.B.dylib (x)\n'
        real = subprocess.run
        def fake(argv, **kwargs):
            if argv[0] == 'otool':
                return subprocess.CompletedProcess(argv, 0, stdout=listing, stderr='')
            return real(argv, **kwargs)
        with mock.patch.object(build_release.subprocess, 'run', fake):
            problems = build_release.external_dependencies(self.app)
            self.assertTrue(problems and 'libblink_core' in problems[0], problems)
            with self.assertRaisesRegex(build_release.BuildError, 'outside its bundle'):
                build_release.check_build_type(argparse_namespace(build_args=self.build_args), self.app, quiet())
        self.assertEqual(build_release.external_dependencies(self.app), [])  # the real fixture is clean

    def test_a_build_number_must_rise_and_a_certificate_hash_needs_a_team(self):
        previous = self.root / 'previous.update.json'
        manifest = um.make_manifest(version='0.0.9', build=9, channel='stable', platform='macos', arch='arm64',
                                    url=release_verify.update_manifest_url('desktop-v0.0.9', 'Crescent-Browser-v0.0.9-macos-arm64.dmg'),
                                    size=10, sha256='a' * 64, minimum_system_version='15.4',
                                    release_notes='https://github.com/Crescent-Browser/crescent-browser/releases/tag/desktop-v0.0.9',
                                    rollout=1)
        envelope = um.sign_envelope({'manifest': manifest, 'signatures': []}, 'test-key', self.key.read_text(),
                                    um.load_keys(self.keys))
        previous.write_bytes(um.dumps(envelope))
        base = [a for a in self.common]
        build_at = base.index('--build') + 1
        for build, fragment in ((9, 'not above'), (4, 'not above'), (500, 'more than 100')):
            base[build_at] = build
            result = run_tool(*base, '--previous-manifest', previous, '--steps', 'manifest', '--allow-unvetted-manifest',
                              '--execute')
            self.assertEqual(result.returncode, 1, build)
            self.assertIn(fragment, result.stdout)
        base[build_at] = 10
        result = run_tool(*base, '--previous-manifest', previous, '--steps', 'plan', '--execute')
        self.assertEqual(result.returncode, 0, result.stdout)
        with self.assertRaisesRegex(sign_apply.SignError, '--team-id'):
            sign_apply.apply(self.app, 'a' * 40, execute=False)

def argparse_namespace(build_args=None, unverified=False):
    import argparse
    return argparse.Namespace(build_args=build_args, allow_unverified_build_type=unverified)


def fixtures_tree(app):
    sys.path.insert(0, str(ROOT / 'tools/release'))
    import make_dmg
    return make_dmg.hash_tree(app)


def make_dmg_digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


if __name__ == '__main__':
    unittest.main()
