"""Build numbers in the release tooling: a resumed staging checks the signed manifest, the rollback floor is the one the
release it names really signed, and a build number is reserved across drafts (previous_manifest.py, publish.py,
build_release.stage_release).

Two tag families are desktop releases: `desktop-v*`, which every new release is made under, and `browser-v*`, the first
release's old name (browser-v0.1.0, build 1). The tests use desktop-v* tags, and BothTagFamilies pins that the old family
still counts as history (the build floor, the one outstanding draft) while publish.py makes new releases only under
desktop-v*.

GitHub is a stand-in (`gh` is replaced; no process starts) and nothing real is signed: the manifests are signed with an
ephemeral key made for each test from random bytes, held in memory only (no constant in this file derives a key, so no
signing key is published outside the exclusions). tests/release_gate_test.py and tests/build_release_test.py, which make
signing keys, are not run here."""
import base64
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_release  # noqa: E402
import previous_manifest  # noqa: E402
import publish  # noqa: E402
import release_fixtures as fixtures  # noqa: E402
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402
from audit import Log  # noqa: E402

BACKEND = unittest.skipUnless(um.available_backends() and os.name != 'nt', 'needs an Ed25519 backend')
REAL_RUN = subprocess.run


def only_openssl(command, *args, **kwargs):
    """The one process the tests let start: the Ed25519 backend. Nothing else (no `gh`, no signing tool) may."""
    if command[0] != 'openssl':
        raise AssertionError(f'a process was started: {command}')
    return REAL_RUN(command, *args, **kwargs)

REPOSITORY = release_verify.CONTRACT['repository']
TARGET = 'macos-arm64'
COMMIT = 'c' * 40
NEW, OLD = 'desktop-v', 'browser-v'  # the tag prefix a release is made under, and the first release's old one


def file_name(version, target=TARGET):
    return f'Crescent-Browser-v{version}-{target}.dmg'


class Signing(unittest.TestCase):
    """Manifests signed with an ephemeral key (random, in memory, this test only), and a pinned-key file with its public key."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-build-number-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.ed = um.backend()
        self.private = um.private_key_pem_from_seed(os.urandom(32))
        public = self.ed.public_key(self.private)
        self.keys_path = self.root / 'keys.json'
        self.keys_path.write_text(json.dumps({'schemaVersion': 1, 'keys': [
            {'keyId': 'test-key', 'publicKey': base64.b64encode(public).decode(), 'status': 'active'}]}))
        self.keys = um.load_keys(self.keys_path)

    def manifest_bytes(self, release, build, payload=b'dmg', age_days=0, family=NEW, **changes):
        """A manifest signed for the release `release` (a version) published under the tag prefix `family`; `changes`
        replace any of its fields."""
        fields = dict(version=release, build=build, channel='stable', platform='macos', arch='arm64',
                      url=release_verify.update_manifest_url(family + release, file_name(release)),
                      size=len(payload), sha256=hashlib.sha256(payload).hexdigest(), minimum_system_version='15.4',
                      release_notes=f'https://github.com/{REPOSITORY}/releases/tag/{family}{release}', rollout=1,
                      issued_at=int(time.time()) - age_days * 86400)
        fields.update(changes)
        envelope = um.sign_envelope({'manifest': um.make_manifest(**fields), 'signatures': []}, 'test-key', self.private,
                                    self.keys, self.ed)
        return um.dumps(envelope)


class FakeGitHub:
    """The calls previous_manifest.gh makes, answered from a list of releases and the files in them."""

    def __init__(self):
        self.releases, self.files, self.calls, self.next_id = [], {}, [], 1000

    def add(self, tag, data=None, draft=False, prerelease=False, name=None, bare=()):
        """A release with its manifest `data` (under `name`, default the manifest's own) and `bare` extra assets that have only
        a name (an installer, a checksum)."""
        assets = []
        if data is not None:
            version = tag.split('-v', 1)[1]
            name = name or file_name(version) + '.update.json'
            self.next_id += 1
            self.files[(tag, name)] = data
            self.files[self.next_id] = data
            assets = [{'id': self.next_id, 'name': name}]
        for bare_name in bare:
            self.next_id += 1
            assets.append({'id': self.next_id, 'name': bare_name})
        self.releases.append({'tag_name': tag, 'draft': draft, 'prerelease': prerelease, 'assets': assets})

    def __call__(self, *args):
        self.calls.append(args)
        if args == ('api', '--paginate', '--slurp', f'repos/{REPOSITORY}/releases?per_page=100'):
            return json.dumps([self.releases[:2], self.releases[2:]])  # two pages, as `gh api --paginate --slurp` gives
        if args[:2] == ('release', 'download') and args[3:6] == ('--repo', REPOSITORY, '--pattern') and args[7] == '--output':
            Path(args[8]).write_bytes(self.files[(args[2], args[6])])
            return ''
        if args[:3] == ('api', '-H', 'Accept: application/octet-stream') and args[3].startswith(f'repos/{REPOSITORY}/releases/assets/'):
            return self.files[int(args[3].rsplit('/', 1)[1])].decode()
        raise AssertionError(f'unexpected gh call: {args}')


@BACKEND
class Harness(Signing):
    def setUp(self):
        super().setUp()
        self.github = FakeGitHub()
        for patcher in (mock.patch.object(previous_manifest, 'gh', self.github),
                        mock.patch.object(subprocess, 'run', only_openssl)):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.scratch = self.root / 'scratch'
        self.scratch.mkdir()

    def fetch(self, drafts=False):
        return previous_manifest.fetch(TARGET, self.keys, self.scratch, drafts=drafts)

    def add(self, version, build, draft=False, prerelease=False, family=NEW, **manifest):
        self.github.add(family + version, self.manifest_bytes(version, build, family=family, **manifest), draft=draft,
                        prerelease=prerelease)

    def run_main(self, *argv):
        output = self.root / 'floor.update.json'
        output.unlink(missing_ok=True)
        with mock.patch('sys.stderr', io.StringIO()) as err, mock.patch('sys.stdout', io.StringIO()):
            code = previous_manifest.main(['--target', TARGET, '--keys', str(self.keys_path), '--output', str(output), *argv])
        return code, err.getvalue(), output.exists()


class RollbackFloor(Harness):
    def test_the_highest_build_is_the_floor_and_every_manifest_is_still_read(self):
        self.add('0.1.0', 7, age_days=200)
        self.add('0.2.0', 12, age_days=100)  # expired long ago: its build is still installed somewhere
        self.add('0.1.1', 8, age_days=10)
        self.github.add('desktop-v0.3.1')  # no macOS installer in it
        self.github.add('ios-v9.0.0', self.manifest_bytes('0.1.0', 99))  # another product
        tag, build, path = self.fetch()
        self.assertEqual((tag, build), ('desktop-v0.2.0', 12))
        self.assertEqual(release_verify.previous_build(path, self.keys, release_verify.previous_expectation(TARGET, tag)), 12)

    def test_a_manifest_that_is_not_this_targets_for_its_release_stops_the_run(self):
        """The attack: replace the newest release's manifest asset with an older, validly signed one (or another
        architecture's), so that the floor falls below the build that release really had."""
        wrong = {
            'another architecture': dict(arch='x64'),
            'the universal build': dict(arch='universal'),
            'another channel': dict(channel='beta'),
            'an older release\'s version': dict(version='0.1.0'),
            'another installer URL': dict(url=release_verify.update_manifest_url('desktop-v0.1.0', file_name('0.1.0'))),
            'another file under the same tag': dict(url=release_verify.update_manifest_url('desktop-v0.3.0', file_name('0.3.0', 'macos-x64'))),
        }
        for label, changes in wrong.items():
            with self.subTest(label):
                self.github = FakeGitHub()
                previous_manifest.gh = self.github
                self.add('0.1.0', 12)
                self.github.add('desktop-v0.3.0', self.manifest_bytes('0.3.0', 7, **changes))  # the newest release
                with self.assertRaisesRegex(ValueError, r'desktop-v0\.3\.0.*wrong-target'):
                    self.fetch()

    def test_an_older_manifest_under_a_newer_tag_cannot_hide_the_newer_build(self):
        # v0.3.0 really had build 100; its asset now holds v0.2.0's build 12. Reading only the highest claimed build
        # would give the floor 12 (from v0.2.0); reading each one against its own release refuses.
        self.add('0.2.0', 12)
        self.github.add('desktop-v0.3.0', self.manifest_bytes('0.2.0', 12))
        with self.assertRaisesRegex(ValueError, r'desktop-v0\.3\.0.*wrong-target'):
            self.fetch()

    def test_the_binding_applies_to_the_files_the_builder_and_the_gate_read_too(self):
        previous = self.root / 'previous.update.json'
        for label, changes in {'another architecture': dict(arch='x64'), 'another channel': dict(channel='beta')}.items():
            with self.subTest(label):
                previous.write_bytes(self.manifest_bytes('0.1.0', 12, **changes))
                with self.assertRaisesRegex(ValueError, 'does not verify.*wrong-target'):
                    release_verify.previous_build(previous, self.keys, release_verify.previous_expectation(TARGET))
        previous.write_bytes(self.manifest_bytes('0.1.0', 12))
        self.assertEqual(release_verify.previous_build(previous, self.keys, release_verify.previous_expectation(TARGET)), 12)

    def test_drafts_do_not_count_unless_asked(self):
        self.add('0.1.0', 100)
        self.add('0.2.0', 101, draft=True)
        self.assertEqual(self.fetch()[1], 100)
        self.assertEqual(self.fetch(drafts=True)[:2], ('desktop-v0.2.0', 101))
        # the draft's asset is read by its id: it has no tag page to download from
        self.assertTrue(any(call[:2] == ('api', '-H') for call in self.github.calls))


    def test_a_release_whose_manifest_was_renamed_or_removed_is_an_error_not_an_omission(self):
        # Published build 102 keeps its installer but its manifest asset is gone or renamed: leaving it out of the scan would
        # let the floor fall to 101 and a later release take 102 again.
        installer, manifest = file_name('0.2.0'), file_name('0.2.0') + '.update.json'
        cases = {
            'renamed': dict(data=self.manifest_bytes('0.2.0', 102), name=manifest + '.bak', bare=[installer]),
            'removed': dict(bare=[installer]),
            'only its checksum left': dict(bare=[installer + '.sha256']),
            'a copy under another name': dict(data=self.manifest_bytes('0.2.0', 102), name='update.json', bare=[installer]),
        }
        for label, kwargs in cases.items():
            with self.subTest(label):
                self.github = FakeGitHub()
                previous_manifest.gh = self.github
                self.add('0.1.0', 101)
                self.github.add('desktop-v0.2.0', **kwargs)
                with self.assertRaisesRegex(ValueError, r'desktop-v0\.2\.0 carries .* for macos-arm64 but not .*\.update\.json') as refused:
                    self.fetch()
                message = str(refused.exception)
                self.assertIn('the only remedy is to restore the missing manifest asset', message)
                self.assertIn('publishing a new release with a higher build does not help', message)
                self.assertNotIn('or publish a new release', message)  # a higher build is no way out of this
                self.assertIn('Do not delete the release or any of its assets', message)
                self.assertNotIn('(or delete the release)', message)  # it never offers deleting anything
        self.github = FakeGitHub()
        previous_manifest.gh = self.github
        self.add('0.1.0', 101)
        self.add('0.2.0', 102)
        self.assertEqual(self.fetch()[:2], ('desktop-v0.2.0', 102))  # with its manifest, the same release is the floor

    def test_a_release_without_this_targets_assets_is_still_not_an_error(self):
        self.add('0.1.0', 101)
        self.github.add('desktop-v0.2.0', bare=['Crescent-Browser-v0.2.0-windows-x64.exe', 'Crescent-Browser-v0.2.0-linux-x64.AppImage'])
        self.github.add('desktop-v0.3.0')  # nothing at all
        self.github.add('ios-v1.0.0', bare=['Crescent-Browser-v1.0.0-macos-arm64.dmg'])  # another product's tag
        self.assertEqual(self.fetch()[:2], ('desktop-v0.1.0', 101))

    def test_the_one_windows_release_from_before_windows_had_manifests_keeps_its_number(self):
        def fetch():
            return previous_manifest.fetch('windows-x64', self.keys, self.scratch)
        old = 'Crescent-Browser-v0.1.6-windows-x64.exe'
        self.github.add('desktop-v0.1.6', bare=[old])
        self.assertEqual(fetch(), ('desktop-v0.1.6', 7, None))
        output = self.root / 'windows.update.json'
        def main(*argv):
            with mock.patch('sys.stderr', io.StringIO()) as err, mock.patch('sys.stdout', io.StringIO()):
                return previous_manifest.main(['--target', 'windows-x64', '--keys', str(self.keys_path), '--output', str(output), *argv]), err.getvalue()
        self.assertEqual(main('--build', '8'), (0, ''))
        self.assertFalse(output.exists())
        self.assertIn('desktop-v0.1.6 is build 7', main('--build', '7')[1])
        self.assertIn('not the first release', main('--first-release', '--build', '8')[1])
        # Any other release without its manifest is an error for Windows as it is for macOS.
        self.github.add('desktop-v0.1.7', bare=['Crescent-Browser-v0.1.7-windows-x64.exe'])
        with self.assertRaisesRegex(ValueError, 'desktop-v0.1.7 carries'):
            fetch()

    def test_a_draft_without_its_manifest_matters_only_when_drafts_do(self):
        self.add('0.1.0', 101)
        self.github.add('desktop-v0.2.0', draft=True, bare=[file_name('0.2.0')])
        self.assertEqual(self.fetch()[1], 101)
        with self.assertRaisesRegex(ValueError, 'desktop-v0.2.0 carries'):
            self.fetch(drafts=True)

    def test_the_first_release_flag_does_not_hide_a_release_with_no_manifest(self):
        self.github.add('desktop-v0.1.0', bare=[file_name('0.1.0')])
        code, error, wrote = self.run_main('--first-release')
        self.assertEqual((code, wrote), (1, False))
        self.assertIn('carries', error)
        self.assertEqual(self.run_main()[0], 1)

    def test_a_requested_build_must_be_above_the_floor_before_anything_else_runs(self):
        self.add('0.1.0', 100)
        for build in ('100', '99', '1'):
            with self.subTest(build=build):
                code, error, wrote = self.run_main('--build', build)
                self.assertEqual((code, wrote), (1, False))
                self.assertIn('is not above the last release', error)
        self.assertEqual(self.run_main('--build', '101')[::2], (0, True))
        self.assertEqual(self.run_main()[::2], (0, True))  # without --build: the floor alone, as before
        self.github.releases.clear()
        self.assertEqual(self.run_main('--first-release', '--build', '1')[::2], (0, False))


class PublishHarness(Harness):
    """What publish.py is run against: a release input folder, and the draft it makes."""

    def release_input(self, version, build):
        directory = self.root / f'input-{version}-{build}-{len(list(self.root.glob("input-*")))}'
        directory.mkdir()
        name = file_name(version)
        (directory / (name + '.update.json')).write_bytes(self.manifest_bytes(version, build))
        data = {'tag': 'desktop-v' + version, 'targets': {TARGET: {'file': name, 'sha256': 'a' * 64}}}
        return directory, data

    def check(self, version, build):
        directory, data = self.release_input(version, build)
        return publish.check_build_numbers(directory, data, self.keys)

    def run_publish(self, version, build):
        """publish.main in a folder of its own: returns the `gh release create` commands it ran."""
        directory, data = self.release_input(version, build)
        created = []

        def run(command, *args, **kwargs):
            if command[:3] == ['gh', 'release', 'create']:
                created.append(list(command))
                return subprocess.CompletedProcess(command, 0)
            return only_openssl(command, *args, **kwargs)

        env = {'RELEASE_TAG': 'desktop-v' + version, 'SOURCE_COMMIT': COMMIT, 'GH_REPO': REPOSITORY}
        previous_directory = Path.cwd()
        (self.root / 'cwd').mkdir(exist_ok=True)
        os.chdir(self.root / 'cwd')
        link = self.root / 'cwd/release-input'
        if link.is_symlink():
            link.unlink()
        link.symlink_to(directory)
        try:
            with mock.patch.dict(os.environ, env), mock.patch.object(publish, 'inspect', return_value=data), \
                    mock.patch.object(publish, 'verify_update_manifests',
                                      return_value=[directory / (file_name(version) + '.update.json')]), \
                    mock.patch.object(publish, 'UPDATE_KEYS', self.keys_path), \
                    mock.patch.object(subprocess, 'run', run):
                (directory / file_name(version)).write_bytes(b'dmg')
                try:
                    publish.main()
                    return 0, created
                except SystemExit as error:
                    return str(error), created
        finally:
            os.chdir(previous_directory)


class Reservation(PublishHarness):
    """Two tags, two runs, one build number: the second to publish finds the first's draft."""

    def test_a_second_draft_with_the_same_number_is_refused(self):
        self.add('0.1.0', 100)
        self.assertEqual(self.check('0.2.0', 101), [(TARGET, 101, 100)])  # run A passes...
        self.add('0.2.0', 101, draft=True)  # ...and its draft exists
        with self.assertRaisesRegex(ValueError, r'Build 101 for macos-arm64 is not above 101, which desktop-v0\.2\.0 already holds'):
            self.check('0.2.1', 101)  # run B, same number
        with self.assertRaisesRegex(ValueError, 'not above 101'):
            self.check('0.2.1', 100)
        self.assertEqual(self.check('0.2.1', 102)[0][1], 102)

    def test_the_published_floor_still_applies_without_drafts_and_a_first_release_has_none(self):
        with mock.patch.object(previous_manifest, 'gh', FakeGitHub()):
            self.assertEqual(self.check('0.1.0', 1), [(TARGET, 1, None)])
        self.add('0.1.0', 100)
        with self.assertRaisesRegex(ValueError, 'not above 100'):
            self.check('0.2.0', 100)

    def test_other_products_and_drafts_without_a_manifest_reserve_nothing(self):
        self.add('0.1.0', 100)
        self.github.add('ios-v1.0.0', self.manifest_bytes('0.1.0', 500), draft=True)
        self.github.add('desktop-v0.1.5', draft=True)
        self.assertEqual(self.check('0.2.0', 101)[0][1:], (101, 100))

    def test_a_draft_that_cannot_be_read_stops_the_release(self):
        self.add('0.1.0', 100)
        self.github.add('desktop-v0.2.0', self.manifest_bytes('0.2.0', 500, arch='x64'), draft=True)
        with self.assertRaisesRegex(ValueError, 'wrong-target'):
            self.check('0.3.0', 600)
        self.github.releases[-1]['assets'][0].pop('id')
        with self.assertRaisesRegex(ValueError, 'without an asset id'):
            self.check('0.3.0', 600)

    def test_a_listing_that_fails_is_not_an_empty_one(self):
        def failing(*args):
            raise ValueError('gh api failed: HTTP 502')
        with mock.patch.object(previous_manifest, 'gh', failing), self.assertRaisesRegex(ValueError, 'HTTP 502'):
            self.check('0.2.0', 101)

    def test_the_draft_is_created_only_after_the_number_is_checked(self):
        self.add('0.1.0', 100)
        code, created = self.run_publish('0.2.0', 101)
        self.assertEqual(code, 0)
        self.assertEqual([c[:3] for c in created], [['gh', 'release', 'create']])
        # the number check is the second guard: with the draft listing hidden from the one-draft rule it still stops a duplicate
        self.add('0.2.0', 101, draft=True)
        with mock.patch.object(previous_manifest, 'outstanding_drafts', return_value=[]):
            code, created = self.run_publish('0.2.1', 101)
        self.assertIn('not above 101', str(code))
        self.assertEqual(created, [], 'a draft was created with a build number another draft holds')

    def test_one_draft_is_outstanding_at_a_time(self):
        # Drafts 101 and 102 must never both exist: the owner could publish 102 first and then 101.
        self.add('0.1.0', 100)
        self.assertEqual(self.run_publish('0.2.0', 101)[0], 0)  # draft 101 is made...
        self.add('0.2.0', 101, draft=True)                      # ...and waits
        code, created = self.run_publish('0.3.0', 102)           # a second run reaches the draft job
        self.assertIn('desktop-v0.2.0 is still waiting', str(code))
        self.assertIn('Publish it, or delete it', str(code))
        self.assertEqual(created, [], 'a second draft was made while one was waiting')
        # the owner's way on: delete the waiting draft, or publish it, then the next one is made
        self.github.releases[-1]['draft'] = False
        self.assertEqual(self.run_publish('0.3.0', 102)[0], 0)  # published 101 is the floor, 102 is above it
        self.github.releases.pop()
        self.assertEqual(self.run_publish('0.3.0', 101)[0], 0)  # deleted: its number is free again

    def test_the_same_tags_own_draft_and_every_desktop_draft_count_but_other_products_do_not(self):
        self.add('0.1.0', 100)
        self.github.add('ios-v1.0.0', draft=True)
        self.github.add('hub-v1.0.0', draft=True)
        self.assertEqual(self.run_publish('0.2.0', 101)[0], 0)
        self.github.add('desktop-v0.2.0', draft=True)  # a draft for the very tag being made
        code, created = self.run_publish('0.2.0', 101)
        self.assertIn('desktop-v0.2.0 is still waiting', str(code))
        self.assertEqual(created, [])

    def test_a_listing_that_cannot_be_read_stops_before_any_draft(self):
        def failing(*args):
            raise ValueError('gh api failed: HTTP 502')
        with mock.patch.object(previous_manifest, 'gh', failing):
            code, created = self.run_publish('0.2.0', 101)
        self.assertIn('HTTP 502', str(code))
        self.assertEqual(created, [])


class BothTagFamilies(PublishHarness):
    """The first release, browser-v0.1.0 (build 1), was published under the old tag name, and releases are never renamed.
    Everything that looks at EARLIER releases therefore reads both families next to each other (the build floor, the one
    outstanding draft); only a NEW release is restricted to desktop-v*."""

    def test_the_first_release_under_the_old_name_is_the_floor(self):
        self.add('0.1.0', 1, family=OLD)
        self.assertEqual(self.fetch()[:2], ('browser-v0.1.0', 1))
        self.assertEqual(self.run_main('--build', '2')[::2], (0, True))  # the next release must be above build 1
        for build in ('1', '0'):
            with self.subTest(build=build):
                code, error, wrote = self.run_main('--build', build)
                self.assertEqual((code, wrote), (1, False))
                self.assertIn('is not above the last release', error)
                self.assertIn('browser-v0.1.0 is build 1', error)
        code, error, wrote = self.run_main('--first-release')  # and it is not "the first release" any more
        self.assertEqual((code, wrote), (1, False))
        self.assertIn('browser-v0.1.0 (build 1) is published', error)

    def test_the_floor_is_the_highest_build_across_both_families(self):
        self.add('0.1.0', 7, family=OLD)
        self.add('0.1.1', 5)  # a lower build under the new name does not lower it
        self.assertEqual(self.fetch()[:2], ('browser-v0.1.0', 7))
        self.add('0.2.0', 12)
        self.assertEqual(self.fetch()[:2], ('desktop-v0.2.0', 12))
        self.add('0.3.0', 40, family=OLD, draft=True)  # a draft counts only when drafts do, under either name
        self.assertEqual(self.fetch()[:2], ('desktop-v0.2.0', 12))
        self.assertEqual(self.fetch(drafts=True)[:2], ('browser-v0.3.0', 40))

    def test_a_manifest_is_read_against_the_tag_it_is_published_under(self):
        # The same installer name under the other family's download URL is another release's manifest, not this one's.
        self.github.add('browser-v0.1.0', self.manifest_bytes('0.1.0', 1, family=NEW))
        with self.assertRaisesRegex(ValueError, r'browser-v0\.1\.0.*wrong-target'):
            self.fetch()
        self.github = FakeGitHub()
        previous_manifest.gh = self.github
        self.github.add('desktop-v0.1.1', self.manifest_bytes('0.1.1', 2, family=OLD))
        with self.assertRaisesRegex(ValueError, r'desktop-v0\.1\.1.*wrong-target'):
            self.fetch()

    def test_an_old_name_release_that_lost_its_manifest_is_an_error_not_an_omission(self):
        self.github.add('browser-v0.1.0', bare=[file_name('0.1.0')])
        with self.assertRaisesRegex(ValueError, r'browser-v0\.1\.0 carries .* for macos-arm64 but not .*\.update\.json'):
            self.fetch()

    def test_a_draft_of_either_family_is_outstanding_and_other_products_are_not(self):
        self.add('0.1.0', 1, family=OLD)
        for tag in ('ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'v0.1.5', 'desktop-v0.1', 'xbrowser-v0.1.5'):
            self.github.add(tag, draft=True)
        self.assertEqual(previous_manifest.outstanding_drafts(), [])  # the published browser-v0.1.0 is no draft
        self.github.add('browser-v0.1.5', draft=True)
        self.github.add('desktop-v0.1.6', draft=True)
        self.assertEqual(previous_manifest.outstanding_drafts(), ['browser-v0.1.5', 'desktop-v0.1.6'])

    def test_a_new_release_is_checked_against_the_first_release_and_made_under_the_new_name(self):
        self.add('0.1.0', 1, family=OLD)
        with self.assertRaisesRegex(ValueError, r'Build 1 for macos-arm64 is not above 1, which browser-v0\.1\.0 already holds'):
            self.check('0.1.1', 1)
        self.assertEqual(self.check('0.1.1', 2), [(TARGET, 2, 1)])
        code, created = self.run_publish('0.1.1', 1)
        self.assertIn('not above 1', str(code))
        self.assertEqual(created, [])
        code, created = self.run_publish('0.1.1', 2)
        self.assertEqual(code, 0)
        command = created[0]
        self.assertEqual(command[3], 'desktop-v0.1.1')  # the tag
        self.assertEqual(command[command.index('--title') + 1], 'Crescent Browser v0.1.1')  # the title keeps the bare version
        self.assertNotIn('browser-v0.1.1', command)

    def test_a_waiting_draft_under_the_old_name_still_blocks_the_next_draft(self):
        self.add('0.1.0', 1, family=OLD)
        self.add('0.1.1', 2, family=OLD, draft=True)
        code, created = self.run_publish('0.1.2', 3)
        self.assertIn('browser-v0.1.1 is still waiting', str(code))
        self.assertIn('Publish it, or delete it', str(code))
        self.assertEqual(created, [], 'a draft was made while one under the old name was waiting')

    def test_publish_refuses_to_make_a_release_under_the_old_name(self):
        directory, data = self.release_input('0.1.1', 2)
        record = {'tag': 'browser-v0.1.1', 'sourceCommit': COMMIT, 'buildType': 'official', 'componentBuild': False,
                  'targets': data['targets']}
        (directory / 'release-input.json').write_text(json.dumps(record))
        (self.root / 'cwd').mkdir(exist_ok=True)
        link = self.root / 'cwd/release-input'
        if link.is_symlink():
            link.unlink()
        link.symlink_to(directory)
        env = {'RELEASE_TAG': 'browser-v0.1.1', 'SOURCE_COMMIT': COMMIT, 'GH_REPO': REPOSITORY}

        def no_process(command, *args, **kwargs):
            raise AssertionError(f'a process was started: {command}')

        previous_directory = Path.cwd()
        os.chdir(self.root / 'cwd')
        try:
            with mock.patch.dict(os.environ, env), mock.patch.object(subprocess, 'run', no_process), \
                    self.assertRaisesRegex(ValueError, r'desktop-vMAJOR\.MINOR\.PATCH.*browser-v\* is the first release'):
                publish.main()
        finally:
            os.chdir(previous_directory)


@BACKEND
class ResumedStaging(Signing):
    """A manifest left in the work directory by an earlier run is checked for what it signs, not for what was asked."""

    def setUp(self):
        super().setUp()
        self.dmg = self.root / 'Crescent-0.1.0-arm64.dmg'
        self.dmg.write_bytes(b'dmg')
        self.manifest = self.root / 'manifest.update.json'

    def stage(self, signed_build, build, previous_build):
        self.manifest.write_bytes(self.manifest_bytes('0.1.0', signed_build, payload=b'dmg'))
        self.input = self.root / 'release-input'
        return build_release.stage_release(self.input, self.dmg, self.manifest, '0.1.0', 'arm64', COMMIT, self.keys_path,
                                           Log('test', stream=io.StringIO()), build=build, previous_build=previous_build)

    def test_the_ephemeral_key_is_not_a_published_key(self):
        self.assertNotIn(self.ed.public_key(self.private), release_verify.published_test_keys())

    def test_the_signed_build_must_be_the_requested_one(self):
        with self.assertRaisesRegex(build_release.BuildError, 'is build 5, not the requested build 6'):
            self.stage(5, 6, 4)
        self.assertFalse(self.input.exists(), 'something was staged')

    def test_the_signed_build_must_be_above_the_last_release(self):
        for previous in (5, 6):
            with self.subTest(previous=previous), self.assertRaisesRegex(build_release.BuildError, 'rollback'):
                self.stage(5, 5, previous)
        self.assertFalse(self.input.exists())

    def test_the_manifest_must_be_for_this_target(self):
        self.manifest.write_bytes(self.manifest_bytes('0.1.0', 6, payload=b'dmg', arch='x64'))
        with self.assertRaisesRegex(build_release.BuildError, 'wrong-target'):
            build_release.check_signed_build(self.manifest, self.keys_path, 6, 5, 'macos-arm64')

    def test_the_matching_build_is_signed_checked_and_staged(self):
        # (The verifier's refusal of a published test key does not apply to this ephemeral key.)
        self.assertEqual(self.stage(6, 6, 5)['targets'][TARGET]['file'], file_name('0.1.0'))
        self.assertTrue((self.input / (file_name('0.1.0') + '.update.json')).is_file())
        self.assertEqual(self.stage(6, 6, None)['tag'], 'desktop-v0.1.0')  # the first release: no earlier build

    def test_the_builders_staging_step_passes_the_request_and_the_last_release_on(self):
        calls = []

        def stage(*args, **kwargs):
            calls.append(kwargs)

        app = fixtures.build_app(self.root / 'src', bundle_id='com.crescentbrowser.macos', version='0.1.0',
                                 minimum_system='15.4', update_build=6)  # the build job writes it; the preflight refuses an app without it
        work = self.root / 'work'
        (work / 'dmg').mkdir(parents=True)
        (work / 'dmg/Crescent-0.1.0-arm64.dmg').write_bytes(b'dmg')
        args_gn = self.root / 'args.gn'
        args_gn.write_text('is_component_build=false\nis_official_build=true\n')
        archive = fixtures.app_archive(app, self.root / 'archive')  # a release is bound from its first step: this archive's app
        record = fixtures.build_record(self.root / 'build.json', archive, args_gn, COMMIT)
        previous = self.root / 'previous.update.json'
        previous.write_bytes(self.manifest_bytes('0.0.9', 4, payload=b'x'))
        argv = ['--app', app, '--work-dir', work, '--version', '0.1.0', '--build', 6, '--arch', 'arm64', '--identity',
                build_release.IDENTITY, '--team-id', build_release.TEAM_ID, '--steps', 'stage', '--source-commit', COMMIT,
                '--build-args', args_gn, '--build-record', record, '--app-archive', archive,
                '--update-keys', self.keys_path, '--previous-manifest', previous, '--execute']
        with mock.patch.object(build_release, 'stage_release', stage), mock.patch.object(build_release, 'vet_release'), \
                mock.patch.object(build_release, 'check_build_type', return_value=('official', False)), \
                mock.patch('sys.stdout', io.StringIO()) as out:
            code = build_release.main([str(part) for part in argv])
        self.assertEqual(code, 0, out.getvalue())
        self.assertEqual([(c['build'], c['previous_build']) for c in calls], [(6, 4)])


del Signing, Harness, PublishHarness  # shared fixtures, no tests of their own


class Workflow(unittest.TestCase):
    def test_the_draft_job_runs_one_at_a_time_across_runs_and_checks_before_it_creates(self):
        source = (ROOT / '.github/workflows/release.yml').read_text()
        draft = source[source.index('\n  draft:'):source.index('\n  # Reserved tag families')]
        self.assertRegex(draft, r'(?m)^    concurrency:\n      group: browser-release-draft\n')  # one name for every run and tag
        self.assertIn('cancel-in-progress: false', draft)
        script = (ROOT / 'tools/release/publish.py').read_text()
        body = script[script.index('def main():'):]  # the call sites, not the definitions above it
        create = body.index("'gh', 'release', 'create'")
        for call in (r'check_one_draft\(previous_manifest\.outstanding_drafts\(\)\)',
                     r'check_build_numbers\(directory, data, update_manifest\.load_keys\(UPDATE_KEYS\)\)'):
            with self.subTest(call=call):
                found = re.search(r'(?m)^\s+' + call, body)  # a statement of its own, not a comment
                self.assertTrue(found, 'the call was removed from main()')
                self.assertLess(found.start(), create)
        self.assertLess(re.search(r'(?m)^\s+check_one_draft', body).start(), re.search(r'(?m)^\s+check_build_numbers', body).start())

    def test_the_owner_step_order_is_written_down(self):
        text = (ROOT / 'docs/releases.md').read_text()
        self.assertIn('One draft at a time', text)
        self.assertIn('Publish it, or delete it, before dispatching the next release', text)
        self.assertIn('NEVER delete a published release or any of its assets', text)
        self.assertIn('a deleted release lowers it, and **nothing on GitHub shows that once the release is gone**', text)
        self.assertIn('keep verified backups of every release\'s assets outside GitHub', text)  # BEFORE a release is published
        self.assertLess(text.index('keep verified backups of every release'), text.index('NEVER delete a published release'))
        self.assertIn('the only remedy is to restore it from the verified backup', text)
        self.assertIn('Publishing a new release with a higher build does not help', text)
        self.assertNotIn('to move on, publish a new release with a higher build', text)

    def test_the_local_signing_example_names_the_build_floor_and_only_supported_architectures(self):
        text = (ROOT / 'docs/signing.md').read_text()
        example = text[text.index('tools/release/build_release.py --work-dir'):]
        example = example[:example.index('```')]
        self.assertIn('(--previous-manifest <the last release\'s update manifest> | --first-release)', example)
        self.assertNotIn('x86_64', text)
        self.assertIn('--arch <arm64|x64|universal>', example)
        self.assertEqual(sorted(build_release.make_dmg.ARCHES), ['arm64', 'universal', 'x64'])  # what the example lists


class DraftNotes(unittest.TestCase):
    """The draft's first text calls an installer signed only when it is."""
    def test_signed_installers(self):
        notes = publish.release_notes('v0.2.0', 'a' * 40, {'macos-arm64': {}, 'windows-x64': {}})
        self.assertIn('Production-signed installers verified', notes)
        self.assertNotIn('not signed', notes)

    def test_an_unsigned_windows_installer_is_said_and_not_counted_as_signed(self):
        notes = publish.release_notes('v0.2.0', 'a' * 40, {'macos-arm64': {}, 'windows-x64': {}}, unsigned_windows=True)
        self.assertIn('release workflow: macos-arm64.', notes)
        self.assertIn('**Windows: this installer is not signed.**', notes)
        alone = publish.release_notes('v0.2.0', 'a' * 40, {'windows-x64': {}}, unsigned_windows=True)
        self.assertNotIn('Production-signed', alone)

    def test_the_choice_needs_a_windows_installer(self):
        with self.assertRaises(SystemExit):
            publish.release_notes('v0.2.0', 'a' * 40, {'macos-arm64': {}}, unsigned_windows=True)


if __name__ == '__main__':
    unittest.main()
