"""The blocking pack's signed description (docs/plans/blocking-pack.md): tools/release/blocking_pack_manifest.py, and the vectors the
browser's verifier (native/core/blocking_pack) passes. Keys are throwaway. `python3 -B tests/blocking_pack_manifest_test.py
--write-vectors` writes the vectors again, with new keys."""
import base64
import hashlib
import io
import json
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import blocking_pack_manifest as bpm  # noqa: E402
import update_manifest as um  # noqa: E402

VECTORS = ROOT / 'tests/fixtures/blocking-pack-manifest-vectors.json'
PACK = 'abcdefghijklmnopabcdefghijklmnop'
KEY, OTHER = 'test-only-pack-1', 'test-only-pack-2'
BASE = dict(pack_id=PACK, version='2026.1223.1', url='https://github.com/x/y/releases/download/v1/pack.crx', size=1000,
            sha256='ab' * 32, sequence=7, min_app_version='0.2.0', revoked=['2026.1220.1'])


def build_vectors(ed25519):
    pems = {KEY: ed25519.generate(), OTHER: ed25519.generate()}
    good = bpm.make_manifest(**BASE)

    def envelope(manifest=None, raw=None, key=KEY, named=None):
        return bpm.sign(raw if raw is not None else bpm.dumps(manifest or good), named or key, pems[key], ed25519)

    def case(name, result, value, device=None, **more):
        text = value if isinstance(value, str) else json.dumps(value)
        return {'name': name, 'result': result, 'envelope': text,
                'device': {'packId': PACK, 'appVersion': '0.2.0', 'lastSequence': 7, **(device or {})}, **more}

    changed = envelope()
    changed['payload'] = base64.b64encode(bpm.dumps({**good, 'sequence': 8})).decode()
    both = envelope()
    both['signatures'] = envelope(key=OTHER)['signatures'] + both['signatures']
    cases = [
        case('valid', 'accept', envelope(), version='2026.1223.1', sequence=7),
        case('valid-newer-sequence', 'accept', envelope(), {'lastSequence': 3}, version='2026.1223.1', sequence=7),
        case('valid-other-spelling', 'accept', envelope(raw=json.dumps(good, separators=(',', ':'), sort_keys=True).encode()),
             version='2026.1223.1', sequence=7),
        case('valid-second-signature-unknown', 'accept', both, version='2026.1223.1', sequence=7),
        case('sequence-lower', 'rollback', envelope(), {'lastSequence': 8}),
        case('app-too-old', 'needs-newer-app', envelope(), {'appVersion': '0.1.9'}),
        case('app-newer', 'accept', envelope(), {'appVersion': '0.10.0'}, version='2026.1223.1', sequence=7),
        case('app-version-of-a-development-build', 'accept', envelope(), {'appVersion': '160.0.8171.0'}, version='2026.1223.1', sequence=7),
        case('app-version-unreadable', 'needs-newer-app', envelope(), {'appVersion': ''}),
        case('another-pack', 'wrong-pack', envelope(), {'packId': 'p' * 32}),
        case('changed-after-signing', 'bad-signature', changed),
        case('signed-by-another-key-under-our-name', 'bad-signature', envelope(key=OTHER, named=KEY)),
        case('unknown-key', 'untrusted-key', envelope(key=OTHER)),
        case('no-signature', 'malformed', {**envelope(), 'signatures': []}),
        case('extra-member', 'malformed', {**envelope(), 'note': 1}),
        case('payload-not-base64', 'malformed', {**envelope(), 'payload': 'a b='}),
        case('not-json', 'malformed', 'nothing'),
        case('empty', 'malformed', ''),
        case('repeated-member', 'malformed', '{"payload":"","payload":"","signatures":[]}'),
        case('payload-not-json', 'invalid-field', envelope(raw=b'nothing')),
    ]
    for name, change in {
            'unknown-field': {'note': 1}, 'other-type': {'type': 'crescent-filter-lists'}, 'other-schema': {'schemaVersion': 2},
            'sequence-zero': {'sequence': 0}, 'sequence-fraction': {'sequence': 1.5}, 'pack-id-short': {'packId': 'abc'},
            'version-text': {'version': '1.0-beta'}, 'version-five-numbers': {'version': '1.2.3.4.5'}, 'url-http': {'url': 'http://github.com/x'},
            'size-zero': {'size': 0}, 'size-too-large': {'size': bpm.MAX_PACK + 1}, 'sha256-upper': {'sha256': 'AB' * 32},
            'app-version-short': {'minAppVersion': '0.2'}, 'revoked-text': {'revoked': '2026.1220.1'},
            'revoked-not-a-version': {'revoked': ['all']}}.items():
        cases.append(case(name, 'invalid-field', envelope({**good, **change})))
    missing = {k: v for k, v in good.items() if k != 'revoked'}
    cases.append(case('missing-field', 'invalid-field', envelope(missing)))
    public = base64.b64encode(ed25519.public_key(pems[KEY])).decode()
    return {'comment': 'Written by tests/blocking_pack_manifest_test.py --write-vectors. Throwaway keys, whose private halves were never written anywhere.',
            'keys': [{'keyId': KEY, 'publicKey': public}], 'cases': cases,
            'steps': [
                {'version': '2.0', 'revoked': [], 'installed': '', 'step': 'download'},
                {'version': '2.0', 'revoked': [], 'installed': '1.9.9.9', 'step': 'download'},
                {'version': '2.0', 'revoked': [], 'installed': '2', 'step': 'keep'},
                {'version': '2.0', 'revoked': [], 'installed': '2.1', 'step': 'keep'},
                {'version': '2.0', 'revoked': ['2.1'], 'installed': '2.1.0', 'step': 'drop'},
                {'version': '2.2', 'revoked': ['2.1'], 'installed': '2.1', 'step': 'download'},
                {'version': '2.0', 'revoked': ['1.0'], 'installed': '2.0', 'step': 'keep'},
                {'version': '2.0', 'revoked': ['2.1'], 'installed': '', 'step': 'download'},
                {'version': '2.0', 'revoked': ['2.0.0'], 'installed': '2.0', 'step': 'drop'},
                {'version': '2.0', 'revoked': ['2.0'], 'installed': '', 'step': 'keep'},
                {'version': '2.0', 'revoked': ['2.0'], 'installed': '1.0', 'step': 'keep'},
            ]}


def fake_crx(key=b'a public key', named=None, version='1.2.3'):
    def field(number, data):
        out = b''
        for value in (number << 3 | 2, len(data)):
            while value > 127:
                out += bytes([value & 127 | 128])
                value >>= 7
            out += bytes([value])
        return out + data
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, 'w') as z:
        z.writestr('manifest.json', json.dumps({'version': version}))
    header = field(2, field(1, key) + field(2, b's')) + field(10000, field(1, named or hashlib.sha256(key).digest()[:16]))
    return b'Cr24' + struct.pack('<II', 3, len(header)) + header + archive.getvalue()


@unittest.skipUnless(um.available_backends(), 'no Ed25519 backend')
class BlockingPackManifest(unittest.TestCase):
    def test_vectors_are_the_ones_this_file_writes(self):
        """Everything but the keys and what they sign."""
        def shape(vectors):
            return [(c['name'], c['result'], c['device']) for c in vectors['cases']], vectors['steps']
        self.assertEqual(shape(json.loads(VECTORS.read_text())), shape(build_vectors(um.backend())))

    def test_create_reads_the_id_and_the_version_from_the_pack(self):
        ed25519 = um.backend()
        pem = ed25519.generate()
        with tempfile.TemporaryDirectory() as tmp:
            crx, key, out = Path(tmp) / 'p.crx', Path(tmp) / 'k.pem', Path(tmp) / 'm.json'
            crx.write_bytes(fake_crx())
            key.write_text(pem)
            bpm.main(['create', '--crx', str(crx), '--url', 'https://github.com/x', '--sequence', '3', '--min-app-version', '0.2.0',
                      '--key-id', KEY, '--private-key', str(key), '--output', str(out)])
            envelope = json.loads(out.read_text())
            payload = base64.b64decode(envelope['payload'])
            manifest = json.loads(payload)
            self.assertEqual((manifest['packId'], manifest['version'], manifest['size']),
                             (bpm.extension_id(b'a public key'), '1.2.3', crx.stat().st_size))
            self.assertTrue(ed25519.verify(ed25519.public_key(pem), payload, base64.b64decode(envelope['signatures'][0]['signature'])))

    def test_a_pack_whose_key_does_not_give_its_id_is_refused(self):
        with self.assertRaises(ValueError):
            bpm.read_crx(fake_crx(named=b'0' * 16))
        with self.assertRaises(ValueError):
            bpm.read_crx(b'PK not a crx at all')

    def test_what_is_revoked_is_a_version(self):
        with self.assertRaises(ValueError):
            bpm.make_manifest(**{**BASE, 'revoked': ['all']})
        self.assertEqual(bpm.make_manifest(**{**BASE, 'revoked': [BASE['version']]})['revoked'], [BASE['version']])


if __name__ == '__main__':
    if '--write-vectors' in sys.argv:
        VECTORS.write_text(json.dumps(build_vectors(um.backend()), indent=1) + '\n')
    else:
        unittest.main()
