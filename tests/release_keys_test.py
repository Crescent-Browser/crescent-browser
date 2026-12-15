"""The key exclusions of the release tools do not depend on optional files (tools/release/excluded_keys.py, verify.py,
filter_list_manifest.py, update_manifest.py): the published test keys are held with the loaders, missing or unreadable trust
data stops the loaders instead of emptying a check, and the standalone verifier refuses a published key unless asked.

No key is read. The public keys are values from the committed vectors, the committed production pin, or random bytes made for
each run (never a constant that derives a key). Only the rotation tests sign anything, with ephemeral keys made from random bytes
in memory for each test. The existing update_manifest_test.py and filter_list_manifest_test.py, which make keys, are not run here."""
import base64
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import excluded_keys  # noqa: E402
import filter_list_manifest as flm  # noqa: E402
import previous_manifest  # noqa: E402
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

PRODUCTION = json.loads((ROOT / 'release/update-signing-keys.json').read_text())['keys'][0]
FIXED_TEST_KEY = base64.b64encode(os.urandom(32)).decode()  # random for this run: published nowhere, not a key anyone holds


def key_list(*entries):
    return {'schemaVersion': 1, 'keys': [{'keyId': key_id, 'publicKey': public, 'status': 'active'}
                                         for key_id, public in entries]}


class Excluded(unittest.TestCase):
    def test_the_held_list_covers_every_key_the_fixtures_print(self):
        with mock.patch.object(um, 'backend', side_effect=RuntimeError('no backend')):  # only what the files print
            printed = release_verify.keys_in_vectors(release_verify.TEST_VECTORS) | \
                release_verify.keys_in_vectors(release_verify.LIST_TEST_VECTORS)
        self.assertTrue(printed)
        self.assertLessEqual(printed, excluded_keys.EXCLUDED_TEST_KEYS)

    @unittest.skipUnless(um.available_backends(), 'needs an Ed25519 backend to derive the keys of the printed seeds')
    def test_the_held_list_is_exactly_the_keys_of_the_fixtures_with_their_seeds(self):
        derived = release_verify.keys_in_vectors(release_verify.TEST_VECTORS) | \
            release_verify.keys_in_vectors(release_verify.LIST_TEST_VECTORS)
        self.assertEqual(excluded_keys.EXCLUDED_TEST_KEYS, derived)

    def test_the_production_pin_is_not_in_it(self):
        self.assertNotIn(base64.b64decode(PRODUCTION['publicKey']), excluded_keys.EXCLUDED_TEST_KEYS)
        # A key that is not excluded is accepted, and is refused the moment it is added to the exclusions: the check can fail.
        listed = um.load_keys(key_list(('some-id', FIXED_TEST_KEY)))
        release_verify.refuse_test_keys(listed)
        with mock.patch.object(excluded_keys, 'EXCLUDED_TEST_KEYS',
                               excluded_keys.EXCLUDED_TEST_KEYS | {base64.b64decode(FIXED_TEST_KEY)}), \
                self.assertRaisesRegex(ValueError, 'published test key'):
            release_verify.refuse_test_keys(listed)

    def test_a_checkout_without_the_fixtures_still_refuses_every_published_key(self):
        missing = Path('/nonexistent/vectors.json')
        with mock.patch.object(release_verify, 'TEST_VECTORS', missing), mock.patch.object(release_verify, 'LIST_TEST_VECTORS', missing):
            self.assertEqual(release_verify.published_test_keys(), set(excluded_keys.EXCLUDED_TEST_KEYS))
            for key in sorted(excluded_keys.EXCLUDED_TEST_KEYS):
                with self.subTest(key=base64.b64encode(key).decode()), self.assertRaisesRegex(ValueError, 'published test key'):
                    release_verify.refuse_test_keys(um.load_keys(key_list(('some-id', base64.b64encode(key).decode()))))
                with self.assertRaisesRegex(ValueError, 'test key'):
                    flm.load_keys(key_list(('lists-1', base64.b64encode(key).decode())))
            release_verify.refuse_test_keys(um.load_keys(key_list(('some-id', FIXED_TEST_KEY))))

    def test_vectors_that_are_named_but_cannot_be_read_stop_the_check(self):
        with tempfile.TemporaryDirectory() as temp:
            broken = Path(temp) / 'vectors.json'
            broken.write_text('not json')
            for vectors in (broken, Path(temp) / 'absent.json'):
                with self.subTest(vectors=vectors.name), self.assertRaisesRegex(ValueError, 'cannot be read'):
                    release_verify.published_test_keys(vectors)
                with self.assertRaisesRegex(ValueError, 'cannot be read'):
                    release_verify.refuse_test_keys(um.load_keys(key_list(('id-a', FIXED_TEST_KEY))), vectors)
            with mock.patch.object(release_verify, 'TEST_VECTORS', broken), \
                    self.assertRaisesRegex(ValueError, 'cannot be read'):  # present but unreadable: not an empty file
                release_verify.published_test_keys()


class FilterListLoader(unittest.TestCase):
    def test_without_the_app_update_keys_no_list_key_is_accepted(self):
        data = key_list(('lists-1', FIXED_TEST_KEY))
        self.assertEqual(list(flm.load_keys(data)), ['lists-1'])  # with the committed file, a real-looking key loads
        with tempfile.TemporaryDirectory() as temp:
            broken = Path(temp) / 'update-signing-keys.json'
            broken.write_text('{}')
            for updates in (Path(temp) / 'absent.json', broken):
                for allow in (False, True):
                    with self.subTest(updates=updates.name, allow_test_keys=allow), \
                            mock.patch.object(release_verify, 'UPDATE_KEYS', updates), \
                            self.assertRaisesRegex(ValueError, 'cannot be read'):
                        flm.load_keys(data, allow_test_keys=allow)

    def test_the_app_update_key_never_signs_lists(self):
        with self.assertRaisesRegex(ValueError, 'app-update key'):
            flm.load_keys(key_list(('lists-1', PRODUCTION['publicKey'])))
        with self.assertRaisesRegex(ValueError, 'app-update key'):
            flm.load_keys(key_list(('lists-1', PRODUCTION['publicKey'])), allow_test_keys=True)


class StandaloneVerifier(unittest.TestCase):
    """update_manifest.py create | sign | verify do not take a published key unless told."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.envelope = self.root / 'envelope.json'
        self.envelope.write_text('{}')
        self.keys = {name: self.write_keys(name, key) for name, key in
                     (('published', base64.b64encode(sorted(excluded_keys.EXCLUDED_TEST_KEYS)[0]).decode()),
                      ('other', FIXED_TEST_KEY))}

    def write_keys(self, name, public):
        path = self.root / f'{name}.json'
        path.write_text(json.dumps(key_list(('test-key', public))))
        return path

    def cli(self, *argv):
        with mock.patch('sys.stdout', io.StringIO()) as out, mock.patch('sys.stderr', io.StringIO()) as err:
            code = um.main([str(part) for part in argv])
        return code, out.getvalue(), err.getvalue()

    def test_verify_refuses_a_published_key_before_it_reads_the_manifest_for_anything_else(self):
        code, _, error = self.cli('verify', self.envelope, '--keys', self.keys['published'], '--staging')
        self.assertEqual(code, 1)
        self.assertIn('published test key', error)

    def test_the_flag_lets_a_conformance_experiment_through_to_the_verification(self):
        code, out, _ = self.cli('verify', self.envelope, '--keys', self.keys['published'], '--staging', '--allow-test-keys')
        self.assertEqual(code, 2)  # reached the verification itself, which rejects the empty envelope
        self.assertIn('"result": "reject"', out)

    def test_another_key_is_not_affected(self):
        code, out, _ = self.cli('verify', self.envelope, '--keys', self.keys['other'], '--staging')
        self.assertEqual(code, 2, out)

    def test_signing_with_a_published_key_stops_before_the_private_key_is_read(self):
        absent = self.root / 'absent.pem'
        for command in (('create', '--dmg', self.root / 'x.dmg', '--version', '1.0.0', '--channel', 'stable', '--platform',
                         'macos', '--arch', 'arm64', '--url', 'https://example.invalid/x', '--minimum-system-version',
                         '15.4', '--release-notes', 'https://example.invalid/n', '--build', 1, '--output',
                         self.root / 'out.json'), ('sign', self.envelope)):
            with self.subTest(command=command[0]):
                code, _, error = self.cli(*command, '--key-id', 'test-key', '--private-key', absent, '--keys',
                                          self.keys['published'])
                self.assertEqual(code, 1)
                self.assertIn('published test key', error)
                self.assertNotIn('absent.pem', error)  # the private key's path was never opened


@unittest.skipUnless(um.available_backends(), 'needs an Ed25519 backend')
class Rotation(unittest.TestCase):
    """A key is retired and a new one pinned: history stays readable, new manifests need the active key."""

    def setUp(self):
        self.ed = um.backend()
        self.old, self.new, self.stranger = (um.private_key_pem_from_seed(os.urandom(32)) for _ in range(3))  # ephemeral
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.keys = self.pin(('crescent-old', self.old, 'retired'), ('crescent-new', self.new, 'active'))

    def pin(self, *entries):
        data = {'schemaVersion': 1, 'keys': [{'keyId': key_id, 'publicKey': base64.b64encode(self.ed.public_key(private)).decode(),
                                              'status': status} for key_id, private, status in entries]}
        return um.load_keys(data)

    def manifest(self, private, key_id, build=7):
        fields = dict(version='0.1.0', build=build, channel='stable', platform='macos', arch='arm64',
                      url=release_verify.update_manifest_url('browser-v0.1.0', 'Crescent-Browser-v0.1.0-macos-arm64.dmg'),
                      size=3, sha256='a' * 64, minimum_system_version='15.4', rollout=1,
                      release_notes='https://github.com/Crescent-Browser/crescent-browser/releases/tag/browser-v0.1.0')
        signer_keys = {key_id: {'publicKey': self.ed.public_key(private), 'status': 'active'}}
        envelope = um.sign_envelope({'manifest': um.make_manifest(**fields), 'signatures': []}, key_id, private, signer_keys, self.ed)
        path = self.root / f'{key_id}.update.json'
        path.write_bytes(um.dumps(envelope))
        return path

    def floor(self, path, keys=None):
        return release_verify.previous_build(path, keys or self.keys, release_verify.previous_expectation('macos-arm64', 'browser-v0.1.0'))

    def test_a_manifest_signed_while_its_key_was_active_is_still_the_floor(self):
        old = self.manifest(self.old, 'crescent-old')
        self.assertEqual(self.floor(old), 7)
        self.assertEqual(self.floor(self.manifest(self.new, 'crescent-new', 9)), 9)

    def test_but_a_new_manifest_still_needs_an_active_key(self):
        old = self.manifest(self.old, 'crescent-old')
        with self.assertRaises(um.Rejected) as refused:
            um.verify(old.read_bytes(), self.keys, staging=True, now=None)
        self.assertEqual(refused.exception.reason, 'retired-key')
        um.verify(self.manifest(self.new, 'crescent-new').read_bytes(), self.keys, staging=True)

    def test_an_unpinned_key_or_a_published_test_key_never_counts_even_for_history(self):
        stranger = self.manifest(self.stranger, 'crescent-stranger')
        with self.assertRaisesRegex(ValueError, 'untrusted-key'):
            self.floor(stranger)
        published = base64.b64encode(sorted(excluded_keys.EXCLUDED_TEST_KEYS)[0]).decode()
        listed = um.load_keys(key_list(('crescent-old', published), ('crescent-new', FIXED_TEST_KEY)))
        with self.assertRaisesRegex(ValueError, 'published test key'):
            self.floor(self.manifest(self.old, 'crescent-old'), listed)

    def test_a_long_rotation_keeps_every_retired_key_and_every_release_readable(self):
        # Ten rotations: each time the next key becomes the current one and the previous current key is retired, never removed.
        privates = [um.private_key_pem_from_seed(os.urandom(32)) for _ in range(12)]  # ephemeral, in memory
        manifests = {}
        for number in range(10):
            manifests[number] = self.manifest(privates[number], f'crescent-{number}', 100 + number)
        entries = [(f'crescent-{number}', privates[number], 'retired') for number in range(10)]
        entries += [('crescent-10', privates[10], 'active'), ('crescent-11', privates[11], 'active')]
        keys = self.pin(*entries)
        self.assertEqual(len(keys), 12)  # more than the four the loader once allowed
        for number, path in manifests.items():
            with self.subTest(release=number):
                self.assertEqual(self.floor(path, keys), 100 + number)  # every earlier release still reads
        with self.assertRaises(um.Rejected):  # and a new manifest still needs an active key
            um.verify(manifests[3].read_bytes(), keys, staging=True)

    def test_what_the_key_list_may_hold(self):
        privates = [um.private_key_pem_from_seed(os.urandom(32)) for _ in range(36)]
        retired = [(f'crescent-r{n}', privates[n], 'retired') for n in range(32)]
        self.assertEqual(len(self.pin(*retired, ('crescent-a', privates[32], 'active'), ('crescent-b', privates[33], 'active'))), 34)
        for label, entries in {
                'a 33rd retired key': [*retired, ('crescent-x', privates[34], 'retired'), ('crescent-a', privates[32], 'active')],
                'three active keys': [('crescent-a', privates[32], 'active'), ('crescent-b', privates[33], 'active'),
                                      ('crescent-c', privates[34], 'active')],
                'no active key': retired[:3],
                'no key': []}.items():
            with self.subTest(label), self.assertRaises(ValueError):
                self.pin(*entries)

    def test_the_rollback_scan_reads_a_history_whose_newest_manifest_has_only_a_retired_signature(self):
        sys.path.insert(0, str(ROOT / 'tests'))
        import release_build_number_test as helper  # noqa: E402  (its fake GitHub)
        github = helper.FakeGitHub()
        github.add('browser-v0.1.0', self.manifest(self.old, 'crescent-old', 12).read_bytes())
        with mock.patch.object(previous_manifest, 'gh', github), mock.patch.object(subprocess, 'run', helper.only_openssl):
            tag, build, _ = previous_manifest.fetch('macos-arm64', self.keys, self.root)
        self.assertEqual((tag, build), ('browser-v0.1.0', 12))


if __name__ == '__main__':
    unittest.main()
