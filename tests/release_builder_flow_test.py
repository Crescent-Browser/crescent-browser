"""The whole macOS release sequence of tools/release/build_release.py with every Apple tool a stand-in: plan, sign,
dmg (made, then code-signed), notarize, manifest and stage in one run, for a first release and for a later one (the rollback
floor is a number), and a resumed run (steps one at a time, as a rerun after a failure does).

Nothing real is used: `sign_apply.apply`, the disk image, the notarization and the copy of the app are stand-ins, the only
`codesign` that can start is a stand-in for disk images (tests/release_fixtures.py: it keeps a signature as a trailer on the
image's bytes, and is first on PATH; the real one is refused), no other process but `cp` and the Ed25519 backend (`openssl`)
may start, and the update key is an ephemeral one made in memory for each run from random bytes (never a constant in this
file, never committed, written only to the test's own temporary folder). The existing tests/build_release_test.py makes
signing keys and is not run here."""
import argparse
import base64
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
import build_release  # noqa: E402
import make_dmg  # noqa: E402
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

BACKEND = unittest.skipUnless(um.available_backends() and os.name != 'nt', 'needs an Ed25519 backend')
REAL_RUN = subprocess.run
COMMIT_A, COMMIT_B = 'a' * 40, 'b' * 40
TARGET = 'macos-arm64'


def allowed(command, *args, standin=None, **kwargs):
    """The only processes the flow may start here: the copy of the staged installer, the Ed25519 backend, and (when `standin`
    is the folder that holds it) the stand-in `codesign`, which must be the one that PATH leads to."""
    if command[0] == 'codesign':
        resolved = shutil.which('codesign')
        if standin is None or resolved is None or Path(resolved).parent != Path(standin):
            raise AssertionError(f'the real codesign could be reached: {command} -> {resolved}')
    elif command[0] not in ('cp', 'openssl'):
        raise AssertionError(f'a real tool was started: {command}')
    return REAL_RUN(command, *args, **kwargs)


@BACKEND
class Flow(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-flow-test-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.private = um.private_key_pem_from_seed(os.urandom(32))  # ephemeral: random, in memory, this run only
        self.key = self.root / 'update-key.pem'
        self.key.write_text(self.private)
        self.key.chmod(0o600)
        self.keys = self.root / 'update-signing-keys.json'
        self.keys.write_text(json.dumps({'schemaVersion': 1, 'keys': [
            {'keyId': 'test-key', 'publicKey': base64.b64encode(um.backend().public_key(self.private)).decode(),
             'status': 'active'}]}))
        self.app = fixtures.build_app(self.root / 'src', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                      minimum_system='15.4')
        self.args_gn = self.root / 'args.gn'
        self.args_gn.write_text('is_component_build=false\nis_official_build=true\n')
        self.work = self.root / 'work'
        self.calls = []
        self.after_clone = None
        self.archive = fixtures.app_archive(self.app, self.root / 'a')  # a real tar of app A, as the build job makes it
        self.bin, self.codesign_state = self.root / 'bin', self.root / 'codesign-state'
        self.codesign_env = fixtures.install_image_codesign(self.bin, self.codesign_state)  # the only codesign that can start
        self.submitted = []  # the image as the stand-in notarization received it: (SHA-256, whether it was signed)
        self.built = []  # `expect_signed` as each executed dmg step asked make_dmg for it

    def record_for(self, commit, archive=None):
        """The build job's record (build.json, ci_build.py product) for an archive of `commit`: what check-build verifies."""
        archive = archive or self.archive
        return fixtures.build_record(self.root / f'build-{commit[:6]}-{archive.parent.name}.json', archive, self.args_gn, commit)

    def previous_manifest(self, build, version='0.0.9'):
        name = f'Crescent-Browser-v{version}-{TARGET}.dmg'
        manifest = um.make_manifest(version=version, build=build, channel='stable', platform='macos', arch='arm64',
                                    url=release_verify.update_manifest_url('desktop-v' + version, name), size=3,
                                    sha256='a' * 64, minimum_system_version='15.4',
                                    release_notes=f'https://github.com/{release_verify.CONTRACT["repository"]}/releases/tag/desktop-v{version}',
                                    rollout=1, issued_at=int(time.time()) - 86400)
        path = self.root / 'previous.update.json'
        path.write_bytes(um.dumps(um.sign_envelope({'manifest': manifest, 'signatures': []}, 'test-key', self.private,
                                                   um.load_keys(self.keys))))
        return path

    def argv(self, *extra, steps='plan,sign,dmg,notarize,manifest,stage', build=1, app=None, commit=COMMIT_A,
             identity=None, record=True, archive=True, execute=True, legacy_app=True):
        """The command line of a release: the real identity, the commit, the build record, the archive (the normal source of the app:
        no --app) and the settings. A piece left out is the point of the test that leaves it out (`commit=None`, `record=False`,
        `archive=False`: the app is then given itself); `archive=<path>` names another archive, `app=<path>` adds --app."""
        archive_path = self.archive if archive is True else (archive or None)
        if app is None and not archive_path:
            app = self.app
        argv = ['--work-dir', self.work, '--version', '0.1.0', '--build', build, '--arch', 'arm64',
                '--identity', identity or build_release.IDENTITY, '--team-id', build_release.TEAM_ID,
                '--keychain-profile', 'stand-in-profile', '--update-key-id', 'test-key', '--update-private-key', self.key,
                '--update-keys', self.keys, '--build-args', self.args_gn, '--steps', steps, *extra]
        if legacy_app:  # the fixture apps carry no CrescentUpdateBuild (their build number differs per test)
            argv.append('--allow-missing-update-build')
        if execute:
            argv.append('--execute')
        if app:
            argv += ['--app', app]
        if commit:
            argv += ['--source-commit', commit]
        if record and commit:
            argv += ['--build-record', self.record_for(commit, archive_path)]
        if archive_path:
            argv += ['--app-archive', archive_path]
        return [str(part) for part in argv]

    def run_builder(self, *argv):
        """build_release.main with the stand-ins; returns (exit code, console output)."""
        calls = self.calls

        def clone(log, source, destination):
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(source, destination, symlinks=True)
            if self.after_clone:
                self.after_clone(destination)

        def apply(app, identity, **kwargs):
            calls.append(('sign_apply', identity, kwargs.get('team_id'), bool(kwargs.get('verify_only'))))
            return {}

        def build(app, version, arch, output_dir, volume_name='Crescent Browser', **kwargs):
            """As make_dmg.build: an image already there that holds this app is kept (signature, ticket and all); another is an
            error; none is made (the stand-in's content is the app's tree, so it is deterministic) with its .sha256 beside it."""
            if not kwargs.get('execute'):
                return  # a dry run makes nothing
            self.built.append(kwargs.get('expect_signed'))
            image = Path(output_dir) / make_dmg.dmg_name(version, arch)
            image.parent.mkdir(parents=True, exist_ok=True)
            body = b'stand-in disk image of ' + make_dmg.tree_sha256(make_dmg.hash_tree(app)).encode()
            if image.exists():
                if not image.read_bytes().startswith(body):
                    raise make_dmg.DmgError(f'{image} exists and does not match the app; pass --force to replace it.')
                if not make_dmg.check_sidecar(image):
                    make_dmg.write_sidecar(image)
                return
            image.write_bytes(body)
            make_dmg.write_sidecar(image)

        def notarize(image, **kwargs):
            """As the stapler: the ticket is added once, after the signature."""
            calls.append(('notarize', Path(image).name))
            self.submitted.append((make_dmg.digest(image), fixtures.SIGNATURE_MARK in Path(image).read_bytes()))
            if not Path(image).read_bytes().endswith(b' + stapled ticket'):
                with open(image, 'ab') as stream:
                    stream.write(b' + stapled ticket')

        def guarded(command, *args, **kwargs):
            return allowed(command, *args, standin=self.bin, **kwargs)

        out = io.StringIO()
        environment = {'PATH': str(self.bin) + os.pathsep + os.environ.get('PATH', ''), **self.codesign_env,
                       **getattr(self, 'codesign_extra_env', {})}
        with mock.patch.object(subprocess, 'run', guarded), mock.patch.object(build_release, 'clone', clone), \
                mock.patch.dict(os.environ, environment), \
                mock.patch.object(build_release.sign_apply, 'apply', apply), mock.patch.object(make_dmg, 'build', build), \
                mock.patch.object(make_dmg, 'verify'), mock.patch.object(build_release.notarize, 'notarize', notarize), \
                mock.patch.object(build_release, 'check_build_type', return_value=('official', False)), \
                mock.patch('sys.stdout', out):
            code = build_release.main(list(argv))
        return code, out.getvalue()

    def staged(self):
        directory = self.work / 'release-input'
        data = release_verify.inspect(directory, 'desktop-v0.1.0', COMMIT_A)
        (path,) = release_verify.verify_update_manifests(directory, data, self.keys)
        return data, json.loads(path.read_text())['manifest']


class FirstAndLaterRelease(Flow):
    def test_a_first_release_runs_from_signing_to_staging(self):
        code, output = self.run_builder(*self.argv('--first-release', build=1))
        self.assertEqual(code, 0, output)
        data, manifest = self.staged()
        self.assertEqual((manifest['build'], manifest['version'], manifest['arch']), (1, '0.1.0', 'arm64'))
        self.assertEqual(data['sourceCommit'], COMMIT_A)
        # The installer and the notes are fetched from the release's desktop-v tag (the name the release is made under).
        repository = release_verify.CONTRACT['repository']
        self.assertEqual(manifest['url'], release_verify.update_manifest_url('desktop-v0.1.0', f'Crescent-Browser-v0.1.0-{TARGET}.dmg'))
        self.assertTrue(manifest['url'].startswith(f'https://github.com/{repository}/releases/download/desktop-v0.1.0/'))
        self.assertEqual(manifest['releaseNotes'], f'https://github.com/{repository}/releases/tag/desktop-v0.1.0')
        self.assertEqual((data['buildType'], data['componentBuild']), ('official', False))
        sha = make_dmg.digest(self.work / 'dmg/Crescent-0.1.0-arm64.dmg')
        self.assertEqual((manifest['sha256'], data['targets'][TARGET]['sha256']), (sha, sha))  # the notarized image's bytes
        self.assertIn(('notarize', 'Crescent-0.1.0-arm64.dmg'), self.calls)
        self.assertIn(('sign_apply', build_release.IDENTITY, build_release.TEAM_ID, False), self.calls)  # signed, with the pin

    def test_a_later_release_is_held_to_a_numeric_floor_through_the_same_run(self):
        previous = self.previous_manifest(4)
        code, output = self.run_builder(*self.argv('--previous-manifest', previous, build=5))
        self.assertEqual(code, 0, output)
        self.assertEqual(self.staged()[1]['build'], 5)

    def test_a_build_that_is_not_above_the_floor_never_reaches_signing(self):
        previous = self.previous_manifest(4)
        for build in (4, 3):
            with self.subTest(build=build):
                shutil.rmtree(self.work, ignore_errors=True)
                self.calls.clear()
                code, output = self.run_builder(*self.argv('--previous-manifest', previous, build=build))
                self.assertEqual(code, 1, output)
                self.assertIn('not above the last release', output)
                self.assertEqual(self.calls, [])

    def test_a_resumed_run_one_step_at_a_time_also_ends_staged(self):
        previous = self.previous_manifest(4)
        for steps in ('plan,sign', 'dmg', 'notarize', 'manifest', 'stage'):
            code, output = self.run_builder(*self.argv('--previous-manifest', previous, steps=steps, build=5))
            self.assertEqual(code, 0, f'{steps}: {output}')
        self.assertEqual(self.staged()[1]['build'], 5)
        # the sign step in the same run as staging (what the workflow does) is the order that used to fail
        shutil.rmtree(self.work)
        code, output = self.run_builder(*self.argv('--previous-manifest', previous, steps='sign,dmg,notarize,manifest,stage', build=6))
        self.assertEqual(code, 0, output)
        self.assertEqual(self.staged()[1]['build'], 6)

    def test_staging_a_manifest_left_by_another_build_is_refused_after_the_sign_step_too(self):
        previous = self.previous_manifest(4)
        self.assertEqual(self.run_builder(*self.argv('--previous-manifest', previous, build=5))[0], 0)
        shutil.rmtree(self.work / 'release-input')
        code, output = self.run_builder(*self.argv('--previous-manifest', previous, steps='sign,stage', build=6))
        self.assertEqual(code, 1, output)
        self.assertIn('is build 5, not the requested build 6', output)
        self.assertFalse((self.work / 'release-input').exists())


class UpdateBuildInTheApp(Flow):
    """The app carries the manifest's build number (CrescentUpdateBuild): a different one is refused."""

    def test_an_app_that_names_another_build_is_refused(self):
        other = fixtures.build_app(self.root / 'srcU', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                   minimum_system='15.4', update_build=9)
        archive = fixtures.app_archive(other, self.root / 'u')
        self.archive = archive
        code, output = self.run_builder(*self.argv('--first-release', steps='manifest,stage', build=1))
        self.assertEqual(code, 1, output)
        self.assertIn('CrescentUpdateBuild is 9, not --build 1', output)

    def test_an_app_with_no_build_is_refused_unless_the_legacy_flag_is_given(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='manifest,stage', build=1, legacy_app=False))
        self.assertEqual(code, 1, output)
        self.assertIn('the app has no CrescentUpdateBuild', output)
        code, output = self.run_builder(*self.argv('--first-release', steps='manifest', build=1))
        self.assertIn('update-build: missing', output)  # logged, not a preflight problem
        self.assertNotIn('preflight', output)

    def test_an_app_that_names_the_same_build_is_accepted(self):
        other = fixtures.build_app(self.root / 'srcU', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                   minimum_system='15.4', update_build=1)
        self.archive = fixtures.app_archive(other, self.root / 'u')
        code, output = self.run_builder(*self.argv('--first-release', steps='manifest', build=1, legacy_app=False))
        self.assertNotIn('CrescentUpdateBuild', output)


class ResumedWorkDirectory(Flow):
    """A work directory holds the signed copy, image and notarization of ONE build: a rerun with another app, commit, settings
    or archive is refused (the first-review follow-up: commit A's image must never be staged as commit B's)."""

    def setUp(self):
        super().setUp()
        self.app_b = fixtures.build_app(self.root / 'srcB', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                        minimum_system='15.4')
        (self.app_b / 'Contents/Resources').mkdir(parents=True, exist_ok=True)
        (self.app_b / 'Contents/Resources/built-from-b.txt').write_text('another build of the same version')
        self.archive_b = fixtures.app_archive(self.app_b, self.root / 'b')  # a real tar of app B (same name, another folder)
        self.notarized_a()

    def notarized_a(self):
        """Commit A's app signed, imaged and notarized: the work directory is awaiting its first stage."""
        code, output = self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg,notarize'))
        self.assertEqual(code, 0, output)
        self.calls.clear()

    def refused(self, *extra, **kwargs):
        code, output = self.run_builder(*self.argv('--first-release', *extra, steps='stage', **kwargs))
        self.assertEqual(code, 1, output)
        self.assertFalse((self.work / 'release-input').exists(), 'something was staged')
        self.assertEqual([c for c in self.calls if c[0] == 'notarize'], [])
        return output

    def test_the_same_inputs_resume_and_stage(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='manifest,stage'))
        self.assertEqual(code, 0, output)
        self.assertEqual(self.staged()[0]['sourceCommit'], COMMIT_A)

    def test_another_commits_app_cannot_be_staged_on_the_notarized_image(self):
        output = self.refused(archive=self.archive_b, commit=COMMIT_B)
        self.assertIn('The app archive is', output)  # refused before anything of it is extracted
        self.assertIn('Use a new work directory', output)
        self.assertEqual(sorted(path.name for path in (self.work / 'source').iterdir()), ['Crescent Browser.app', self.archive.name])

    def test_the_same_app_with_another_commit_is_refused(self):
        output = self.refused(commit=COMMIT_B)
        self.assertIn(f'The source commit is {COMMIT_B[:12]}, but', output)

    def test_another_app_with_the_recorded_commit_is_refused(self):
        self.assertIn('The app archive is', self.refused(archive=self.archive_b))  # B's archive, the commit A was bound to

    def test_changed_build_settings_or_archive_are_refused(self):
        self.args_gn.write_text('is_component_build=false\nis_official_build=true\nsomething_else=true\n')
        self.assertIn('The build settings (args.gn) is', self.refused())
        self.args_gn.write_text('is_component_build=false\nis_official_build=true\n')
        self.archive.write_bytes(self.archive.read_bytes() + b'\0' * 1024)  # still a tar, no longer the bytes that were bound
        self.assertIn('The app archive is', self.refused())

    def test_another_build_is_not_silently_signed_over_the_first_in_the_same_work_directory(self):
        code, output = self.run_builder(*self.argv('--first-release', archive=self.archive_b, commit=COMMIT_B))
        self.assertEqual(code, 1, output)
        self.assertEqual([c for c in self.calls if c[0] == 'sign_apply' and not c[3]], [])  # nothing was signed

    def test_a_notarized_image_is_bound_to_the_recorded_build(self):
        state = json.loads((self.work / 'state.json').read_text())
        self.assertEqual((state['notarize']['commit'], state['notarize']['sourceTree']),
                         (COMMIT_A, state['record']['sourceTree']))
        # a state that says commit B for the work directory (and B's build record), with the image notarized for commit A,
        # does not stage
        state['record']['commit'] = COMMIT_B
        state['record']['buildRecordSha256'] = make_dmg.digest(self.record_for(COMMIT_B))
        (self.work / 'state.json').write_text(json.dumps(state))
        output = self.refused(commit=COMMIT_B)
        self.assertIn('not notarized for the app and source commit recorded', output)
        # nor does one notarized for another app
        state['record']['commit'] = COMMIT_A
        state['record']['buildRecordSha256'] = make_dmg.digest(self.record_for(COMMIT_A))
        state['notarize']['sourceTree'] = '0' * 64
        (self.work / 'state.json').write_text(json.dumps(state))
        self.assertIn('not notarized for the app and source commit recorded', self.refused())

    def test_a_work_directory_from_before_the_record_cannot_take_another_apps_name(self):
        state = json.loads((self.work / 'state.json').read_text())
        del state['record']  # as an earlier version of the builder left it
        (self.work / 'state.json').write_text(json.dumps(state))
        output = self.refused(archive=self.archive_b, commit=COMMIT_B)
        self.assertIn('older builder that recorded no source commit or build record', output)
        self.assertIn('start a new work directory', output)
        # not even the same app and commit resume in it: what is in it is bound to nothing
        self.assertIn('older builder', self.refused())


class SourceOfTheSignedApp(Flow):
    """The only app that is signed is the one extracted from the verified archive (second-review B1': same-version app A with the
    archive, settings and record of B used to pass the binding, and signing cloned A)."""

    def setUp(self):
        super().setUp()
        self.app_b = fixtures.build_app(self.root / 'srcB', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                        minimum_system='15.4')
        (self.app_b / 'Contents/Resources').mkdir(parents=True, exist_ok=True)
        (self.app_b / 'Contents/Resources/built-from-b.txt').write_text('another build of the same version')
        self.archive_b = fixtures.app_archive(self.app_b, self.root / 'b')

    def signed_tree(self):
        return make_dmg.tree_sha256(make_dmg.hash_tree(self.work / 'app/Crescent Browser.app'))

    def test_the_archive_alone_is_the_normal_path_and_what_is_signed_is_its_app(self):
        code, output = self.run_builder(*self.argv('--first-release', archive=self.archive_b, commit=COMMIT_B, steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertIn('extracted from the verified', output)
        self.assertEqual((self.work / 'source/crescent-macos-arm64-app.tar').read_bytes(), self.archive_b.read_bytes())
        extracted = make_dmg.tree_sha256(make_dmg.hash_tree(self.work / 'source/Crescent Browser.app'))
        self.assertEqual(extracted, make_dmg.tree_sha256(make_dmg.hash_tree(self.app_b)))  # B's app, byte for byte
        state = json.loads((self.work / 'state.json').read_text())
        self.assertEqual((state['record']['sourceTree'], state['record']['commit']), (extracted, COMMIT_B))
        self.assertIn('built-from-b.txt', json.dumps(make_dmg.hash_tree(self.work / 'app/Crescent Browser.app')))  # the clone is B

    def test_app_a_with_the_archive_settings_and_record_of_b_is_refused_before_anything_is_signed(self):
        # The exact scenario: same-version app A, and a valid archive, settings and record for commit B.
        code, output = self.run_builder(*self.argv('--first-release', app=self.app, archive=self.archive_b, commit=COMMIT_B,
                                                   steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('is not the app in crescent-macos-arm64-app.tar', output)
        self.assertIn('Give the archive alone', output)
        self.assertEqual(self.calls, [], 'something was signed')
        self.assertFalse((self.work / 'state.json').exists(), 'a work directory was bound to it')
        self.assertFalse((self.work / 'app').exists())

    def test_the_same_app_given_beside_its_archive_is_fine(self):
        code, output = self.run_builder(*self.argv('--first-release', app=self.app, steps='sign,dmg'))
        self.assertEqual(code, 0, output)

    def test_the_archive_that_is_extracted_is_the_copy_whose_digest_was_verified(self):
        real_copy = shutil.copyfile

        def tampering(source, destination, *args, **kwargs):  # the archive changes while it is copied
            result = real_copy(source, destination, *args, **kwargs)
            if Path(destination).name == self.archive.name and Path(destination).parent.name == 'source':
                Path(destination).write_bytes(self.archive_b.read_bytes())
            return result

        with mock.patch.object(shutil, 'copyfile', tampering):
            code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('changed while it was copied', output)
        self.assertEqual(self.calls, [])
        self.assertFalse((self.work / 'source/Crescent Browser.app').exists())

    def test_an_archive_that_holds_anything_but_the_app_is_not_extracted(self):
        for label, member in (('a file beside the app', 'README.txt'), ('a path that climbs out', '../escaped.txt'),
                              ('an absolute path', '/tmp/escaped.txt')):
            with self.subTest(label):
                shutil.rmtree(self.work, ignore_errors=True)
                archive = self.root / label.split()[1] / 'crescent-macos-arm64-app.tar'
                archive.parent.mkdir(parents=True, exist_ok=True)
                with tarfile.open(archive, 'w', format=tarfile.PAX_FORMAT) as tar:
                    tar.add(self.app, arcname='Crescent Browser.app')
                    info = tarfile.TarInfo(member)
                    info.size = 4
                    tar.addfile(info, io.BytesIO(b'evil'))
                code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
                self.assertEqual(code, 1, output)
                self.assertIn('holds something besides Crescent Browser.app', output)
                self.assertEqual(self.calls, [])
        self.assertFalse((self.root / 'escaped.txt').exists())

    def test_a_link_that_leaves_the_app_is_not_extracted(self):
        archive = self.root / 'link' / 'crescent-macos-arm64-app.tar'
        archive.parent.mkdir()
        with tarfile.open(archive, 'w', format=tarfile.PAX_FORMAT) as tar:
            tar.add(self.app, arcname='Crescent Browser.app')
            link = tarfile.TarInfo('Crescent Browser.app/Contents/escape')
            link.type, link.linkname = tarfile.SYMTYPE, '../../../../../../etc'
            tar.addfile(link)
        code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('is a link to ../../../../../../etc, which is not inside Contents', output)
        self.assertEqual(self.calls, [])

    def archive_with(self, label, *extras):
        """An archive of app A with more members: each extra is a TarInfo (and optional data)."""
        archive = self.root / label / 'crescent-macos-arm64-app.tar'
        archive.parent.mkdir(parents=True)
        with tarfile.open(archive, 'w', format=tarfile.PAX_FORMAT) as tar:
            tar.add(self.app, arcname='Crescent Browser.app')
            for info in extras:
                tar.addfile(info, io.BytesIO(b'x' * info.size) if info.isfile() else None)
        return archive

    @staticmethod
    def link(name, target, kind=tarfile.SYMTYPE):
        info = tarfile.TarInfo('Crescent Browser.app/' + name)
        info.type, info.linkname = kind, target
        return info

    def test_a_link_that_resolves_beside_the_app_or_climbs_out_when_followed_is_not_extracted(self):
        for label, extras, fragment in (
                ('beside', [self.link('Contents/beside', '../../Other.app')], 'is a link to ../../Other.app'),
                ('absolute', [self.link('Contents/absolute', '/etc')], 'is a link to /etc'),
                ('at the root', [self.link('root-link', 'Contents')], 'is a link outside Contents'),
                ('to the app', [self.link('Contents/app', '../')], 'which is not inside Contents'),
                ('hard link out', [self.link('Contents/hard', 'Crescent Browser.app/../x', tarfile.LNKTYPE)], 'is a link to')):
            with self.subTest(label):
                shutil.rmtree(self.work, ignore_errors=True)
                archive = self.archive_with('links-' + label.replace(' ', '-'), *extras)
                code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
                self.assertEqual(code, 1, output)
                self.assertIn(fragment, output)
                self.assertEqual(self.calls, [])
                self.assertFalse((self.work / 'app').exists())

    def test_what_the_file_system_says_about_a_link_is_checked_after_the_extraction_too(self):
        app = self.root / 'looked-at/Crescent Browser.app'
        (app / 'Contents/Frameworks/F').mkdir(parents=True)
        (app / 'Contents/Frameworks/inside').symlink_to('F')
        (app / 'Contents/Frameworks/dangling').symlink_to('nothing-there')
        self.assertEqual(build_release.link_problems(app), [])
        (app / 'Contents/Frameworks/F/climbs').symlink_to('../../../../elsewhere')  # leaves the app once followed
        (app / 'Contents/Frameworks/up').symlink_to('../..')                        # the app itself
        self.assertEqual(sorted(build_release.link_problems(app)),
                         ['Contents/Frameworks/F/climbs leads outside Contents', 'Contents/Frameworks/up leads outside Contents'])

    def test_a_link_problem_found_after_the_extraction_stops_the_run(self):
        with mock.patch.object(build_release, 'link_problems', return_value=['Contents/x leads outside Contents']):
            code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('holds a link that leaves the app: Contents/x leads outside Contents', output)
        self.assertEqual(self.calls, [])
        self.assertFalse((self.work / 'source/Crescent Browser.app').exists())

    def test_extract_app_keeps_an_extraction_only_for_the_archive_the_record_names(self):
        # Called with a record of another archive, it extracts again (run() refuses that case before it gets here).
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        record = json.loads((self.work / 'state.json').read_text())['record']
        args = argparse.Namespace(version='0.1.0', arch='arm64', source_commit=COMMIT_B, build_args=self.args_gn,
                                  app_archive=self.archive_b, build_record=self.record_for(COMMIT_B, self.archive_b))
        app = build_release.extract_app(args, self.work / 'source', build_release.Log(build_release.TOOL, None), record=record)
        self.assertEqual(make_dmg.tree_sha256(make_dmg.hash_tree(app)), make_dmg.tree_sha256(make_dmg.hash_tree(self.app_b)))

    def test_links_inside_contents_are_extracted_as_a_framework_has_them(self):
        extras = [self.link('Contents/Frameworks/F.framework/Versions/A/F', 'libF.dylib'),
                  self.link('Contents/Frameworks/F.framework/Versions/Current', 'A'),
                  self.link('Contents/Frameworks/F.framework/F', 'Versions/Current/F'),
                  self.link('Contents/Resources/up', '../Frameworks')]
        archive = self.archive_with('framework', *extras)
        code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        link = self.work / 'source/Crescent Browser.app/Contents/Frameworks/F.framework/Versions/Current'
        self.assertTrue(link.is_symlink() and os.readlink(link) == 'A')

    def test_an_archive_that_holds_a_member_twice_is_not_extracted(self):
        first = tarfile.TarInfo('Crescent Browser.app/Contents/Resources/twice.txt')
        first.size = 3
        second = tarfile.TarInfo('Crescent Browser.app/Contents/Resources/twice.txt')
        second.size = 5
        archive = self.archive_with('twice', first, second)
        code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('holds a member twice', output)
        self.assertEqual(self.calls, [])

    def test_an_archive_that_is_not_a_tar_or_not_the_one_the_record_names_is_refused(self):
        archive = self.root / 'plain' / 'crescent-macos-arm64-app.tar'
        archive.parent.mkdir()
        archive.write_bytes(b'plain text, not a tar')
        code, output = self.run_builder(*self.argv('--first-release', archive=archive, steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('could not be extracted', output)
        # a record that names other bytes
        shutil.rmtree(self.work)
        argv = self.argv('--first-release', steps='sign,dmg')
        argv[argv.index('--build-record') + 1] = str(self.record_for(COMMIT_A, self.archive_b))
        code, output = self.run_builder(*argv)
        self.assertEqual(code, 1, output)
        self.assertIn('not the archive the build record names', output)
        self.assertEqual(self.calls, [])

    def test_an_extraction_the_record_vouches_for_is_kept_and_one_it_does_not_is_extracted_again(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        (self.work / 'source/kept.txt').write_text('beside the extraction')
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertNotIn('extract:', output)  # the recorded archive and tree both match: nothing is extracted again
        self.assertTrue((self.work / 'source/kept.txt').is_file())
        # a tree that is not the recorded one is not kept, signed or adopted: the verified archive's app takes its place
        planted = self.work / 'source/Crescent Browser.app/Contents/Resources/planted.txt'
        planted.parent.mkdir(parents=True, exist_ok=True)
        planted.write_text('changed after the first step')
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertIn('extract: ok', output)
        self.assertFalse(planted.exists())
        self.assertFalse((self.work / 'source/kept.txt').exists())
        self.assertEqual(self.signed_tree(), make_dmg.tree_sha256(make_dmg.hash_tree(self.app)))

    def test_a_kept_copy_of_the_archive_that_is_not_the_verified_one_is_not_trusted(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        (self.work / 'source' / self.archive.name).write_bytes(b'not the archive any more')
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertIn('extract: ok', output)
        self.assertEqual((self.work / 'source' / self.archive.name).read_bytes(), self.archive.read_bytes())

    def test_an_extraction_without_its_verified_copy_is_extracted_again_from_the_verified_archive(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        planted = self.work / 'source/Crescent Browser.app/Contents/Resources/planted.txt'
        planted.parent.mkdir(parents=True, exist_ok=True)
        planted.write_text('changed beside a copy that is gone')
        (self.work / 'source' / self.archive.name).unlink()
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertIn('extracted from the verified', output)
        self.assertFalse(planted.exists(), 'a changed extraction was reused')

    def test_plan_with_a_then_sign_with_b_in_the_same_work_directory_signs_b_never_a(self):
        # Fourth review R1: planning left A's extraction behind, and the next run reused it because an app and a tar existed.
        code, output = self.run_builder(*self.argv('--first-release', steps='plan', commit=COMMIT_A))
        self.assertEqual(code, 0, output)
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg', archive=self.archive_b, commit=COMMIT_B))
        self.assertEqual(code, 0, output)
        tree_b = make_dmg.tree_sha256(make_dmg.hash_tree(self.app_b))
        self.assertEqual(self.signed_tree(), tree_b, 'the signed copy is not the app of the archive that was verified')
        self.assertTrue((self.work / 'app/Crescent Browser.app/Contents/Resources/built-from-b.txt').is_file())
        state = json.loads((self.work / 'state.json').read_text())
        self.assertEqual((state['record']['sourceTree'], state['record']['commit']), (tree_b, COMMIT_B))

    def test_a_plan_only_run_with_the_archive_leaves_nothing_a_later_run_could_adopt(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='plan', commit=COMMIT_A))
        self.assertEqual(code, 0, output)
        self.assertTrue((self.work / 'plan.json').is_file())
        self.assertFalse((self.work / 'source').exists(), 'planning left an extraction in the work directory')
        self.assertFalse((self.work / 'state.json').exists())
        code, output = self.run_builder(*self.argv('--first-release', steps='plan', commit=COMMIT_A, execute=False))
        self.assertEqual(code, 0, output)
        self.assertFalse((self.work / 'source').exists())

    def test_a_leftover_extraction_from_an_earlier_run_is_never_the_app_that_is_signed(self):
        # A crashed or abandoned run left app A and a copy of its archive; this is the first run that binds the work directory.
        left = self.work / 'source'
        left.mkdir(parents=True)
        shutil.copytree(self.app, left / 'Crescent Browser.app', symlinks=True)
        shutil.copyfile(self.archive_b, left / self.archive_b.name)  # even a copy that is B's own archive
        (left / 'Crescent Browser.app/Contents/Resources').mkdir(parents=True, exist_ok=True)
        (left / 'Crescent Browser.app/Contents/Resources/leftover.txt').write_text('from an earlier run')
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg', archive=self.archive_b, commit=COMMIT_B))
        self.assertEqual(code, 0, output)
        self.assertEqual(self.signed_tree(), make_dmg.tree_sha256(make_dmg.hash_tree(self.app_b)))
        self.assertFalse((self.work / 'app/Crescent Browser.app/Contents/Resources/leftover.txt').exists())
        self.assertIn('extract: ok', output)

    def test_the_signing_step_checks_the_digest_of_what_it_clones(self):
        # the source changes between the binding and the clone
        real_bind = build_release.bind_inputs

        def bind_then_change(work, state, args, source_tree, log, production):
            record = real_bind(work, state, args, source_tree, log, production)
            (self.work / 'source/Crescent Browser.app/Contents/Resources').mkdir(parents=True, exist_ok=True)
            (self.work / 'source/Crescent Browser.app/Contents/Resources/late.txt').write_text('changed after binding')
            return record

        with mock.patch.object(build_release, 'bind_inputs', bind_then_change):
            code, output = self.run_builder(*self.argv('--first-release', steps='sign'))
        self.assertEqual(code, 1, output)
        self.assertIn('The app changed since this work directory was bound to it', output)
        self.assertEqual(self.calls, [])
        self.assertFalse((self.work / 'app').exists())
        # and the copy that is signed is the bound app: a clone that differs is removed, not signed
        shutil.rmtree(self.work)

        def wrong_clone(destination):
            (destination / 'Contents/Resources').mkdir(parents=True, exist_ok=True)
            (destination / 'Contents/Resources/not-the-source.txt').write_text('x')

        self.after_clone = wrong_clone
        code, output = self.run_builder(*self.argv('--first-release', steps='sign'))
        self.assertEqual(code, 1, output)
        self.assertIn('is not the bound app', output)
        self.assertFalse((self.work / 'app/Crescent Browser.app').exists())

    def test_a_dry_run_with_an_archive_writes_nothing_into_the_work_directory(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='plan,sign', execute=False))
        self.assertEqual(code, 0, output)
        self.assertFalse(self.work.exists(), 'a dry run made the work directory')
        self.assertIn('codesign', output)

    def test_the_app_name_is_the_build_jobs(self):
        import ci_build
        self.assertEqual(build_release.APP_NAME, ci_build.APP)

    def test_without_an_app_or_an_archive_there_is_nothing_to_sign(self):
        argv = self.argv('--first-release', steps='sign', identity='-', commit=None, record=False)
        for flag in ('--app', '--app-archive'):
            while flag in argv:
                at = argv.index(flag)
                del argv[at:at + 2]
        code, output = self.run_builder(*argv)
        self.assertEqual(code, 1, output)
        self.assertIn('Give --app', output)


class FirstStepBinding(Flow):
    """Production signing is bound at the FIRST step: the commit and the verified build record come with `sign` (or whatever
    step starts the work directory), never later. (Second-review B1: `sign,dmg` without a commit, then `notarize` with commit
    B, staged B's name beside an image of A.)"""

    def test_the_exact_sequence_sign_dmg_without_a_commit_is_refused_and_signs_nothing(self):
        for label, kwargs in {'no commit': dict(commit=None), 'no archive': dict(archive=False),
                              'no build record': dict(record=False)}.items():
            with self.subTest(label):
                shutil.rmtree(self.work, ignore_errors=True)
                self.calls.clear()
                code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg', **kwargs))
                self.assertEqual(code, 1, output)
                self.assertRegex(output, r'a release needs (--source-commit|--build-record|--app-archive)')
                self.assertEqual(self.calls, [], 'something was signed')
                self.assertFalse((self.work / 'state.json').exists(), 'a work directory was started')
                self.assertFalse((self.work / 'app').exists())

    def test_then_with_commit_a_and_a_resume_with_commit_b_is_refused(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.calls.clear()
        for steps in ('notarize', 'manifest,stage', 'sign', 'dmg'):
            with self.subTest(steps=steps):
                code, output = self.run_builder(*self.argv('--first-release', steps=steps, commit=COMMIT_B))
                self.assertEqual(code, 1, output)
                self.assertIn(f'The source commit is {COMMIT_B[:12]}, but', output)
                self.assertEqual([c for c in self.calls if c[0] == 'notarize'], [])
        self.assertFalse((self.work / 'release-input').exists())
        # and the resume that gives no commit at all is refused before it starts
        code, output = self.run_builder(*self.argv('--first-release', steps='notarize', commit=None))
        self.assertEqual(code, 1, output)
        self.assertIn('a release needs --source-commit', output)
        # the same commit resumes
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='notarize,manifest,stage'))[0], 0)
        self.assertEqual(self.staged()[0]['sourceCommit'], COMMIT_A)

    def test_a_work_directory_started_without_a_commit_can_never_be_promoted(self):
        # An ad hoc run for a local test copy needs no commit; it also never becomes a release.
        code, output = self.run_builder(*self.argv(identity='-', commit=None, record=False, archive=False, steps='plan,sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertIn('inputs: unbound', output)
        state = json.loads((self.work / 'state.json').read_text())
        self.assertFalse(state['record']['bound'])
        self.assertNotIn('commit', state['record'])
        self.calls.clear()
        for steps in ('sign', 'dmg', 'notarize', 'manifest,stage'):
            with self.subTest(steps=steps):
                code, output = self.run_builder(*self.argv('--first-release', steps=steps))  # commit A given NOW: too late
                self.assertEqual(code, 1, output)
                self.assertIn('can never be set later', output)
        self.assertEqual([c for c in self.calls if c[0] in ('notarize', 'sign_apply')], [])
        self.assertFalse((self.work / 'release-input').exists())
        # nor with the same set of arguments but a real identity and no commit
        code, output = self.run_builder(*self.argv('--first-release', commit=None, steps='notarize'))
        self.assertEqual(code, 1, output)

    def test_an_older_work_directory_with_no_record_cannot_be_promoted(self):
        (self.work / 'app').mkdir(parents=True)
        (self.work / 'state.json').write_text(json.dumps({'sign': {'inputs': {'identity': build_release.IDENTITY},
                                                                   'signedTree': 'x'}, 'notarize': {'dmgSha256': 'y'}}))
        for steps in ('sign', 'notarize', 'manifest,stage'):
            with self.subTest(steps=steps):
                code, output = self.run_builder(*self.argv('--first-release', steps=steps))
                self.assertEqual(code, 1, output)
                self.assertIn('older builder', output)
                self.assertIn('start a new work directory', output)
        self.assertEqual(self.calls, [])

    def test_the_record_cannot_be_changed_after_the_first_step_by_the_arguments(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        self.calls.clear()
        # a different archive (with a record that names it) is not the one the work directory started with
        self.archive.write_bytes(b'another archive, as the record now names it')
        code, output = self.run_builder(*self.argv('--first-release', steps='notarize'))
        self.assertEqual(code, 1, output)
        self.assertIn('The app archive is', output)
        self.assertEqual(self.calls, [])

    def test_a_build_record_that_does_not_name_this_commit_archive_or_settings_is_refused_at_the_first_step(self):
        cases = {}
        archive_changed = self.root / 'other.tar'
        archive_changed.write_bytes(b'not the archive the record names')

        def record_with(**changes):
            record = json.loads(self.record_for(COMMIT_A).read_text())
            record.update(changes)
            path = self.root / f'tampered-{"-".join(changes)}.json'
            path.write_text(json.dumps(record))
            return path

        cases['a record of another commit'] = ('--build-record', self.record_for(COMMIT_B), 'sourceCommit')
        cases['a record of a test build'] = ('--build-record', record_with(release=False), 'release')
        cases['a record of another version'] = ('--build-record', record_with(version='0.2.0'), 'version')
        cases['another platform'] = ('--build-record', record_with(platform='windows'), 'platform')
        cases['settings it does not name'] = ('--build-record', record_with(argsSha256='0' * 64), 'args.gn')
        cases['an archive it does not name'] = ('--app-archive', archive_changed, 'not the archive the build record names')
        for label, (flag, value, fragment) in cases.items():
            with self.subTest(label):
                shutil.rmtree(self.work, ignore_errors=True)
                self.calls.clear()
                argv = self.argv('--first-release', steps='sign,dmg')
                argv[argv.index(flag) + 1] = str(value)
                code, output = self.run_builder(*argv)
                self.assertEqual(code, 1, output)
                self.assertIn('The build record does not bind this release', output)
                self.assertIn(fragment, output)
                self.assertEqual(self.calls, [])
                self.assertFalse((self.work / 'state.json').exists())

    def test_a_component_build_record_is_refused(self):
        self.args_gn.write_text('is_component_build=true\nis_official_build=false\n')
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('official, non-component', output)
        self.assertEqual(self.calls, [])

    def test_a_symbolic_link_to_the_app_is_not_the_app(self):
        link = self.root / 'link' / 'Crescent Browser.app'
        link.parent.mkdir()
        link.symlink_to(self.app)
        code, output = self.run_builder(*self.argv('--first-release', app=link, steps='sign,dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('is a symbolic link', output)
        self.assertEqual(self.calls, [])

    def test_a_record_marked_unbound_is_never_promoted_whatever_it_holds(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        state = json.loads((self.work / 'state.json').read_text())
        state['record']['bound'] = False
        (self.work / 'state.json').write_text(json.dumps(state))
        code, output = self.run_builder(*self.argv('--first-release', steps='notarize'))
        self.assertEqual(code, 1, output)
        self.assertIn('so it cannot be signed over, notarized or staged as a release', output)

    def test_every_recorded_value_must_be_given_again_by_a_production_run(self):
        # (the command line refuses the omission first; this is the second line of defence, asked directly)
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)
        state = json.loads((self.work / 'state.json').read_text())
        tree = state['record']['sourceTree']
        args = build_release.argparse.Namespace(source_commit=COMMIT_A, build_args=self.args_gn, app_archive=None,
                                                build_record=self.record_for(COMMIT_A), version='0.1.0', arch='arm64')
        log = build_release.Log('test', stream=io.StringIO())
        with self.assertRaisesRegex(build_release.BuildError, 'The app archive is required'), \
                mock.patch.object(build_release, 'verify_build_record'):
            build_release.bind_inputs(self.work, state, args, tree, log, production=True)
        args.app_archive = self.archive
        build_release.bind_inputs(self.work, state, args, tree, log, production=True)  # all given: fine

    def test_a_plan_only_run_binds_nothing(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='plan', commit=None, record=False, archive=False))
        self.assertEqual(code, 0, output)
        self.assertFalse((self.work / 'state.json').exists())
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign,dmg'))[0], 0)  # and the work dir is still fresh


class DiskImageSigning(Flow):
    """The disk image is code-signed with the one pinned identity after it is made and before it is notarized, and the signed image
    (then the stapled one) is what the manifest and the stage accept. The stand-in `codesign` keeps the signature on the image's
    bytes (so signing changes the digest, as it does), and every call it gets is recorded."""

    IMAGE = 'dmg/Crescent-0.1.0-arm64.dmg'
    OTHER = 'Developer ID Application: Someone Else (ZZZZZZZZZZ)'

    def image(self):
        return self.work / self.IMAGE

    def state(self):
        return json.loads((self.work / 'state.json').read_text())

    def save(self, state):
        (self.work / 'state.json').write_text(json.dumps(state))

    def signs(self):
        return fixtures.signing_calls(self.codesign_state)

    def refused(self, steps, *needles, **kwargs):
        before = len(self.submitted)
        code, output = self.run_builder(*self.argv('--first-release', steps=steps, **kwargs))
        self.assertEqual(code, 1, output)
        for needle in needles:
            self.assertIn(needle, output)
        self.assertEqual(len(self.submitted), before, 'an image was submitted for notarization')
        self.assertFalse((self.work / 'release-input').exists(), 'something was staged')
        return output

    def test_a_first_release_signs_the_image_before_it_is_notarized_and_binds_the_digests(self):
        code, output = self.run_builder(*self.argv('--first-release'))
        self.assertEqual(code, 0, output)
        # exactly one signing command, for the image only: the pinned identity and a secure timestamp, nothing else
        self.assertEqual(self.signs(), [['--timestamp', '--sign', build_release.IDENTITY, str(self.image())]])
        # what was submitted to the notarization is the signed image, byte for byte as it was signed
        state = self.state()
        self.assertEqual(self.submitted, [(state['dmgSign']['dmgSha256'], True)])
        self.assertEqual(state['dmgSign'], {'identity': build_release.IDENTITY, 'team': build_release.TEAM_ID,
                                            'signedTree': state['sign']['signedTree'], 'sourceTree': state['record']['sourceTree'],
                                            'commit': COMMIT_A, 'dmgSha256': state['dmgSign']['dmgSha256']})
        # the notarized (stapled) image is that image plus the ticket: both digests are recorded, and the staged file is it
        final = make_dmg.digest(self.image())
        self.assertNotEqual(final, state['dmgSign']['dmgSha256'])
        self.assertEqual((state['notarize']['signedDmgSha256'], state['notarize']['dmgSha256']), (state['dmgSign']['dmgSha256'], final))
        data, manifest = self.staged()
        self.assertEqual((manifest['sha256'], data['targets'][TARGET]['sha256']), (final, final))
        staged = self.work / 'release-input/Crescent-Browser-v0.1.0-macos-arm64.dmg'
        self.assertEqual(make_dmg.digest(staged), final)
        self.assertIn(fixtures.SIGNATURE_MARK, staged.read_bytes())  # and it carries the signature
        # the .sha256 beside it was written after signing and again after stapling
        self.assertEqual(make_dmg.sidecar_path(self.image()).read_text(), f'{final}  {self.image().name}\n')
        self.assertIn('sign-apply] sign image: signed', output)

    def test_a_later_release_signs_and_notarizes_the_image_the_same_way(self):
        previous = self.previous_manifest(4)
        code, output = self.run_builder(*self.argv('--previous-manifest', previous, build=5))
        self.assertEqual(code, 0, output)
        self.assertEqual(len(self.signs()), 1)
        state = self.state()
        self.assertEqual(self.submitted, [(state['dmgSign']['dmgSha256'], True)])
        self.assertEqual(state['notarize']['signedDmgSha256'], state['dmgSign']['dmgSha256'])
        self.assertEqual(self.staged()[1]['build'], 5)

    def test_the_image_is_signed_by_the_dmg_step_alone_and_notarized_after_it(self):
        for steps in ('plan,sign', 'dmg'):
            self.assertEqual(self.run_builder(*self.argv('--first-release', steps=steps))[0], 0)
        self.assertEqual(len(self.signs()), 1)
        self.assertEqual(self.submitted, [])
        self.assertTrue(fixtures.SIGNATURE_MARK in self.image().read_bytes())
        self.assertTrue(make_dmg.check_sidecar(self.image()), 'the .sha256 file still names the unsigned image')
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='notarize,manifest,stage'))[0], 0)
        self.assertEqual(self.submitted, [(self.state()['dmgSign']['dmgSha256'], True)])

    def test_a_rerun_keeps_the_good_signed_image_and_signs_nothing_again(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        signed = self.image().read_bytes()
        state = self.state()
        code, output = self.run_builder(*self.argv('--first-release', steps='sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertEqual(len(self.signs()), 1, 'the signed image was signed again')
        self.assertEqual(self.image().read_bytes(), signed)
        self.assertEqual(self.state()['dmgSign'], state['dmgSign'])
        self.assertIn('sign image: up-to-date', output)
        self.assertTrue(make_dmg.check_sidecar(self.image()))

    def test_a_rerun_after_notarization_keeps_the_stapled_image_and_its_notarization(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg,notarize'))[0], 0)
        stapled, state = self.image().read_bytes(), self.state()
        # the whole sequence again, as the workflow's single command runs it after a failure: nothing is signed or submitted again
        code, output = self.run_builder(*self.argv('--first-release'))
        self.assertEqual(code, 0, output)
        self.assertEqual(len(self.signs()), 1)
        self.assertEqual(len(self.submitted), 2)  # the stand-in is asked again (the real one finds the ticket and stops); no new bytes
        self.assertEqual(self.image().read_bytes(), stapled)
        after = self.state()
        self.assertEqual((after['dmgSign'], after['notarize']), (state['dmgSign'], state['notarize']))
        self.assertEqual(self.staged()[0]['targets'][TARGET]['sha256'], make_dmg.digest(self.image()))

    def test_an_image_signed_after_a_crash_before_the_record_is_adopted_not_signed_again(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        state = self.state()
        del state['dmgSign']  # the run stopped between signing and writing its record
        self.save(state)
        code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
        self.assertEqual(code, 0, output)
        self.assertEqual(len(self.signs()), 1)
        self.assertEqual(self.state()['dmgSign']['dmgSha256'], make_dmg.digest(self.image()))
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='notarize,manifest,stage'))[0], 0)

    def test_a_new_signed_image_drops_an_earlier_notarization_and_signing_the_app_again_drops_the_image(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg,notarize'))[0], 0)
        self.assertIn('notarize', self.state())
        # the image is gone and made again: it is a new image, signed again, and what was notarized was another one
        self.image().unlink()
        make_dmg.sidecar_path(self.image()).unlink()
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='dmg'))[0], 0)
        self.assertEqual(len(self.signs()), 2)
        state = self.state()
        self.assertNotIn('notarize', state)
        self.assertEqual(state['dmgSign']['dmgSha256'], make_dmg.digest(self.image()))
        # a signed copy that is made again (its recorded inputs changed) leaves nothing signed for the old one
        state['sign']['inputs']['policy'] = 'changed'
        self.save(state)
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='sign'))[0], 0)
        self.assertNotIn('dmgSign', self.state())
        self.assertNotIn('notarize', self.state())

    def test_an_unsigned_image_is_refused_at_the_notarize_step_and_at_stage(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        fixtures.stand_in_unsigned(self.image())  # the signature is gone, the record still says what it said
        for steps in ('notarize', 'manifest,stage', 'stage'):
            with self.subTest(steps=steps):
                self.refused(steps)
        state = self.state()
        del state['dmgSign']  # and an image the record knows nothing about, whatever it is
        self.save(state)
        output = self.refused('notarize', 'was not signed with this identity')
        self.assertNotIn('notarize:', output.replace('sign-apply', ''))  # the stand-in notarization was never called

    def test_an_image_whose_record_was_made_to_fit_is_still_refused_when_the_image_is_not_signed(self):
        # an edited state.json (the digest of an unsigned image) does not make an unsigned image signed: the signature is read from
        # the image itself, by codesign, each time
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        fixtures.stand_in_unsigned(self.image())
        state = self.state()
        state['dmgSign']['dmgSha256'] = make_dmg.digest(self.image())
        self.save(state)
        self.refused('notarize', 'does not carry the signature of this identity', 'not code-signed')

    def test_an_image_changed_after_it_was_signed_is_refused(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        self.image().write_bytes(b'something else, in front of the signature' + self.image().read_bytes())
        self.refused('notarize', 'is not the one that was signed')

    def test_an_image_signed_by_anyone_else_is_never_signed_over_or_notarized(self):
        cases = {'another team\'s Developer ID': (self.OTHER, 'ZZZZZZZZZZ', {}),
                 'an Apple Development certificate': ('Apple Development: Someone Else (ABCDE12345)', 'ABCDE12345', {}),
                 'the right authority and another team': (build_release.IDENTITY, 'ZZZZZZZZZZ', {}),
                 'the right team and another authority': ('Developer ID Application: Other Name (RKS6P2346W)', build_release.TEAM_ID, {}),
                 'an ad hoc signature': ('-', 'not set', {'adhoc': True}),
                 'no secure timestamp': (build_release.IDENTITY, build_release.TEAM_ID, {'timestamp': False})}
        for label, (authority, team, extra) in cases.items():
            with self.subTest(label):
                shutil.rmtree(self.work, ignore_errors=True)
                self.codesign_state.joinpath('calls.jsonl').unlink(missing_ok=True)
                # the image is made (by a first run that stops short of it), and someone else signs it before the dmg step runs
                self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign'))[0], 0)
                make_dmg_body = b'stand-in disk image of ' + self.state()['sign']['signedTree'].encode()
                self.image().parent.mkdir(parents=True, exist_ok=True)
                self.image().write_bytes(make_dmg_body)
                fixtures.stand_in_sign(self.image(), authority, team, **extra)
                foreign = self.image().read_bytes()
                code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
                self.assertEqual(code, 1, output)
                self.assertIn('already signed, and not as expected', output)
                self.assertIn('never replaced', output)
                self.assertEqual(self.signs(), [], 'the signature was signed over')
                self.assertEqual(self.image().read_bytes(), foreign)
                self.assertNotIn('dmgSign', self.state())
                self.refused('notarize,manifest,stage')

    def test_an_image_that_the_record_binds_but_that_another_identity_signed_is_refused_by_the_readback(self):
        # the record is as it should be (an edited state.json), the signature on the image is not Crescent's
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        fixtures.stand_in_unsigned(self.image())
        fixtures.stand_in_sign(self.image(), self.OTHER, 'ZZZZZZZZZZ')
        state = self.state()
        state['dmgSign']['dmgSha256'] = make_dmg.digest(self.image())
        self.save(state)
        self.refused('notarize', 'does not carry the signature of this identity', 'ZZZZZZZZZZ')

    def test_the_signed_image_must_be_the_one_that_was_notarized(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg,notarize,manifest'))[0], 0)
        good = self.state()
        # the notarization record names another signed image than the one signed for this app and commit
        state = json.loads(json.dumps(good))
        state['notarize']['signedDmgSha256'] = '0' * 64
        self.save(state)
        self.refused('manifest,stage', 'notarized disk image is not the image that was signed')
        # the signed-image record is for another app or another commit
        for key, value in (('sourceTree', '1' * 64), ('commit', COMMIT_B), ('signedTree', '2' * 64), ('team', 'ZZZZZZZZZZ'),
                           ('identity', self.OTHER)):
            with self.subTest(key=key):
                state = json.loads(json.dumps(good))
                state['dmgSign'][key] = value
                self.save(state)
                self.refused('manifest,stage', 'was not signed with this identity for the app and source commit')
        self.save(good)
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='manifest,stage'))[0], 0)

    def test_an_image_swapped_after_notarization_for_another_signed_image_is_refused(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg,notarize,manifest'))[0], 0)
        stapled = self.image().read_bytes()
        # another image, signed and stapled alike, but not the notarized one
        self.image().write_bytes(stapled.replace(b'stand-in disk image of', b'stand-in disk image off', 1))
        self.refused('manifest,stage', 'not notarized as it is now')

    def test_the_signing_step_needs_the_app_signed_with_this_identity(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        self.image().unlink()
        state = self.state()
        state['sign']['inputs']['identity'] = '-'
        self.save(state)
        code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('was not signed with', output)
        self.assertEqual(len(self.signs()), 1)  # only the first run's

    def test_a_signing_failure_or_an_unreadable_signature_stops_the_run(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign'))[0], 0)
        for label, failure, fragment in (('signing fails', 'sign', 'Signing Crescent-0.1.0-arm64.dmg failed'),
                                         ('the readback fails', 'display', 'cannot read its signature')):
            with self.subTest(label):
                self.codesign_extra_env = {'FAKE_CODESIGN_FAIL': failure}
                shutil.rmtree(self.work / 'dmg', ignore_errors=True)
                code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
                self.assertEqual(code, 1, output)
                self.assertIn(fragment, output)
                self.assertNotIn('dmgSign', self.state())
        self.codesign_extra_env = {}
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='notarize'))[0], 1)  # the image was never recorded

    def test_the_signing_function_refuses_another_identity_even_when_the_preflight_is_bypassed(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign'))[0], 0)
        image = self.image()
        image.parent.mkdir(parents=True, exist_ok=True)
        image.write_bytes(b'an image')
        state = self.state()
        log = build_release.Log('test', stream=io.StringIO())
        for identity, team in (('Apple Development: Someone Else (ABCDE12345)', 'ABCDE12345'), (self.OTHER, 'ZZZZZZZZZZ'),
                               ('A' * 40, build_release.TEAM_ID), (build_release.IDENTITY, 'ZZZZZZZZZZ'),
                               (build_release.IDENTITY, None), ('-', None)):
            with self.subTest(identity=identity, team=team):
                state['sign']['inputs']['identity'] = identity
                args = argparse.Namespace(identity=identity, team_id=team)
                # a machine that has a codesign (so that its absence is not what refuses), and no process may start
                with self.assertRaisesRegex(build_release.sign_apply.SignError, '--identity|--team-id|ad hoc'), \
                        mock.patch.object(build_release.sign_apply.shutil, 'which', return_value='/stand-in/codesign'), \
                        mock.patch.object(subprocess, 'run', lambda *a, **k: self.fail('a process was started')):
                    build_release.sign_disk_image(args, True, self.work, self.work / 'app/Crescent Browser.app', image, state, log)
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])
        self.assertEqual(image.read_bytes(), b'an image')

    def test_a_signed_copy_that_changed_since_it_was_signed_gets_no_image_signature(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign'))[0], 0)
        changed = self.work / 'app/Crescent Browser.app/Contents/Resources/late.txt'
        changed.parent.mkdir(parents=True, exist_ok=True)
        changed.write_text('changed after the app was signed')
        code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
        self.assertEqual(code, 1, output)
        self.assertIn('changed since it was signed', output)
        self.assertIn('Nothing was signed', output)
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [], 'codesign was asked about the image')
        self.assertNotIn('dmgSign', self.state())
        # the same when the signed copy is gone, and again for the function itself, whoever calls it
        shutil.rmtree(self.work / 'app')
        code, output = self.run_builder(*self.argv('--first-release', steps='dmg'))
        self.assertEqual(code, 1, output)
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])
        changed.parent.mkdir(parents=True, exist_ok=True)
        changed.write_text('x')
        args = argparse.Namespace(identity=build_release.IDENTITY, team_id=build_release.TEAM_ID)
        with self.assertRaisesRegex(build_release.BuildError, 'changed since it was signed'):
            build_release.sign_disk_image(args, True, self.work, changed.parents[2], self.work / 'dmg/x.dmg', self.state(),
                                          build_release.Log('test', stream=io.StringIO()))
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])

    def test_a_real_identity_makes_the_image_only_of_an_app_that_verifies_and_an_ad_hoc_run_asks_nothing_of_it(self):
        self.assertEqual(self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))[0], 0)
        self.assertEqual(self.built, [True])  # make_dmg refuses a source that does not verify with codesign
        shutil.rmtree(self.work)
        self.built.clear()
        code, output = self.run_builder(*self.argv(identity='-', commit=None, record=False, archive=False, steps='plan,sign,dmg'))
        self.assertEqual(code, 0, output)
        self.assertEqual(self.built, [None])

    def test_an_ad_hoc_run_signs_no_image(self):
        code, output = self.run_builder(*self.argv(identity='-', commit=None, record=False, archive=False,
                                                   steps='plan,sign,dmg,notarize'))
        self.assertEqual(code, 0, output)
        self.assertIn('sign image: skipped', output)
        self.assertIn('notarize: skipped', output)
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])
        self.assertNotIn('dmgSign', self.state())
        self.assertNotIn(fixtures.SIGNATURE_MARK, self.image().read_bytes())

    def test_a_dry_run_prints_the_image_signing_command_and_runs_nothing(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg', execute=False))
        self.assertEqual(code, 0, output)
        self.assertIn("codesign --timestamp --sign 'Developer ID Application: Minyu Gao (RKS6P2346W)' ", output)
        self.assertIn('.dmg', output.split('sign image: dry-run', 1)[1].splitlines()[0])
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])
        self.assertFalse(self.work.exists())

    def test_a_refused_identity_prints_no_image_signing_command_in_a_dry_run(self):
        code, output = self.run_builder(*self.argv('--first-release', steps='dmg', execute=False,
                                                   identity='Apple Development: Someone Else (ABCDE12345)'))
        self.assertEqual(code, 1, output)
        self.assertNotIn('sign image: dry-run', output)
        self.assertEqual(fixtures.codesign_calls(self.codesign_state), [])

    def test_no_credential_reaches_the_audit_log_through_the_signing_step(self):
        # the profile is registered as a secret; a chatty codesign that prints it must not get it into the log or the console
        self.codesign_extra_env = {'FAKE_CODESIGN_ECHO': 'stand-in-profile and the rest of the credentials'}
        code, output = self.run_builder(*self.argv('--first-release', steps='plan,sign,dmg'))
        self.assertEqual(code, 0, output)
        log = (self.work / 'build-release.log.jsonl').read_text()
        self.assertIn('stand-in codesign says', log)  # it was captured and logged...
        self.assertNotIn('stand-in-profile', log + output)  # ...with the credential redacted
        self.assertIn('<redacted>', log)


del Flow  # the shared harness holds no tests of its own

if __name__ == '__main__':
    unittest.main()
