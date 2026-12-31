#!/usr/bin/env python3
"""tools/release/cosign.py: the owner's signature on a draft's update manifests."""
import base64
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import cosign  # noqa: E402
import update_manifest as um  # noqa: E402


class Cosign(unittest.TestCase):
    def setUp(self):
        self.ed = um.backend()
        self.build, self.owner = self.ed.generate(), self.ed.generate()
        public = lambda key: base64.b64encode(self.ed.public_key(key)).decode()
        self.keys = um.load_keys({'schemaVersion': 1, 'keys': [
            {'keyId': 'build', 'publicKey': public(self.build), 'status': 'active'},
            {'keyId': 'owner', 'publicKey': public(self.owner), 'status': 'required'}]})
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)
        self.dmg = self.dir / 'Crescent-Browser-v1.2.3-macos-arm64.dmg'
        self.dmg.write_bytes(b'installer')
        self.manifest = self.dir / (self.dmg.name + '.update.json')
        manifest = um.make_manifest(version='1.2.3', build=7, channel='stable', platform='macos', arch='arm64',
                                    url='https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v1.2.3/' + self.dmg.name,
                                    size=self.dmg.stat().st_size, sha256=um.file_sha256(self.dmg), minimum_system_version='15.4',
                                    release_notes='https://github.com/Crescent-Browser/crescent-browser/releases/tag/desktop-v1.2.3',
                                    rollout='1', issued_at=None, valid_days=30)
        text = um.dumps(um.sign_envelope({'manifest': manifest, 'signatures': []}, 'build', self.build, self.keys, self.ed))
        self.manifest.write_bytes(text if isinstance(text, bytes) else text.encode())
        self.write_sums()

    def write_sums(self):
        (self.dir / 'SHA256SUMS.txt').write_text(''.join(
            f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n' for p in (self.dmg, self.manifest)))

    def reason(self):
        try:
            um.verify(self.manifest.read_bytes(), self.keys, installed_build=6, file=self.dmg, ed25519=self.ed)
            return 'accept'
        except um.Rejected as error:
            return error.reason

    def refused(self, pattern, key_id='owner', private=None):
        before = {p.name: p.read_bytes() for p in self.dir.iterdir()}
        with self.assertRaisesRegex(ValueError, pattern):
            cosign.cosign(self.dir, key_id, private or self.owner, self.keys, self.ed)
        self.assertEqual({p.name: p.read_bytes() for p in self.dir.iterdir()}, before)  # nothing was written

    def test_a_browser_takes_the_update_only_after_the_owner_signed(self):
        self.assertEqual(self.reason(), 'untrusted-key')
        self.assertEqual(cosign.cosign(self.dir, 'owner', self.owner, self.keys, self.ed), [self.manifest.name, 'SHA256SUMS.txt'])
        self.assertEqual(self.reason(), 'accept')
        self.assertEqual([s['keyId'] for s in json.loads(self.manifest.read_bytes())['signatures']], ['build', 'owner'])
        sums = dict(reversed(line.split('  ')) for line in (self.dir / 'SHA256SUMS.txt').read_text().splitlines())
        self.assertEqual(sums, {p.name: um.file_sha256(p) for p in (self.dmg, self.manifest)})
        cosign.cosign(self.dir, 'owner', self.owner, self.keys, self.ed)  # again: the same files, still right
        self.assertEqual(self.reason(), 'accept')

    def test_the_installer_must_be_the_one_the_build_signed(self):
        self.dmg.write_bytes(b'something else')
        self.refused('not the file SHA256SUMS.txt names')
        self.write_sums()  # somebody who can change the draft can change the checksums too
        self.refused('size-mismatch|sha256-mismatch|size|SHA-256')

    def test_a_manifest_the_build_did_not_sign_is_refused(self):
        envelope = json.loads(self.manifest.read_bytes())
        envelope['manifest']['build'] = 8
        self.manifest.write_text(json.dumps(envelope))
        self.write_sums()
        self.refused('does not verify|bad-signature')

    def test_the_key_must_be_the_pinned_one(self):
        self.refused('not the pinned key', private=self.build)
        self.refused('not the pinned key', key_id='nobody')

    def test_the_whole_draft_must_be_there(self):
        self.dmg.unlink()
        self.refused('missing')
        self.manifest.unlink()
        self.refused('No \\*')


if __name__ == '__main__':
    unittest.main()
