#!/usr/bin/env python3
"""Create and verify Crescent's signed update manifests (format: docs/releases.md).

A manifest says which installer is the update for one product/channel/platform/
arch, where it is, its size and SHA-256, and how long the statement holds. It is
signed with Ed25519 over the RFC 8785 (JCS) canonical JSON bytes of the
`manifest` object. Verification fails closed: unknown or missing fields, a bad
or untrusted signature, a retired key, an expired or not-yet-valid manifest, a
rollback (build not above the installed one, unless explicitly allowed), and a
downloaded file whose size or SHA-256 differs are all refused, each with a
stable reason code the browser's C++ verifier reproduces
(tests/fixtures/update-manifest-vectors.json).

The Python standard library has no Ed25519, so signing and verification go
through `openssl pkeyutl -rawin` when the installed OpenSSL supports it, else
Node's built-in crypto (`node -e`, keys and data on stdin). The backend is
checked against an RFC 8032 test vector before use. Choose one with
CRESCENT_ED25519_BACKEND=openssl|node.

The private key never belongs in the repository. The protected release builder
passes its path with --private-key; tests generate throwaway keys.

  update_manifest.py create  --dmg FILE --version V --build N --channel C --platform P --arch A --url URL
                             --minimum-system-version V --release-notes URL --rollout F
                             --key-id ID --private-key PEM --keys KEYS.json --output FILE
  update_manifest.py sign    ENVELOPE --key-id ID --private-key PEM --keys KEYS.json   (add a rotation signature)
  update_manifest.py verify  ENVELOPE --keys KEYS.json (--installed-build N | --staging) [--allow-downgrade]
                             [--file DMG] [--now 2026-12-01T00:00:00Z] [--expect-platform ...]
  update_manifest.py canonicalize FILE      print the canonical bytes of a JSON file
  update_manifest.py backend                say which Ed25519 backend works here
  update_manifest.py keygen  --output PEM   a new private key (0600, refused inside the repository)
"""
import argparse
import base64
import binascii
import calendar
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import excluded_keys  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PRODUCT = 'Crescent Browser'
SCHEMA_VERSION = 1
FIELDS = ('schemaVersion', 'product', 'version', 'build', 'channel', 'platform', 'arch', 'url', 'size', 'sha256',
          'minimumSystemVersion', 'releaseNotes', 'rollout', 'issuedAt', 'expiresAt')
CHANNELS = ('stable', 'beta', 'dev')
PLATFORMS = {'macos': ('arm64', 'x64', 'universal'), 'windows': ('x64', 'arm64'), 'linux': ('x64', 'arm64')}
MAX_SAFE = 2 ** 53 - 1
MAX_SIZE = 2 ** 31 - 1
MAX_ENVELOPE = 64 * 1024
MAX_SIGNATURES = 4
# A key list keeps every key that ever signed a release: retired keys stay pinned (marked retired) so that the history of releases
# stays readable and a rotation never makes an older manifest unverifiable. Only the keys that may still sign are few.
# A key that may sign is "active", or "required": then a browser that pins it trusts no update without its signature, whoever
# else signed. That is for a key kept away from where releases are built (docs/signing.md), so that taking over the build is not
# enough to update anybody.
SIGNING_STATUSES = ('active', 'required')
MAX_ACTIVE_KEYS = 2
MAX_RETIRED_KEYS = 32
MAX_KEYS = MAX_ACTIVE_KEYS + MAX_RETIRED_KEYS
MAX_VALIDITY = 90 * 86400
CLOCK_SKEW = 300
DEFAULT_VALIDITY_DAYS = 90  # the most the format allows (MAX_VALIDITY)
URL = re.compile(r"https://[a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+(:[1-9][0-9]{0,4})?"
                 r"/[A-Za-z0-9\-._~/?=&+%:@!$'()*,;]*")
KEY_ID = re.compile(r'[a-z0-9][a-z0-9._-]{0,63}')
TIME = re.compile(r'(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})Z')
# PKCS#8 / SubjectPublicKeyInfo DER prefixes for Ed25519 (RFC 8410).
PKCS8_PREFIX = bytes.fromhex('302e020100300506032b657004220420')
SPKI_PREFIX = bytes.fromhex('302a300506032b6570032100')
# RFC 8032 section 7.1, TEST 2: checks a backend before it is trusted.
RFC8032 = {'secretKey': '4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb',
           'publicKey': '3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c',
           'message': '72',
           'signature': '92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da'
                        '085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00'}


class Rejected(Exception):
    """A manifest refused for `reason` (a stable code, see docs/releases.md)."""

    def __init__(self, reason, detail=''):
        super().__init__(f'{reason}: {detail}' if detail else reason)
        self.reason = reason
        self.detail = detail


# --- RFC 8785 canonical JSON ---------------------------------------------------------------------

def _number(value):
    """ECMAScript Number::toString of a finite double (RFC 8785 section 3.2.2.3)."""
    if isinstance(value, bool):
        raise ValueError('not a number')
    if isinstance(value, int):
        if abs(value) > MAX_SAFE:
            raise ValueError(f'integer beyond 2^53-1 cannot be canonicalized exactly: {value}')
        value = float(value)
    if not math.isfinite(value):
        raise ValueError('NaN and infinities are not JSON')
    if value == 0:
        return '0'
    sign = '-' if value < 0 else ''
    text = repr(abs(value))  # shortest round-trip digits, e.g. '1e-07', '123.0', '0.002'
    mantissa, _, exponent = text.partition('e')
    whole, _, fraction = mantissa.partition('.')
    every = whole + fraction
    leading = len(every) - len(every.lstrip('0'))
    digits = every.strip('0')
    # value = 0.<digits> x 10^n
    n = len(whole) + int(exponent or 0) - leading
    k = len(digits)
    if k <= n <= 21:
        out = digits + '0' * (n - k)
    elif 0 < n <= 21:
        out = digits[:n] + '.' + digits[n:]
    elif -6 < n <= 0:
        out = '0.' + '0' * (-n) + digits
    else:
        e = n - 1
        out = digits[0] + ('.' + digits[1:] if k > 1 else '') + 'e' + ('+' if e >= 0 else '-') + str(abs(e))
    return sign + out


_ESCAPES = {'"': '\\"', '\\': '\\\\', '\b': '\\b', '\f': '\\f', '\n': '\\n', '\r': '\\r', '\t': '\\t'}


def _string(value):
    out = ['"']
    for ch in value:
        if ch in _ESCAPES:
            out.append(_ESCAPES[ch])
        elif ord(ch) < 0x20:
            out.append('\\u%04x' % ord(ch))
        elif 0xD800 <= ord(ch) <= 0xDFFF:
            raise ValueError('lone surrogate in string')
        else:
            out.append(ch)
    out.append('"')
    return ''.join(out)


def _serialize(value):
    if value is None:
        return 'null'
    if value is True:
        return 'true'
    if value is False:
        return 'false'
    if isinstance(value, (int, float)):
        return _number(value)
    if isinstance(value, str):
        return _string(value)
    if isinstance(value, list):
        return '[' + ','.join(_serialize(item) for item in value) + ']'
    if isinstance(value, dict):
        if not all(isinstance(key, str) for key in value):
            raise ValueError('object keys must be strings')
        keys = sorted(value, key=lambda key: key.encode('utf-16-be', 'surrogatepass'))
        return '{' + ','.join(_string(key) + ':' + _serialize(value[key]) for key in keys) + '}'
    raise ValueError(f'not a JSON value: {type(value).__name__}')


def canonicalize(value):
    """RFC 8785 canonical UTF-8 bytes of a JSON value."""
    return _serialize(value).encode('utf-8')


def _no_duplicates(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate key {key!r}')
        result[key] = value
    return result


def _no_constant(name):
    raise ValueError(f'{name} is not JSON')


def parse_strict(data):
    """JSON text (bytes or str) as a value; duplicate keys, NaN/Infinity, invalid
    UTF-8 and lone surrogates are errors."""
    if isinstance(data, bytes):
        if data.startswith(b'\xef\xbb\xbf'):
            raise ValueError('byte order mark')
        data = data.decode('utf-8')
    value = json.loads(data, object_pairs_hook=_no_duplicates, parse_constant=_no_constant)
    canonicalize(value)  # surfaces lone surrogates and out-of-range integers
    return value


# --- Ed25519 backends ----------------------------------------------------------------------------

NODE_SCRIPT = r"""
const crypto = require('crypto');
let input = '';
process.stdin.on('data', d => input += d);
process.stdin.on('end', () => {
  const q = JSON.parse(input);
  const spki = Buffer.from(q.spkiPrefix, 'hex');
  const out = {};
  if (q.op === 'sign') {
    const key = crypto.createPrivateKey(q.privateKey);
    out.signature = crypto.sign(null, Buffer.from(q.data, 'base64'), key).toString('base64');
  } else if (q.op === 'public') {
    const der = crypto.createPublicKey(crypto.createPrivateKey(q.privateKey)).export({type: 'spki', format: 'der'});
    out.publicKey = der.subarray(der.length - 32).toString('base64');
  } else if (q.op === 'verify') {
    const key = crypto.createPublicKey({key: Buffer.concat([spki, Buffer.from(q.publicKey, 'base64')]),
                                        format: 'der', type: 'spki'});
    out.ok = crypto.verify(null, Buffer.from(q.data, 'base64'), key, Buffer.from(q.signature, 'base64'));
  } else if (q.op === 'keygen') {
    const pair = crypto.generateKeyPairSync('ed25519');
    out.privateKey = pair.privateKey.export({type: 'pkcs8', format: 'pem'});
  }
  process.stdout.write(JSON.stringify(out));
});
"""


def pem(der, label):
    body = base64.b64encode(der).decode()
    return (f'-----BEGIN {label}-----\n' + '\n'.join(body[i:i + 64] for i in range(0, len(body), 64))
            + f'\n-----END {label}-----\n')


def private_key_pem_from_seed(seed):
    """PKCS#8 PEM of an Ed25519 key from its 32-byte seed (tests and vectors only)."""
    if len(seed) != 32:
        raise ValueError('An Ed25519 seed is 32 bytes.')
    return pem(PKCS8_PREFIX + seed, 'PRIVATE KEY')


class Ed25519:
    """Sign/verify through one external backend ('openssl' or 'node')."""

    def __init__(self, backend):
        if backend not in ('openssl', 'node'):
            raise ValueError(f'Unknown Ed25519 backend {backend!r}')
        self.backend = backend

    def _node(self, request):
        request = {**request, 'spkiPrefix': SPKI_PREFIX.hex()}
        result = subprocess.run(['node', '-e', NODE_SCRIPT], input=json.dumps(request), capture_output=True,
                                text=True, timeout=60)
        if result.returncode:
            lines = result.stderr.strip().splitlines()
            raise RuntimeError('node crypto failed' + (': ' + lines[-1] if lines else ''))
        return json.loads(result.stdout)

    def _openssl(self, *args, input=None):
        return subprocess.run(['openssl', *args], input=input, capture_output=True, timeout=60)

    def public_key(self, private_pem):
        """Raw 32-byte public key of a PKCS#8 PEM private key (text)."""
        if self.backend == 'node':
            return base64.b64decode(self._node({'op': 'public', 'privateKey': private_pem})['publicKey'])
        result = self._openssl('pkey', '-pubout', '-outform', 'DER', input=private_pem.encode())
        if result.returncode or not result.stdout.startswith(SPKI_PREFIX) or len(result.stdout) != 44:
            raise RuntimeError('openssl could not read the Ed25519 private key')
        return result.stdout[-32:]

    def sign(self, private_pem, data):
        if self.backend == 'node':
            return base64.b64decode(self._node({'op': 'sign', 'privateKey': private_pem,
                                                'data': base64.b64encode(data).decode()})['signature'])
        with tempfile.TemporaryDirectory(prefix='crescent-ed25519-') as tmp:
            message, out = Path(tmp) / 'data', Path(tmp) / 'sig'
            message.write_bytes(data)
            # The private key goes in on standard input: no copy of it is written anywhere (a file in the
            # temporary folder would outlive a killed process).
            result = self._openssl('pkeyutl', '-sign', '-inkey', '/dev/stdin', '-rawin', '-in', str(message),
                                   '-out', str(out), input=private_pem.encode())
            if result.returncode or not out.is_file():
                raise RuntimeError('openssl could not sign: ' + result.stderr.decode(errors='replace').strip()[-200:])
            return out.read_bytes()

    def verify(self, public_raw, data, signature):
        if len(public_raw) != 32 or len(signature) != 64:
            return False
        if self.backend == 'node':
            return self._node({'op': 'verify', 'publicKey': base64.b64encode(public_raw).decode(),
                               'data': base64.b64encode(data).decode(),
                               'signature': base64.b64encode(signature).decode()})['ok'] is True
        with tempfile.TemporaryDirectory(prefix='crescent-ed25519-') as tmp:
            key, message, sig = Path(tmp) / 'key.pem', Path(tmp) / 'data', Path(tmp) / 'sig'
            key.write_text(pem(SPKI_PREFIX + public_raw, 'PUBLIC KEY'))
            message.write_bytes(data)
            sig.write_bytes(signature)
            result = self._openssl('pkeyutl', '-verify', '-pubin', '-inkey', str(key), '-rawin', '-in', str(message),
                                   '-sigfile', str(sig))
            text = (result.stdout + result.stderr).decode(errors='replace')
            if result.returncode == 0 and 'Signature Verified Successfully' in text:
                return True
            if 'Signature Verification Failure' in text:
                return False
            raise RuntimeError('openssl could not verify: ' + text.strip()[-200:])

    def generate(self):
        """A new PKCS#8 PEM private key (text)."""
        if self.backend == 'node':
            return self._node({'op': 'keygen'})['privateKey']
        result = self._openssl('genpkey', '-algorithm', 'ed25519')
        if result.returncode:
            raise RuntimeError('openssl could not generate an Ed25519 key')
        return result.stdout.decode()

    def self_test(self):
        """True when the backend reproduces and checks RFC 8032 TEST 2."""
        try:
            seed, public = bytes.fromhex(RFC8032['secretKey']), bytes.fromhex(RFC8032['publicKey'])
            message, signature = bytes.fromhex(RFC8032['message']), bytes.fromhex(RFC8032['signature'])
            private = private_key_pem_from_seed(seed)
            if self.public_key(private) != public or self.sign(private, message) != signature:
                return False
            forged = bytes([signature[0] ^ 1]) + signature[1:]
            return self.verify(public, message, signature) and not self.verify(public, message, forged)
        except (OSError, RuntimeError, ValueError, KeyError, subprocess.SubprocessError):
            return False


def available_backends():
    found = []
    if shutil.which('openssl'):
        found.append('openssl')
    if shutil.which('node'):
        found.append('node')
    return [name for name in found if Ed25519(name).self_test()]


_BACKEND = {}


def backend(name=None):
    """The Ed25519 backend to use: `name`, CRESCENT_ED25519_BACKEND, or the first of
    openssl/node that passes the RFC 8032 self-test."""
    name = name or os.environ.get('CRESCENT_ED25519_BACKEND') or None
    key = name or 'auto'
    if key not in _BACKEND:
        candidates = [name] if name else ['openssl', 'node']
        for candidate in candidates:
            if shutil.which(candidate) and Ed25519(candidate).self_test():
                _BACKEND[key] = Ed25519(candidate)
                break
        else:
            raise RuntimeError('No working Ed25519 backend: need OpenSSL with `pkeyutl -rawin` Ed25519 or Node.js'
                               + (f' (asked for {name})' if name else ''))
    return _BACKEND[key]


# --- keys ----------------------------------------------------------------------------------------

def b64decode_exact(text, length, what):
    if not isinstance(text, str):
        raise ValueError(f'{what} must be a base64 string')
    try:
        raw = base64.b64decode(text, validate=True)
    except (binascii.Error, ValueError):
        raise ValueError(f'{what} is not base64')
    if len(raw) != length or base64.b64encode(raw).decode() != text:
        raise ValueError(f'{what} must be the canonical base64 of {length} bytes')
    return raw


def load_keys(data):
    """Pinned keys: {keyId: {'publicKey': raw, 'status': 'active'|'required'|'retired'}}."""
    if isinstance(data, (str, Path)):
        data = Path(data).read_bytes()
    if isinstance(data, bytes):
        data = parse_strict(data)
    if not isinstance(data, dict) or set(data) != {'schemaVersion', 'keys'} or data['schemaVersion'] != 1:
        raise ValueError('The key list must be {"schemaVersion": 1, "keys": [...]}')
    keys = data['keys']
    if not isinstance(keys, list) or not 1 <= len(keys) <= MAX_KEYS:
        raise ValueError(f'The key list holds 1 to {MAX_KEYS} keys ({MAX_ACTIVE_KEYS} active, {MAX_RETIRED_KEYS} retired at most)')
    pinned, seen = {}, set()
    for entry in keys:
        if not isinstance(entry, dict) or set(entry) != {'keyId', 'publicKey', 'status'}:
            raise ValueError('Each key is exactly {keyId, publicKey, status}')
        if not isinstance(entry['keyId'], str) or not KEY_ID.fullmatch(entry['keyId']) or entry['keyId'] in pinned:
            raise ValueError(f'Bad or repeated keyId {entry["keyId"]!r}')
        if entry['status'] not in (*SIGNING_STATUSES, 'retired'):
            raise ValueError('A key status is active, required or retired')
        raw = b64decode_exact(entry['publicKey'], 32, 'publicKey')
        if raw in seen:
            raise ValueError('The same public key is pinned twice')
        seen.add(raw)
        pinned[entry['keyId']] = {'publicKey': raw, 'status': entry['status']}
    active = sum(k['status'] in SIGNING_STATUSES for k in pinned.values())
    if not 1 <= active <= MAX_ACTIVE_KEYS:
        raise ValueError(f'The key list needs 1 to {MAX_ACTIVE_KEYS} active keys (it has {active}): the current key and the next one')
    if len(pinned) - active > MAX_RETIRED_KEYS:
        raise ValueError(f'The key list holds at most {MAX_RETIRED_KEYS} retired keys (it has {len(pinned) - active}): retired keys '
                         'are kept, never removed, so that every release stays verifiable')
    return pinned


def check_key_change(previous, current):
    """The change from one version of a key list to the next (both load_keys' answer). A key list only grows: a key is never
    removed (a retired key stays so that every release signed while it was active stays readable), never given other key
    material under its id, and a retired key is retired for good, so it is never marked active again (a compromised or rotated-out
    key would sign for every Mac again). Adding keys, retiring them, and active <-> required are the only changes. Returns `current`."""
    for key_id, old in previous.items():
        new = current.get(key_id)
        if new is None:
            raise ValueError(f'The key {key_id!r} was removed from the key list: a key is retired (status "retired"), never removed.')
        if new['publicKey'] != old['publicKey']:
            raise ValueError(f'The key {key_id!r} now holds other key material: a key id is never given another key.')
        if old['status'] == 'retired' and new['status'] != 'retired':
            raise ValueError(f'The key {key_id!r} was retired and is marked {new["status"]} again: a retired key stays retired '
                             '(pin a new key instead).')
    return current


def refuse_published_keys(keys, allow_test_keys=False):
    """`keys` (load_keys' answer) unless one of them is a key whose private half is published (excluded_keys.py): the
    standalone tool signs and verifies for real releases, so such a key is refused unless asked for with
    --allow-test-keys (conformance experiments)."""
    if not allow_test_keys:
        for key_id, entry in keys.items():
            if entry['publicKey'] in excluded_keys.EXCLUDED_TEST_KEYS:
                raise ValueError(f'The key {key_id!r} is a published test key (its private half is in the conformance '
                                 'vectors): pass --allow-test-keys only for a conformance experiment.')
    return keys


# --- manifest ------------------------------------------------------------------------------------

def format_time(seconds):
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(int(seconds)))


def parse_time(text):
    match = TIME.fullmatch(text) if isinstance(text, str) else None
    if not match:
        raise ValueError(f'not a UTC time YYYY-MM-DDTHH:MM:SSZ: {text!r}')
    year, month, day, hour, minute, second = map(int, match.groups())
    if not (1 <= month <= 12 and 1 <= day <= calendar.monthrange(year, month)[1] and hour < 24 and minute < 60
            and second < 60 and year >= 2020):
        raise ValueError(f'not a valid time: {text!r}')
    return calendar.timegm((year, month, day, hour, minute, second))


INTEGER_FIELDS = ('schemaVersion', 'build', 'size')


def _integer(value):
    """A JSON number with an integral value (42, 42.0 and 4.2e1 are the same number)."""
    return (isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)
            and float(value).is_integer())


def check_manifest(manifest):
    """Raises Rejected (unknown-field, missing-field, invalid-field) unless the
    manifest object follows the format exactly."""
    if not isinstance(manifest, dict):
        raise Rejected('malformed', 'manifest is not an object')
    unknown = sorted(set(manifest) - set(FIELDS))
    if unknown:
        raise Rejected('unknown-field', ', '.join(unknown))
    missing = [name for name in FIELDS if name not in manifest]
    if missing:
        raise Rejected('missing-field', ', '.join(missing))
    m = manifest

    def bad(field, why):
        raise Rejected('invalid-field', f'{field}: {why}')

    for field in FIELDS:
        value = m[field]
        if isinstance(value, str) and not re.fullmatch(r'[\x20\x21\x23-\x5b\x5d-\x7e]*', value):
            bad(field, 'strings are printable ASCII without " or \\')
    if not _integer(m['schemaVersion']) or m['schemaVersion'] != SCHEMA_VERSION:
        bad('schemaVersion', f'must be {SCHEMA_VERSION}')
    if m['product'] != PRODUCT:
        bad('product', f'must be {PRODUCT!r}')
    if not isinstance(m['version'], str) or not re.fullmatch(r'(0|[1-9]\d{0,4})(\.(0|[1-9]\d{0,4})){2}', m['version']):
        bad('version', 'MAJOR.MINOR.PATCH')
    if not _integer(m['build']) or not 1 <= m['build'] <= MAX_SAFE:
        bad('build', 'an integer from 1 to 2^53-1')
    # A value of another type (a list, an object) is a bad field, never an uncaught error.
    if not isinstance(m['channel'], str) or m['channel'] not in CHANNELS:
        bad('channel', ' | '.join(CHANNELS))
    if not isinstance(m['platform'], str) or m['platform'] not in PLATFORMS:
        bad('platform', ' | '.join(PLATFORMS))
    elif not isinstance(m['arch'], str) or m['arch'] not in PLATFORMS[m['platform']]:
        bad('arch', ' | '.join(PLATFORMS[m['platform']]))
    for field in ('url', 'releaseNotes'):
        if (not isinstance(m[field], str) or len(m[field]) > 2048 or not URL.fullmatch(m[field])
                or ip_literal_host(m[field])):
            bad(field, 'an https URL with a lowercase host, no credentials, fragment or spaces')
    if not _integer(m['size']) or not 1 <= m['size'] <= MAX_SIZE:
        bad('size', 'an integer from 1 to 2^31-1')
    if not isinstance(m['sha256'], str) or not re.fullmatch(r'[0-9a-f]{64}', m['sha256']):
        bad('sha256', '64 lowercase hex digits')
    if not isinstance(m['minimumSystemVersion'], str) or \
            not re.fullmatch(r'(0|[1-9]\d{0,2})(\.(0|[1-9]\d{0,2})){0,2}', m['minimumSystemVersion']):
        bad('minimumSystemVersion', 'one to three dot-separated numbers')
    rollout = m['rollout']
    if isinstance(rollout, bool) or not isinstance(rollout, (int, float)) or not 0 <= rollout <= 1 or \
            not re.fullmatch(r'0|1|0\.\d{0,3}[1-9]', _number(rollout)):
        bad('rollout', 'a number from 0 to 1 with at most 4 decimals')
    try:
        issued, expires = parse_time(m['issuedAt']), parse_time(m['expiresAt'])
    except ValueError as error:
        bad('issuedAt/expiresAt', str(error))
    if not issued < expires <= issued + MAX_VALIDITY:
        bad('expiresAt', 'after issuedAt and at most 90 days later')
    return manifest


def check_envelope(envelope, check=None):
    """The envelope's own rules, then those of its manifest: this format's, or `check`'s (filter_list_manifest.py uses
    the same envelope)."""
    if not isinstance(envelope, dict):
        raise Rejected('malformed', 'not a JSON object')
    unknown = sorted(set(envelope) - {'manifest', 'signatures'})
    if unknown:
        raise Rejected('unknown-field', ', '.join(unknown))
    if set(envelope) != {'manifest', 'signatures'}:
        raise Rejected('missing-field', 'manifest and signatures')
    signatures = envelope['signatures']
    if not isinstance(signatures, list) or not 1 <= len(signatures) <= MAX_SIGNATURES:
        raise Rejected('malformed', f'signatures is a list of 1 to {MAX_SIGNATURES}')
    seen = set()
    for entry in signatures:
        if not isinstance(entry, dict):
            raise Rejected('malformed', 'a signature is an object')
        if set(entry) - {'keyId', 'signature'}:
            raise Rejected('unknown-field', ', '.join(sorted(set(entry) - {'keyId', 'signature'})))
        if set(entry) != {'keyId', 'signature'}:
            raise Rejected('missing-field', 'keyId and signature')
        if not isinstance(entry['keyId'], str) or not KEY_ID.fullmatch(entry['keyId']) or entry['keyId'] in seen:
            raise Rejected('malformed', f'bad or repeated keyId {entry["keyId"]!r}')
        seen.add(entry['keyId'])
        try:
            b64decode_exact(entry['signature'], 64, 'signature')
        except ValueError as error:
            raise Rejected('malformed', str(error))
    (check or check_manifest)(envelope['manifest'])
    return envelope


def verify_signatures(envelope, message, keys, ed25519, allow_retired=False, staging=False):
    """The id of the active pinned key that signed `message`, the manifest's canonical bytes; Rejected (bad-signature,
    retired-key, untrusted-key) when there is none. `envelope` has passed check_envelope. With `allow_retired` a pinned key
    marked retired counts as trusted too: that is how a manifest that was published while its key was active is still read
    after the key's retirement (a release's build number is a floor for as long as its manifest is out there). A key that is
    not pinned at all never counts. New manifests are never read this way.
    A required key must be among the signers, or the answer is untrusted-key; not for a manifest read with `allow_retired` (it
    may be older than the key), nor in `staging` (the build signs first, the owner adds the required signature to the draft)."""
    trusted, retired, signers = None, None, set()
    for entry in envelope['signatures']:
        key = keys.get(entry['keyId'])
        if key is None:
            continue  # a key this client does not pin (e.g. a newer one); it neither helps nor hurts
        if not ed25519.verify(key['publicKey'], message, base64.b64decode(entry['signature'])):
            raise Rejected('bad-signature', f'signature by {entry["keyId"]} does not verify')
        signers.add(entry['keyId'])
        if key['status'] in SIGNING_STATUSES or allow_retired:
            trusted = trusted or entry['keyId']
        else:
            retired = retired or entry['keyId']
    if trusted is None:
        if retired:
            raise Rejected('retired-key', f'only signed by retired key {retired}')
        raise Rejected('untrusted-key', 'no signature by a pinned key')
    missing = missing_signers(keys, signers)
    if missing and not allow_retired and not staging:
        raise Rejected('untrusted-key', f'not signed by the required key {missing[0]}')
    return trusted


def missing_signers(keys, signers):
    """The required keys that are not among `signers` (key ids), in the key list's order."""
    return [key_id for key_id, key in keys.items() if key['status'] == 'required' and key_id not in signers]


def verify(data, keys, *, now=None, installed_build=None, staging=False, allow_downgrade=False, file=None,
           expect=None, ed25519=None, allow_retired=False):
    """Check an envelope (bytes) and return its manifest. Raises Rejected.

    `keys` is load_keys() output. Give `installed_build` (the client's build) or
    `staging=True` (release staging: no installed build exists). `file` is a
    path or {'size', 'sha256'} of the downloaded installer. `expect` maps
    manifest fields (product, channel, platform, arch, version, url) to required
    values. `allow_retired` (reading a historical manifest only) also trusts a pinned key marked retired."""
    if installed_build is None and not staging and not allow_downgrade:
        raise ValueError('Give the installed build, or staging=True for release staging.')
    if isinstance(data, str):
        data = data.encode('utf-8')
    if len(data) > MAX_ENVELOPE:
        raise Rejected('malformed', 'larger than 64 KiB')
    try:
        envelope = parse_strict(data)
    except (ValueError, UnicodeDecodeError) as error:
        raise Rejected('malformed', str(error))
    check_envelope(envelope)
    manifest = envelope['manifest']
    trusted = verify_signatures(envelope, canonicalize(manifest), keys, ed25519 or backend(), allow_retired, staging)
    for field, value in (expect or {}).items():
        if manifest.get(field) != value:
            raise Rejected('wrong-target', f'{field} is {manifest.get(field)!r}, expected {value!r}')
    now = int(time.time()) if now is None else (parse_time(now) if isinstance(now, str) else int(now))
    if parse_time(manifest['issuedAt']) > now + CLOCK_SKEW:
        raise Rejected('not-yet-valid', f'issued at {manifest["issuedAt"]}')
    if now >= parse_time(manifest['expiresAt']):
        raise Rejected('expired', f'expired at {manifest["expiresAt"]}')
    if installed_build is not None and not allow_downgrade and manifest['build'] <= installed_build:
        raise Rejected('rollback', f'build {manifest["build"]} is not above installed build {installed_build}')
    if file is not None:
        if isinstance(file, dict):
            size, sha = file['size'], file['sha256']
        else:
            size, sha = Path(file).stat().st_size, file_sha256(file)
        if size != manifest['size']:
            raise Rejected('size-mismatch', f'file is {size} bytes, manifest says {manifest["size"]}')
        if sha != manifest['sha256']:
            raise Rejected('sha256-mismatch', 'file SHA-256 differs from the manifest')
    manifest = {**manifest, **{field: int(manifest[field]) for field in INTEGER_FIELDS}}
    return {'manifest': manifest, 'keyId': trusted}


def file_sha256(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(chunk)
    return value.hexdigest()


def normalize_rollout(value):
    """A rollout fraction from text or a number; whole numbers become integers."""
    if isinstance(value, str):
        value = float(value)
    if isinstance(value, float) and value.is_integer():
        value = int(value)
    return value


def ip_literal_host(url):
    """True for a URL whose host looks like an IPv4 address (a host whose last label is all digits): such a host is no DNS name."""
    host = url[len('https://'):].split('/', 1)[0].split(':', 1)[0]
    return host.rsplit('.', 1)[-1].isdigit()


def make_manifest(*, version, build, channel, platform, arch, url, size, sha256, minimum_system_version,
                  release_notes, rollout, issued_at=None, valid_days=DEFAULT_VALIDITY_DAYS):
    issued = int(time.time()) if issued_at is None else (parse_time(issued_at) if isinstance(issued_at, str)
                                                          else int(issued_at))
    rollout = normalize_rollout(rollout)
    manifest = {'schemaVersion': SCHEMA_VERSION, 'product': PRODUCT, 'version': version, 'build': build,
                'channel': channel, 'platform': platform, 'arch': arch, 'url': url, 'size': size, 'sha256': sha256,
                'minimumSystemVersion': minimum_system_version, 'releaseNotes': release_notes, 'rollout': rollout,
                'issuedAt': format_time(issued), 'expiresAt': format_time(issued + int(valid_days) * 86400)}
    check_manifest(manifest)
    return manifest


def signing_key(private_pem, key_id, keys, ed25519):
    """Refuse to sign with a key that is not pinned under `key_id`, or is retired."""
    public = ed25519.public_key(private_pem)
    pinned = keys.get(key_id)
    if pinned is None or pinned['publicKey'] != public:
        raise ValueError(f'The private key is not the pinned key {key_id!r}.')
    if pinned['status'] not in SIGNING_STATUSES:
        raise ValueError(f'Key {key_id!r} is retired; it may not sign new manifests.')


def sign_envelope(envelope, key_id, private_pem, keys, ed25519=None, check=None):
    """Add (or replace) `key_id`'s signature on the envelope's manifest, checked first (by `check`, as in check_envelope)."""
    ed25519 = ed25519 or backend()
    (check or check_manifest)(envelope['manifest'])
    signing_key(private_pem, key_id, keys, ed25519)
    signature = base64.b64encode(ed25519.sign(private_pem, canonicalize(envelope['manifest']))).decode()
    signatures = [s for s in envelope.get('signatures', []) if s['keyId'] != key_id]
    signatures.append({'keyId': key_id, 'signature': signature})
    if len(signatures) > MAX_SIGNATURES:
        raise ValueError(f'At most {MAX_SIGNATURES} signatures.')
    return {'manifest': envelope['manifest'], 'signatures': sorted(signatures, key=lambda s: s['keyId'])}


def dumps(envelope):
    """The file form: canonical bytes plus a final newline (any JSON form verifies)."""
    return canonicalize(envelope) + b'\n'


def write_private(path, text):
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, 'w') as stream:
        stream.write(text)


# --- command line --------------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    create = sub.add_parser('create')
    create.add_argument('--dmg', type=Path, required=True)
    for name in ('version', 'channel', 'platform', 'arch', 'url', 'minimum-system-version', 'release-notes'):
        create.add_argument('--' + name, required=True)
    create.add_argument('--build', type=int, required=True)
    create.add_argument('--rollout', default='1')
    create.add_argument('--issued-at', help='default: now')
    create.add_argument('--valid-days', type=int, default=DEFAULT_VALIDITY_DAYS)
    create.add_argument('--output', type=Path, required=True)
    for command in (create, sub.add_parser('sign')):
        if command is not create:
            command.add_argument('envelope', type=Path)
        command.add_argument('--key-id', required=True)
        command.add_argument('--private-key', type=Path, required=True)
        command.add_argument('--keys', type=Path, required=True)
        command.add_argument('--allow-test-keys', action='store_true', help='accept a published test key (conformance experiments only)')
    check = sub.add_parser('verify')
    check.add_argument('envelope', type=Path)
    check.add_argument('--keys', type=Path, required=True)
    check.add_argument('--allow-test-keys', action='store_true', help='accept a published test key (conformance experiments only)')
    group = check.add_mutually_exclusive_group(required=True)
    group.add_argument('--installed-build', type=int)
    group.add_argument('--staging', action='store_true', help='release staging: no installed build to compare')
    check.add_argument('--allow-downgrade', action='store_true')
    check.add_argument('--file', type=Path)
    check.add_argument('--now')
    for field in ('product', 'channel', 'platform', 'arch', 'version', 'url'):
        check.add_argument('--expect-' + field)
    canonical = sub.add_parser('canonicalize')
    canonical.add_argument('file', type=Path)
    sub.add_parser('backend')
    keygen = sub.add_parser('keygen')
    keygen.add_argument('--output', type=Path, required=True)
    keygen.add_argument('--key-id', default='crescent-update-key')
    args = parser.parse_args(argv)
    try:
        if args.command == 'backend':
            print(backend().backend)
        elif args.command == 'canonicalize':
            sys.stdout.buffer.write(canonicalize(parse_strict(args.file.read_bytes())))
        elif args.command == 'keygen':
            output = args.output.expanduser().resolve()
            if ROOT in output.parents or output == ROOT:
                raise ValueError('Keep private keys out of the repository.')
            ed = backend()
            private = ed.generate()
            write_private(output, private)
            entry = {'keyId': args.key_id, 'publicKey': base64.b64encode(ed.public_key(private)).decode(),
                     'status': 'active'}
            print(json.dumps(entry, indent=2))
        elif args.command in ('create', 'sign'):
            keys = refuse_published_keys(load_keys(args.keys), args.allow_test_keys)
            private = args.private_key.read_text()
            if args.command == 'create':
                if args.dmg.is_symlink() or not args.dmg.is_file():
                    raise ValueError(f'Not a file: {args.dmg}')
                manifest = make_manifest(version=args.version, build=args.build, channel=args.channel,
                                         platform=args.platform, arch=args.arch, url=args.url,
                                         size=args.dmg.stat().st_size, sha256=file_sha256(args.dmg),
                                         minimum_system_version=args.minimum_system_version,
                                         release_notes=args.release_notes, rollout=args.rollout,
                                         issued_at=args.issued_at, valid_days=args.valid_days)
                envelope, output = {'manifest': manifest, 'signatures': []}, args.output
            else:
                envelope, output = parse_strict(args.envelope.read_bytes()), args.envelope
            envelope = sign_envelope(envelope, args.key_id, private, keys)
            verify(dumps(envelope), keys, staging=True, now=parse_time(envelope['manifest']['issuedAt']),
                   file=args.dmg if args.command == 'create' else None)
            temporary = Path(str(output) + '.tmp')
            temporary.write_bytes(dumps(envelope))
            temporary.replace(output)
            print(json.dumps({'output': str(output), 'sha256': envelope['manifest']['sha256'],
                              'signatures': [s['keyId'] for s in envelope['signatures']]}, indent=2))
        else:
            expect = {field: getattr(args, 'expect_' + field) for field in
                      ('product', 'channel', 'platform', 'arch', 'version', 'url')
                      if getattr(args, 'expect_' + field) is not None}
            result = verify(args.envelope.read_bytes(), refuse_published_keys(load_keys(args.keys), args.allow_test_keys), now=args.now,
                            installed_build=args.installed_build, staging=args.staging,
                            allow_downgrade=args.allow_downgrade, file=args.file, expect=expect)
            print(json.dumps({'result': 'accept', 'keyId': result['keyId'], 'version': result['manifest']['version'],
                              'build': result['manifest']['build']}))
    except Rejected as error:
        print(json.dumps({'result': 'reject', 'reason': error.reason, 'detail': error.detail}))
        return 2
    except (ValueError, OSError, RuntimeError) as error:
        print(f'update_manifest: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
