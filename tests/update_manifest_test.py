"""Update manifest tests: canonical JSON, Ed25519 backends, every verification rule,
and the conformance vectors in tests/fixtures/update-manifest-vectors.json.

Keys are throwaway: fixed published seeds for the vectors, fresh ones per test
run elsewhere. Run `python3 -B tests/update_manifest_test.py --write-vectors` to
regenerate the vectors file (Ed25519 is deterministic, so it only changes when
the format does)."""
import base64
import copy
import hashlib
import importlib.util
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/release/update_manifest.py'
spec = importlib.util.spec_from_file_location('update_manifest', TOOL)
um = importlib.util.module_from_spec(spec)
spec.loader.exec_module(um)
VECTORS = ROOT / 'tests/fixtures/update-manifest-vectors.json'
BACKENDS = um.available_backends()
NEEDS_BACKEND = unittest.skipUnless(BACKENDS, 'no Ed25519 backend (OpenSSL with pkeyutl -rawin, or Node.js)')


def seed(n):
    return hashlib.sha256(f'crescent update manifest conformance key {n}; public test vector, never pinned'.encode()).digest()


def test_key(ed, n):
    private = um.private_key_pem_from_seed(seed(n))
    return private, base64.b64encode(ed.public_key(private)).decode()


PAYLOAD = b'Crescent conformance test payload\n'
NOW = '2026-12-01T12:00:00Z'


def base_manifest(**changes):
    manifest = {'schemaVersion': 1, 'product': 'Crescent Browser', 'version': '1.2.3', 'build': 42,
                'channel': 'stable', 'platform': 'macos', 'arch': 'arm64',
                'url': 'https://github.com/Crescent-Browser/crescent-browser/releases/download/v1.2.3/'
                       'Crescent-Browser-v1.2.3-macos-arm64.dmg',
                'size': len(PAYLOAD), 'sha256': hashlib.sha256(PAYLOAD).hexdigest(), 'minimumSystemVersion': '15.4',
                'releaseNotes': 'https://github.com/Crescent-Browser/crescent-browser/releases/tag/v1.2.3',
                'rollout': 0.25, 'issuedAt': '2026-12-01T00:00:00Z', 'expiresAt': '2026-12-31T00:00:00Z'}
    manifest.update(changes)
    return manifest


def signature(ed, private, manifest):
    return base64.b64encode(ed.sign(private, um.canonicalize(manifest))).decode()


def build_vectors(ed):
    """The conformance vectors (deterministic)."""
    k1, p1 = test_key(ed, 1)
    k2, p2 = test_key(ed, 2)
    k3, p3 = test_key(ed, 3)
    keys = {'schemaVersion': 1, 'keys': [{'keyId': 'conformance-test-1', 'publicKey': p1, 'status': 'active'},
                                         {'keyId': 'conformance-test-2', 'publicKey': p2, 'status': 'retired'}]}
    context = {'now': NOW, 'installedBuild': 41, 'allowDowngrade': False,
               'expect': {'product': 'Crescent Browser', 'channel': 'stable', 'platform': 'macos', 'arch': 'arm64'},
               'file': {'size': len(PAYLOAD), 'sha256': hashlib.sha256(PAYLOAD).hexdigest()}}
    cases = []

    def text(value):
        return um.canonicalize(value).decode()

    def add(name, envelope_text, result, why, **context_changes):
        case = {'name': name, 'why': why, 'envelope': envelope_text,
                'context': {**copy.deepcopy(context), **context_changes}, 'result': result}
        cases.append(case)
        return case

    def signed(manifest, *signers):
        return {'manifest': manifest, 'signatures': [{'keyId': key_id, 'signature': signature(ed, private, manifest)}
                                                     for key_id, private in signers]}

    good = base_manifest()
    valid = add('valid', text(signed(good, ('conformance-test-1', k1))), 'accept', 'a correct manifest')
    valid['canonicalManifest'] = um.canonicalize(good).decode()
    valid['signature'] = signature(ed, k1, good)
    pretty = json.dumps({'signatures': signed(good, ('conformance-test-1', k1))['signatures'],
                         'manifest': dict(reversed(list(good.items())))}, indent=2)
    pretty = pretty.replace('"rollout": 0.25', '"rollout": 2.5e-1').replace('"build": 42', '"build": 4.2e1')
    assert '2.5e-1' in pretty and '4.2e1' in pretty
    add('valid-reformatted', pretty, 'accept', 'whitespace, member order and number spelling do not matter: the '
        'signature covers the canonical bytes')
    add('valid-rotation', text(signed(good, ('conformance-test-1', k1), ('conformance-test-2', k2))), 'accept',
        'an active and a retired signature: the active one counts')
    add('valid-unpinned-extra', text(signed(good, ('conformance-test-1', k1), ('conformance-test-3', k3))), 'accept',
        'a signature by a key this client does not pin is ignored')
    add('retired-only', text(signed(good, ('conformance-test-2', k2))), 'retired-key',
        'only a retired key signed it')
    add('unpinned-only', text(signed(good, ('conformance-test-3', k3))), 'untrusted-key',
        'only a key the client does not pin signed it')
    # A browser that pins a required key: these cases bring their own key list.
    guarded = copy.deepcopy(keys)
    guarded['keys'].append({'keyId': 'conformance-test-3', 'publicKey': p3, 'status': 'required'})
    add('required-and-active', text(signed(good, ('conformance-test-1', k1), ('conformance-test-3', k3))), 'accept',
        'the required key signed too')['keys'] = guarded
    add('required-missing', text(signed(good, ('conformance-test-1', k1))), 'untrusted-key',
        'an active key signed it, but not the required one: what a taken-over build could make')['keys'] = guarded
    add('required-missing-beside-retired', text(signed(good, ('conformance-test-1', k1), ('conformance-test-2', k2))), 'untrusted-key',
        'a retired signature does not stand in for the required one')['keys'] = guarded
    add('required-alone', text(signed(good, ('conformance-test-3', k3))), 'accept',
        'a required key is an active one: it may sign alone')['keys'] = guarded
    add('required-forged', text(signed(good, ('conformance-test-1', k1), ('conformance-test-3', k1))), 'bad-signature',
        'another key signed under the required key\'s id')['keys'] = guarded
    tampered = signed(good, ('conformance-test-1', k1))
    tampered['manifest'] = {**good, 'build': 43}
    add('tampered', text(tampered), 'bad-signature', 'the build was changed after signing')
    wrong_key = signed(good, ('conformance-test-1', k3))
    add('wrong-key', text(wrong_key), 'bad-signature', 'signed by another key under a pinned key id')
    add('unknown-manifest-field', text(signed({**good, 'delta': 'x'}, ('conformance-test-1', k1))), 'unknown-field',
        'a signed manifest with a field the format does not define')
    add('unknown-envelope-field', text({**signed(good, ('conformance-test-1', k1)), 'comment': 'x'}), 'unknown-field',
        'an envelope member the format does not define')
    missing = {key: value for key, value in good.items() if key != 'releaseNotes'}
    add('missing-field', text(signed(missing, ('conformance-test-1', k1))), 'missing-field', 'releaseNotes is missing')
    add('expired', valid['envelope'], 'expired', 'now is at expiresAt', now='2026-12-31T00:00:00Z')
    add('not-yet-valid', valid['envelope'], 'not-yet-valid', 'issuedAt is more than 300 s after now',
        now='2026-11-30T23:54:59Z')
    add('clock-skew-allowed', valid['envelope'], 'accept', 'issuedAt is exactly 300 s after now',
        now='2026-11-30T23:55:00Z')
    add('rollback-same-build', valid['envelope'], 'rollback', 'build equals the installed build', installedBuild=42)
    add('rollback-older-build', valid['envelope'], 'rollback', 'build below the installed build', installedBuild=50)
    add('downgrade-allowed', valid['envelope'], 'accept', 'an explicit downgrade is allowed', installedBuild=50,
        allowDowngrade=True)
    add('size-mismatch', valid['envelope'], 'size-mismatch', 'the downloaded file has another size',
        file={'size': len(PAYLOAD) + 1, 'sha256': hashlib.sha256(PAYLOAD).hexdigest()})
    add('sha256-mismatch', valid['envelope'], 'sha256-mismatch', 'the downloaded file has another SHA-256',
        file={'size': len(PAYLOAD), 'sha256': hashlib.sha256(b'other').hexdigest()})
    add('wrong-target', valid['envelope'], 'wrong-target', 'the client is an Intel Mac',
        expect={**context['expect'], 'arch': 'x64'})
    one = signed(good, ('conformance-test-1', k1))
    duplicate = um.canonicalize(one).decode().replace('{"arch":"arm64",', '{"arch":"arm64","arch":"arm64",', 1)
    add('duplicate-member', duplicate, 'malformed', 'a member appears twice')
    noncanonical = copy.deepcopy(one)
    noncanonical['signatures'][0]['signature'] = noncanonical['signatures'][0]['signature'].rstrip('=')
    add('signature-not-canonical-base64', text(noncanonical), 'malformed', 'base64 without its padding')
    add('rollout-too-precise', text(signed(base_manifest(rollout=0.12345), ('conformance-test-1', k1))),
        'invalid-field', 'rollout has more than 4 decimals')
    add('string-with-escape', text(signed(base_manifest(version='1.2.3\n'), ('conformance-test-1', k1))),
        'invalid-field', 'strings are printable ASCII without quote or backslash')
    add('validity-too-long', text(signed(base_manifest(expiresAt='2027-03-02T00:00:01Z'), ('conformance-test-1', k1))),
        'invalid-field', 'more than 90 days between issuedAt and expiresAt')
    add('platform-not-a-string', text(signed(base_manifest(platform=[]), ('conformance-test-1', k1))),
        'invalid-field', 'a field of another type is a bad field, never a crash')
    add('integer-beyond-2-53', text(signed(good, ('conformance-test-1', k1))).replace('"build":42', '"build":9007199254740992'),
        'malformed', 'an integer past 2^53-1 cannot be canonicalized exactly, so the envelope is malformed')
    add('build-not-integer', text(signed(base_manifest(build=42.5), ('conformance-test-1', k1))), 'invalid-field',
        'build is not an integer')
    return {
        'comment': 'Conformance vectors for Crescent update manifests (docs/releases.md, "Update manifest format"). '
                   'THROWAWAY TEST KEYS: the seeds are published here and must never be pinned in a browser or in '
                   'release/update-signing-keys.json. A verifier must give `result` for each case: "accept" or the '
                   'rejection reason code. Context: verify at `now`, against `keys`, for a client at `installedBuild` '
                   'expecting `expect`, with the downloaded file `file`. Regenerate: python3 -B '
                   'tests/update_manifest_test.py --write-vectors.',
        'rfc8032Test2': um.RFC8032,
        'testSeeds': {'conformance-test-1': seed(1).hex(), 'conformance-test-2': seed(2).hex(),
                      'conformance-test-3': seed(3).hex()},
        'keys': keys,
        'payloadHex': PAYLOAD.hex(),
        'canonicalization': [
            {'input': '{"numbers":[333333333.33333329,1E30,4.50,2e-3,0.000000000000000000000000001],'
                      '"string":"\\u20ac$\\u000F\\u000aA\'\\u0042\\u0022\\u005c\\\\\\"\\/",'
                      '"literals":[null,true,false]}',
             'canonical': '{"literals":[null,true,false],"numbers":[333333333.3333333,1e+30,4.5,0.002,1e-27],'
                          '"string":"€$\\u000f\\nA\'B\\"\\\\\\\\\\"/"}'},
            {'input': '{"\\u20ac":"Euro Sign","\\r":"Carriage Return","\\ufb33":"Hebrew Letter Dalet With Dagesh",'
                      '"1":"One","\\ud83d\\ude00":"Emoji: Grinning Face","\\u0080":"Control","\\u00f6":'
                      '"Latin Small Letter O With Diaeresis"}',
             'canonical': '{"\\r":"Carriage Return","1":"One","\u0080":"Control","ö":'
                          '"Latin Small Letter O With Diaeresis","€":"Euro Sign","\U0001f600":'
                          '"Emoji: Grinning Face","דּ":"Hebrew Letter Dalet With Dagesh"}'},
            {'input': '[1e21,1e20,1e-6,1e-7,-0.0,0.1,100,1.0,0.25,9007199254740991]',
             'canonical': '[1e+21,100000000000000000000,0.000001,1e-7,0,0.1,100,1,0.25,9007199254740991]'},
        ],
        'cases': cases,
    }


def verify_case(case, keys, ed):
    c = case['context']
    try:
        result = um.verify(case['envelope'].encode(), um.load_keys(case.get('keys', keys)), now=c['now'],
                           installed_build=c['installedBuild'], allow_downgrade=c['allowDowngrade'], file=c['file'],
                           expect=c['expect'], ed25519=ed)
        return 'accept', result['keyId']
    except um.Rejected as error:
        return error.reason, None


class Canonical(unittest.TestCase):
    def test_rfc8785_and_number_vectors(self):
        for vector in json.loads(VECTORS.read_text())['canonicalization']:
            with self.subTest(vector['input'][:40]):
                self.assertEqual(um.canonicalize(um.parse_strict(vector['input'])).decode(), vector['canonical'])

    def test_numbers(self):
        for value, text in [(0.002, '0.002'), (1e-7, '1e-7'), (1e21, '1e+21'), (1e20, '100000000000000000000'),
                            (-0.0, '0'), (5e-324, '5e-324'), (1.7976931348623157e308, '1.7976931348623157e+308'),
                            (123.0, '123'), (-1.5e-9, '-1.5e-9'), (0.1, '0.1'), (1, '1')]:
            self.assertEqual(um._number(value), text)
        for bad in (float('nan'), float('inf'), 2 ** 53, True):
            with self.assertRaises(ValueError):
                um._number(bad)

    def test_strings_and_ordering(self):
        self.assertEqual(um.canonicalize({'b': 1, 'a': [True, None, ' \x1f"\\']}),
                         '{"a":[true,null," \\u001f\\"\\\\"],"b":1}'.encode())

    def test_strict_parse(self):
        for text in ('{"a":1,"a":2}', '{"a":NaN}', '{"a":Infinity}', '"\\ud800"', '[9007199254740992]'):
            with self.subTest(text), self.assertRaises(ValueError):
                um.parse_strict(text)
        with self.assertRaises(ValueError):
            um.parse_strict(b'\xef\xbb\xbf{}')
        with self.assertRaises(UnicodeDecodeError):
            um.parse_strict(b'"\xff"')


@NEEDS_BACKEND
class Backends(unittest.TestCase):
    def test_every_available_backend_passes_rfc8032(self):
        for name in BACKENDS:
            self.assertTrue(um.Ed25519(name).self_test(), name)

    def test_backends_agree(self):
        if len(BACKENDS) < 2:
            self.skipTest('only one backend here: ' + ', '.join(BACKENDS))
        a, b = um.Ed25519('openssl'), um.Ed25519('node')
        private = a.generate()
        self.assertEqual(a.public_key(private), b.public_key(private))
        message = b'cross-check'
        self.assertEqual(a.sign(private, message), b.sign(private, message))
        self.assertTrue(b.verify(a.public_key(private), message, a.sign(private, message)))
        self.assertFalse(a.verify(a.public_key(private), message + b'!', b.sign(private, message)))

    def test_a_named_backend_can_be_forced(self):
        for name in BACKENDS:
            self.assertEqual(um.backend(name).backend, name)
        with self.assertRaises(ValueError):
            um.Ed25519('libressl')


@NEEDS_BACKEND
class Vectors(unittest.TestCase):
    def test_the_committed_vectors_are_what_the_format_produces(self):
        self.assertEqual(json.loads(VECTORS.read_text()), json.loads(json.dumps(build_vectors(um.backend()))))

    def test_every_vector_gives_its_result_on_every_backend(self):
        data = json.loads(VECTORS.read_text())
        self.assertGreaterEqual(len(data['cases']), 25)
        for name in BACKENDS:
            ed = um.Ed25519(name)
            for case in data['cases']:
                with self.subTest(backend=name, case=case['name']):
                    self.assertEqual(verify_case(case, data['keys'], ed)[0], case['result'], case['why'])

    def test_the_valid_vector_spells_out_its_bytes(self):
        data = json.loads(VECTORS.read_text())
        valid = next(c for c in data['cases'] if c['name'] == 'valid')
        envelope = json.loads(valid['envelope'])
        self.assertEqual(um.canonicalize(envelope['manifest']).decode(), valid['canonicalManifest'])
        public = base64.b64decode(data['keys']['keys'][0]['publicKey'])
        self.assertTrue(um.backend().verify(public, valid['canonicalManifest'].encode(),
                                            base64.b64decode(valid['signature'])))
        self.assertEqual(bytes.fromhex(data['payloadHex']), PAYLOAD)


@NEEDS_BACKEND
class Rules(unittest.TestCase):
    def setUp(self):
        self.ed = um.backend()
        self.k1, p1 = test_key(self.ed, 1)
        self.k2, p2 = test_key(self.ed, 2)
        self.keys = um.load_keys({'schemaVersion': 1, 'keys': [
            {'keyId': 'a', 'publicKey': p1, 'status': 'active'}, {'keyId': 'b', 'publicKey': p2, 'status': 'active'}]})

    def envelope(self, manifest=None, key_id='a', private=None):
        env = um.sign_envelope({'manifest': manifest or base_manifest(), 'signatures': []}, key_id,
                               private or self.k1, self.keys, self.ed)
        return um.dumps(env)

    def reason(self, data, **kwargs):
        kwargs.setdefault('now', NOW)
        kwargs.setdefault('installed_build', 41)
        try:
            um.verify(data, self.keys, ed25519=self.ed, **kwargs)
            return 'accept'
        except um.Rejected as error:
            return error.reason

    def test_rotation_both_keys_then_retire_the_old_one(self):
        only_a = self.envelope()
        both = um.sign_envelope(json.loads(only_a), 'b', self.k2, self.keys, self.ed)
        self.assertEqual([s['keyId'] for s in both['signatures']], ['a', 'b'])
        self.assertEqual(self.reason(um.dumps(both)), 'accept')
        self.keys['a']['status'] = 'retired'
        self.assertEqual(self.reason(um.dumps(both)), 'accept')
        self.assertEqual(self.reason(only_a), 'retired-key')
        with self.assertRaisesRegex(ValueError, 'retired'):
            self.envelope()  # a retired key may not sign anew

    def test_a_required_key_must_sign_too(self):
        only_a = self.envelope()
        self.keys['b']['status'] = 'required'
        self.assertEqual(self.reason(only_a), 'untrusted-key')
        both = um.dumps(um.sign_envelope(json.loads(only_a), 'b', self.k2, self.keys, self.ed))
        self.assertEqual(self.reason(both), 'accept')
        # The build signs first and checks its own work; a release from before the key was pinned stays readable.
        um.verify(only_a, self.keys, now=NOW, staging=True, ed25519=self.ed)
        um.verify(only_a, self.keys, now=NOW, installed_build=41, ed25519=self.ed, allow_retired=True)
        self.assertEqual(um.missing_signers(self.keys, {'a'}), ['b'])
        self.assertEqual(um.missing_signers(self.keys, {'a', 'b'}), [])

    def test_a_required_key_may_be_retired_and_not_come_back(self):
        def listed(status):
            return um.load_keys({'schemaVersion': 1, 'keys': [
                {'keyId': 'a', 'publicKey': test_key(self.ed, 1)[1], 'status': 'active'},
                {'keyId': 'b', 'publicKey': test_key(self.ed, 2)[1], 'status': status}]})
        for before, after in (('active', 'required'), ('required', 'active'), ('required', 'retired')):
            um.check_key_change(listed(before), listed(after))
        with self.assertRaisesRegex(ValueError, 'stays retired'):
            um.check_key_change(listed('retired'), listed('required'))

    def test_signing_needs_the_pinned_key(self):
        with self.assertRaisesRegex(ValueError, 'not the pinned key'):
            self.envelope(key_id='a', private=self.k2)
        with self.assertRaisesRegex(ValueError, 'not the pinned key'):
            self.envelope(key_id='unknown')

    def test_installed_build_or_staging_is_required(self):
        with self.assertRaises(ValueError):
            um.verify(self.envelope(), self.keys, now=NOW, ed25519=self.ed)
        self.assertEqual(self.reason(self.envelope(), installed_build=None, staging=True), 'accept')

    def test_file_checks_use_the_real_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'f.dmg'
            path.write_bytes(PAYLOAD)
            self.assertEqual(self.reason(self.envelope(), file=path), 'accept')
            path.write_bytes(PAYLOAD[:-1] + b'?')
            self.assertEqual(self.reason(self.envelope(), file=path), 'sha256-mismatch')
            path.write_bytes(PAYLOAD + b'x')
            self.assertEqual(self.reason(self.envelope(), file=path), 'size-mismatch')

    def test_field_rules(self):
        bad = {'schemaVersion': 2, 'product': 'Other', 'version': '1.2', 'build': 0, 'channel': 'nightly',
               'platform': 'ios', 'url': 'http://example.com/x', 'size': 0, 'sha256': 'A' * 64,
               'minimumSystemVersion': '15.4.1.2', 'releaseNotes': 'https://user:pw@example.com/',
               'rollout': 1.5, 'issuedAt': '2026-12-01 00:00:00', 'arch': 'universal-ish'}
        for field, value in bad.items():
            with self.subTest(field):
                with self.assertRaises(um.Rejected) as caught:
                    um.check_manifest(base_manifest(**{field: value}))
                self.assertEqual(caught.exception.reason, 'invalid-field')
        for good in (0, 1, 0.5, 0.0001, 1.0):
            um.check_manifest(base_manifest(rollout=good))
        with self.assertRaises(um.Rejected):
            um.check_manifest(base_manifest(url='https://Example.com/x'))
        with self.assertRaises(um.Rejected):
            um.check_manifest(base_manifest(url='https://example.com/x#frag'))
        with self.assertRaises(um.Rejected):
            um.check_manifest(base_manifest(platform='windows', arch='universal'))

    def test_envelope_limits(self):
        env = json.loads(self.envelope())
        self.assertEqual(self.reason(json.dumps({**env, 'signatures': []}).encode()), 'malformed')
        self.assertEqual(self.reason(json.dumps({**env, 'signatures': env['signatures'] * 2}).encode()), 'malformed')
        extra = copy.deepcopy(env)
        extra['signatures'][0]['algorithm'] = 'ed25519'
        self.assertEqual(self.reason(json.dumps(extra).encode()), 'unknown-field')
        self.assertEqual(self.reason(b'[' * 70000), 'malformed')
        self.assertEqual(self.reason(b'not json'), 'malformed')

    def test_key_list_rules(self):
        _, p1 = test_key(self.ed, 1)
        for keys in ({'schemaVersion': 1, 'keys': []},
                     {'schemaVersion': 1, 'keys': [{'keyId': 'a', 'publicKey': p1, 'status': 'retired'}]},
                     {'schemaVersion': 1, 'keys': [{'keyId': 'a', 'publicKey': p1, 'status': 'active'},
                                                   {'keyId': 'b', 'publicKey': p1, 'status': 'active'}]},
                     {'schemaVersion': 1, 'keys': [{'keyId': 'a', 'publicKey': p1[:-2], 'status': 'active'}]},
                     {'schemaVersion': 1, 'keys': [{'keyId': 'A', 'publicKey': p1, 'status': 'active'}]},
                     {'schemaVersion': 1, 'keys': [{'keyId': 'a', 'publicKey': p1, 'status': 'active', 'x': 1}]}):
            with self.subTest(keys), self.assertRaises(ValueError):
                um.load_keys(keys)


@NEEDS_BACKEND
class KeyHandling(unittest.TestCase):
    def test_signing_writes_no_copy_of_the_private_key(self):
        """The OpenSSL backend used to write the key to a file in a temporary folder (which a killed process leaves)."""
        if 'openssl' not in BACKENDS:
            self.skipTest('OpenSSL backend not available')
        ed = um.backend('openssl')
        private = um.private_key_pem_from_seed(seed(7))
        body = ''.join(line for line in private.splitlines() if 'PRIVATE KEY' not in line)
        seen = []
        real = tempfile.TemporaryDirectory

        class Watching(real):
            def __exit__(self, *exc):
                for path in Path(self.name).rglob('*'):
                    if path.is_file():
                        seen.append(path.read_bytes())
                return super().__exit__(*exc)
        original = um.tempfile.TemporaryDirectory
        um.tempfile.TemporaryDirectory = Watching
        try:
            signature = ed.sign(private, b'payload')
        finally:
            um.tempfile.TemporaryDirectory = original
        self.assertEqual(len(signature), 64)
        self.assertTrue(seen, 'the test saw no temporary files (it would pass for nothing)')
        for content in seen:
            self.assertNotIn(body.encode(), content.replace(b'\n', b''))
            self.assertNotIn(b'PRIVATE KEY', content)

    def test_a_field_of_another_type_is_rejected_not_a_crash(self):
        for field, value in (('platform', []), ('platform', {}), ('arch', [1]), ('arch', {}), ('channel', {}),
                             ('channel', [])):
            with self.subTest(field=field, value=value):
                with self.assertRaises(um.Rejected) as caught:
                    um.check_manifest(base_manifest(**{field: value}))
                self.assertEqual(caught.exception.args[0].split(':')[0], 'invalid-field')


@NEEDS_BACKEND
class CommandLine(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def cli(self, *args):
        return subprocess.run([sys.executable, '-B', str(TOOL), *map(str, args)], capture_output=True, text=True)

    def test_keygen_create_sign_verify_canonicalize(self):
        made = []
        for key_id in ('k1', 'k2'):
            result = self.cli('keygen', '--output', self.root / f'{key_id}.pem', '--key-id', key_id)
            self.assertEqual(result.returncode, 0, result.stderr)
            made.append(json.loads(result.stdout))
            self.assertEqual(stat.S_IMODE((self.root / f'{key_id}.pem').stat().st_mode), 0o600)
            self.assertNotIn('PRIVATE', result.stdout + result.stderr)
        keys = self.root / 'keys.json'
        keys.write_text(json.dumps({'schemaVersion': 1, 'keys': made}))
        dmg = self.root / 'Crescent-1.2.3-arm64.dmg'
        dmg.write_bytes(PAYLOAD)
        out = self.root / 'm.update.json'
        result = self.cli('create', '--dmg', dmg, '--version', '1.2.3', '--build', 42, '--channel', 'stable',
                          '--platform', 'macos', '--arch', 'arm64', '--url', 'https://example.com/d/x.dmg',
                          '--minimum-system-version', '15.4', '--release-notes', 'https://example.com/notes',
                          '--rollout', '0.5', '--key-id', 'k1', '--private-key', self.root / 'k1.pem', '--keys', keys,
                          '--output', out)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.cli('sign', out, '--key-id', 'k2', '--private-key', self.root / 'k2.pem',
                                  '--keys', keys).returncode, 0)
        self.assertEqual(len(json.loads(out.read_text())['signatures']), 2)
        result = self.cli('verify', out, '--keys', keys, '--installed-build', 41, '--file', dmg,
                          '--expect-platform', 'macos', '--expect-arch', 'arm64')
        self.assertEqual((result.returncode, json.loads(result.stdout)['result']), (0, 'accept'), result.stdout)
        result = self.cli('verify', out, '--keys', keys, '--installed-build', 42)
        self.assertEqual((result.returncode, json.loads(result.stdout)['reason']), (2, 'rollback'))
        self.assertEqual(self.cli('verify', out, '--keys', keys, '--installed-build', 42, '--allow-downgrade')
                         .returncode, 0)
        self.assertNotEqual(self.cli('verify', out, '--keys', keys).returncode, 0)  # needs a build or --staging
        result = self.cli('verify', out, '--keys', keys, '--staging', '--now', '2030-01-01T00:00:00Z')
        self.assertEqual(json.loads(result.stdout)['reason'], 'expired')
        self.assertEqual(self.cli('canonicalize', out).stdout.encode() + b'\n', out.read_bytes())

    def test_keygen_refuses_the_repository(self):
        target = ROOT / 'build' / 'should-not-exist.pem'
        result = self.cli('keygen', '--output', target)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(target.exists())

    def test_backend_command(self):
        result = self.cli('backend')
        self.assertEqual(result.returncode, 0)
        self.assertIn(result.stdout.strip(), BACKENDS)


class DefaultValidityTest(unittest.TestCase):
    def test_a_manifest_is_valid_for_the_most_the_format_allows(self):
        self.assertEqual(um.DEFAULT_VALIDITY_DAYS * 86400, um.MAX_VALIDITY)
        manifest = um.make_manifest(
            version='0.1.2', build=3, channel='stable', platform='macos', arch='arm64',
            url='https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.2/a.dmg', size=10,
            sha256='0' * 64, minimum_system_version='15.4', release_notes='https://example.com/n', rollout=1,
            issued_at='2026-12-16T00:00:00Z')
        self.assertEqual(manifest['expiresAt'], '2027-03-16T00:00:00Z')

    def test_an_ip_address_is_no_host(self):
        for url in ('https://1.2.3.4/a.dmg', 'https://127.0.0.1:8443/a.dmg', 'https://example.123/a.dmg'):
            with self.assertRaises(um.Rejected, msg=url):
                um.make_manifest(version='0.1.2', build=3, channel='stable', platform='macos', arch='arm64', url=url, size=10,
                                 sha256='0' * 64, minimum_system_version='15.4', release_notes='https://example.com/n', rollout=1,
                                 issued_at='2026-12-16T00:00:00Z')
        um.make_manifest(version='0.1.2', build=3, channel='stable', platform='macos', arch='arm64', url='https://123.example.com/a.dmg', size=10,
                         sha256='0' * 64, minimum_system_version='15.4', release_notes='https://example.com/n', rollout=1,
                         issued_at='2026-12-16T00:00:00Z')



if __name__ == '__main__':
    if '--write-vectors' in sys.argv:
        VECTORS.write_text(json.dumps(build_vectors(um.backend()), indent=1, ensure_ascii=False) + '\n')
        print(f'wrote {VECTORS}')
    else:
        unittest.main()
