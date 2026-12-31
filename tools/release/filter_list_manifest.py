#!/usr/bin/env python3
"""Create and verify Crescent's signed filter-list manifests: how the ad, tracker and cookie-banner lists would be
updated between app releases (docs/plans/filter-list-updates.md). Specified for after launch: nothing is hosted, and
1.0 ships its lists inside the apps.

A manifest names the list files of one format (the iPhone's or the computer's), with their sizes and SHA-256, and how
long the statement holds. It uses the update manifest's envelope, canonical bytes (RFC 8785) and Ed25519 signatures
(update_manifest.py, docs/releases.md), with its own fields and its own pinned keys,
release/filter-list-signing-keys.json: the app-update key never signs lists. Verification fails closed, in this order:
envelope and fields, signature, type and format, the app version, time, sequence, the files. Each refusal has a stable
reason code that the C++ verifier (native/core/filter_list) and the phone's reproduce from
tests/fixtures/filter-list-manifest-vectors.json. Compiling the lists and swapping them in belong to the installer.

Only a downloaded manifest is verified and expires. The one an app ships for its own lists is protected by the app's
code signature (read_bundled).

The private key never belongs in the repository, and nothing here creates the real one (`update_manifest.py keygen`
makes an Ed25519 key of this kind; tests make throwaway keys).

  filter_list_manifest.py create  --format F --sequence N --min-app-version V --lists SPEC.json [--issued-at T]
                                  [--valid-days D] --key-id ID --private-key PEM [--keys KEYS.json] --output FILE
  filter_list_manifest.py sign    ENVELOPE --key-id ID --private-key PEM [--keys KEYS.json]  (add a rotation signature)
  filter_list_manifest.py verify  ENVELOPE --format F [--keys KEYS.json]
                                  (--current-sequence N --app-version V | --staging) [--file URL PATH ...] [--now T]

SPEC.json is {"lists": [{"name", "file", "url", "sources": [{"name", "licence", "url"}]}]}: each `file` is a rule list
(a JSON array; its length is the manifest's ruleCount), read relative to SPEC.json.
"""
import argparse
import hashlib
import json
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

Rejected = um.Rejected

# The pinned public keys lists are signed with. The owner commits the file once the real key exists.
KEYS = um.ROOT / 'release/filter-list-signing-keys.json'
# Key ids of the conformance vectors begin like this, and such a key is never pinned.
TEST_KEY_PREFIX = 'test-only-'
SCHEMA_VERSION = 1
TYPE = 'crescent-filter-lists'
FORMATS = ('wkcontentrulelist-1', 'chromium-dnr-1')
NAMES = ('ads', 'trackers', 'cookie-banners')
# Each in ascending order of the names: the order the canonical bytes write them in.
FIELDS = ('expiresAt', 'format', 'issuedAt', 'lists', 'minAppVersion', 'schemaVersion', 'sequence', 'type')
LIST_FIELDS = ('name', 'ruleCount', 'sha256', 'size', 'sources', 'url')
SOURCE_FIELDS = ('licence', 'name', 'url')
MAX_LISTS = 8
MAX_VALIDITY = 45 * 86400
DEFAULT_VALIDITY_DAYS = 30
# An updated list of the computer's must fit declarativeNetRequest's dynamic rules, one pool for all its lists.
MAX_DNR_RULES = 30000
MAX_DEPTH = 64
ASCII = re.compile(r'[\x20\x21\x23-\x5b\x5d-\x7e]*')
VERSION = re.compile(r'(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}')
APP_VERSION = re.compile(r'[0-9]{1,9}(\.[0-9]{1,9}){0,3}')


# --- manifest ------------------------------------------------------------------------------------

def _members(value, fields, where):
    unknown = sorted(set(value) - set(fields))
    if unknown:
        raise Rejected('unknown-field', where + ': ' + ', '.join(unknown))
    missing = [name for name in fields if name not in value]
    if missing:
        raise Rejected('missing-field', where + ': ' + ', '.join(missing))


def _objects(value):
    """(position, item) for each object in `value` when it is a list."""
    return [(i, item) for i, item in enumerate(value) if isinstance(item, dict)] if isinstance(value, list) else []


def _strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, (list, dict)):
        for item in value.values() if isinstance(value, dict) else value:
            yield from _strings(item)


def _whole(value, low, high):
    """Whether `value` is a JSON number (not true or false) with an integral value from `low` to `high`. The range is
    compared first, so that no number is too large to be refused."""
    return isinstance(value, (int, float)) and not isinstance(value, bool) and low <= value <= high and value == int(value)


def check_manifest(manifest):
    """Raises Rejected (malformed, unknown-field, missing-field, invalid-field) unless the manifest object follows the
    format exactly. The members of every object are checked before any value, so that every verifier names the same
    fault. `type` and `format` are only checked to be strings here: which ones a device takes is decided after the
    signature (read)."""
    if not isinstance(manifest, dict):
        raise Rejected('malformed', 'manifest is not an object')
    _members(manifest, FIELDS, 'manifest')
    for i, entry in _objects(manifest['lists']):
        _members(entry, LIST_FIELDS, f'lists[{i}]')
        for j, source in _objects(entry['sources']):
            _members(source, SOURCE_FIELDS, f'lists[{i}].sources[{j}]')

    def bad(field, why):
        raise Rejected('invalid-field', f'{field}: {why}')

    def integer(value, field, low, high):
        if not _whole(value, low, high):
            bad(field, f'an integer from {low} to {high}')

    def url(value, field):
        if not isinstance(value, str) or len(value) > 2048 or not um.URL.fullmatch(value):
            bad(field, 'an https URL with a lowercase host, no credentials, fragment or spaces')

    if not all(ASCII.fullmatch(text) for text in _strings(manifest)):
        bad('manifest', 'strings are printable ASCII without " or \\')
    m = manifest
    integer(m['schemaVersion'], 'schemaVersion', SCHEMA_VERSION, SCHEMA_VERSION)
    for field in ('type', 'format'):
        if not isinstance(m[field], str):
            bad(field, 'a string')
    integer(m['sequence'], 'sequence', 1, um.MAX_SAFE)
    try:
        issued, expires = um.parse_time(m['issuedAt']), um.parse_time(m['expiresAt'])
    except ValueError as error:
        bad('issuedAt/expiresAt', str(error))
    if not issued < expires <= issued + MAX_VALIDITY:
        bad('expiresAt', 'after issuedAt and at most 45 days later')
    if not isinstance(m['minAppVersion'], str) or not VERSION.fullmatch(m['minAppVersion']):
        bad('minAppVersion', 'MAJOR.MINOR.PATCH')
    lists = m['lists']
    if not isinstance(lists, list) or not 1 <= len(lists) <= MAX_LISTS:
        bad('lists', f'1 to {MAX_LISTS} lists')
    for i, entry in enumerate(lists):
        where = f'lists[{i}]'
        if not isinstance(entry, dict):
            bad(where, 'an object')
        if not isinstance(entry['name'], str) or entry['name'] not in NAMES:
            bad(where + '.name', ' | '.join(NAMES))
        url(entry['url'], where + '.url')
        integer(entry['size'], where + '.size', 1, um.MAX_SIZE)
        if not isinstance(entry['sha256'], str) or not re.fullmatch(r'[0-9a-f]{64}', entry['sha256']):
            bad(where + '.sha256', '64 lowercase hex digits')
        integer(entry['ruleCount'], where + '.ruleCount', 1, um.MAX_SIZE)
        sources = entry['sources']
        if not isinstance(sources, list) or not sources:
            bad(where + '.sources', 'a list of at least one source')
        for j, source in enumerate(sources):
            name = f'{where}.sources[{j}]'
            if not isinstance(source, dict):
                bad(name, 'an object')
            for field in ('name', 'licence'):
                if not isinstance(source[field], str) or not source[field]:
                    bad(f'{name}.{field}', 'a string that is not empty')
            url(source['url'], name + '.url')
    if m['format'] == 'chromium-dnr-1' and sum(int(entry['ruleCount']) for entry in lists) > MAX_DNR_RULES:
        bad('lists', f'chromium-dnr-1 lists hold at most {MAX_DNR_RULES} rules together')
    return manifest


def _depth(value):
    deepest, stack = 0, [(value, 0)]
    while stack:
        item, level = stack.pop()
        deepest = max(deepest, level)
        if isinstance(item, (dict, list)):
            stack.extend((child, level + 1) for child in (item.values() if isinstance(item, dict) else item))
    return deepest


def _json(data):
    """Strict JSON (update_manifest.parse_strict) nested at most MAX_DEPTH deep; ValueError otherwise."""
    try:
        value = um.parse_strict(data.encode('utf-8') if isinstance(data, str) else data)
    except RecursionError:
        raise ValueError('nested too deeply')
    if _depth(value) > MAX_DEPTH:
        raise ValueError('nested too deeply')
    return value


def parse(data):
    """The envelope in `data` (bytes), its own rules and the manifest's checked. No signature is verified here."""
    try:
        if isinstance(data, str):
            data = data.encode('utf-8')
        if len(data) > um.MAX_ENVELOPE:
            raise Rejected('malformed', 'larger than 64 KiB')
        envelope = _json(data)
    except ValueError as error:
        raise Rejected('malformed', str(error))
    return um.check_envelope(envelope, check=check_manifest)


def _normalized(manifest):
    """The manifest with its integers as integers (17.0 and 1.7e1 are the number 17)."""
    lists = [{**entry, 'size': int(entry['size']), 'ruleCount': int(entry['ruleCount'])} for entry in manifest['lists']]
    return {**manifest, 'schemaVersion': int(manifest['schemaVersion']), 'sequence': int(manifest['sequence']),
            'lists': lists}


def read(data, keys, *, device_format, ed25519=None):
    """A downloaded manifest that is ours and for this device: envelope, fields, signature, type and format. No clock,
    app version or sequence: this is also how an app reads a download it stored earlier, before `select`. Returns
    {'manifest', 'keyId'}."""
    if device_format not in FORMATS:
        raise ValueError(f'The device format is {" or ".join(FORMATS)}')
    envelope = parse(data)
    manifest = envelope['manifest']
    key_id = um.verify_signatures(envelope, um.canonicalize(manifest), keys, ed25519 or um.backend())
    if manifest['type'] != TYPE:
        raise Rejected('wrong-target', f'type is {manifest["type"]!r}, expected {TYPE!r}')
    if manifest['format'] != device_format:
        raise Rejected('wrong-format', f'format is {manifest["format"]!r}, this device takes {device_format!r}')
    return {'manifest': _normalized(manifest), 'keyId': key_id}


def read_bundled(data):
    """The manifest an app ships for its own lists, as the manifest object alone: {'format', 'sequence'}, which is all
    `select` needs. Nothing is verified and nothing expires, for the app's own code signature protects it. ValueError
    when those two cannot be read: the app was built wrong."""
    manifest = _json(data)
    if not isinstance(manifest, dict) or not isinstance(manifest.get('format'), str) or \
            not _whole(manifest.get('sequence'), 1, um.MAX_SAFE):
        raise ValueError('A bundled manifest is an object with a format and a sequence from 1 to 2^53-1.')
    return {'format': manifest['format'], 'sequence': int(manifest['sequence'])}


def new_enough(app_version, minimum):
    """Whether an app of `app_version` ("1.0" is 1.0.0) is at least `minimum`, number by number. A version that cannot be
    read satisfies nothing."""
    if not isinstance(app_version, str) or not APP_VERSION.fullmatch(app_version):
        return False

    def numbers(text):
        parts = [int(part) for part in text.split('.')]
        return parts + [0] * (4 - len(parts))

    return numbers(app_version) >= numbers(minimum)


def check_files(manifest, files):
    """Each list's downloaded file has the manifest's size and SHA-256. `files` maps a list's URL to a path, or to
    {'size', 'sha256'}; a list without a file is a size-mismatch."""
    for entry in manifest['lists']:
        file = files.get(entry['url'])
        if file is None:
            raise Rejected('size-mismatch', 'no file for ' + entry['url'])
        if isinstance(file, dict):
            size, sha = file['size'], file['sha256']
        else:
            size, sha = Path(file).stat().st_size, um.file_sha256(file)
        if size != entry['size']:
            raise Rejected('size-mismatch', f'{entry["url"]}: the file is {size} bytes, the manifest says {entry["size"]}')
        if sha != entry['sha256']:
            raise Rejected('sha256-mismatch', entry['url'] + ': the file\'s SHA-256 differs from the manifest')


def verify(data, keys, *, device_format, now=None, app_version=None, current_sequence=None, files=None, staging=False,
           ed25519=None):
    """Check a manifest a device fetched and return {'manifest', 'keyId'}. Raises Rejected.

    `keys` is load_keys() output. A device gives its `app_version` and the `current_sequence` of the lists it uses;
    `staging=True` (the publishing side) may leave either out. `files` (see check_files) is given once they are
    downloaded. A refusal never replaces the lists in use; `expired` is a soft one: keep them and say they were not
    updated."""
    if not staging and (app_version is None or current_sequence is None):
        raise ValueError('Give the app version and the current sequence, or staging=True for the publishing side.')
    result = read(data, keys, device_format=device_format, ed25519=ed25519)
    manifest = result['manifest']
    if app_version is not None and not new_enough(app_version, manifest['minAppVersion']):
        raise Rejected('wrong-target', f'needs app {manifest["minAppVersion"]} or later, this one is {app_version}')
    now = int(time.time()) if now is None else (um.parse_time(now) if isinstance(now, str) else int(now))
    if um.parse_time(manifest['issuedAt']) > now + um.CLOCK_SKEW:
        raise Rejected('not-yet-valid', f'issued at {manifest["issuedAt"]}')
    if now >= um.parse_time(manifest['expiresAt']):
        raise Rejected('expired', f'expired at {manifest["expiresAt"]}')
    if current_sequence is not None and manifest['sequence'] <= current_sequence:
        raise Rejected('rollback', f'sequence {manifest["sequence"]} is not above the current {current_sequence}')
    if files is not None:
        check_files(manifest, files)
    return result


def select(bundled, downloaded, app_version):
    """Which manifest's lists the app uses: `bundled` as read_bundled gives it, `downloaded` a stored download's
    manifest as `read` gives it, or None. Returns {'inUse': 'bundled' | 'downloaded', 'deleteDownloaded': bool}. The
    higher sequence wins and a tie goes to the bundled one; a download of another format or that needs a newer app is
    ignored; one older than the bundled lists (an app update brought newer ones) is deleted. Expiry plays no part: an app
    never falls back to no list."""
    if downloaded is None or downloaded['format'] != bundled['format']:
        return {'inUse': 'bundled', 'deleteDownloaded': False}
    use = downloaded['sequence'] > bundled['sequence'] and new_enough(app_version, downloaded['minAppVersion'])
    return {'inUse': 'downloaded' if use else 'bundled',
            'deleteDownloaded': downloaded['sequence'] < bundled['sequence']}


# --- keys and signing ----------------------------------------------------------------------------

# The most keys the device's loader reads (kMaxKeys, native/core/filter_list/manifest.cc: tests/release_key_history_test.py keeps the
# two equal). More are refused there, so a file with more is refused here, before anything is signed for it.
MAX_KEYS = 4


def load_keys(data, *, allow_test_keys=False):
    """The pinned list keys, as update_manifest.load_keys reads them. Refused: a test key (by its id, or one of the
    published test keys) unless `allow_test_keys`, and the app-update key always. The app-update key is read from the
    committed release/update-signing-keys.json: when that cannot be read the cross-purpose check cannot be made, and no
    list key is accepted (the check never silently becomes an empty one)."""
    keys = um.load_keys(data)
    if len(keys) > MAX_KEYS:
        raise ValueError(f'The list key file pins {len(keys)} keys; the device reads at most {MAX_KEYS}, and refuses a file '
                         'with more.')
    published = set() if allow_test_keys else release_verify.published_test_keys()
    updates = release_verify.UPDATE_KEYS
    try:
        app_keys = {entry['publicKey'] for entry in um.load_keys(updates).values()}
    except (OSError, ValueError) as error:
        raise ValueError(f'The app-update keys {updates} cannot be read ({error}), so a list key cannot be told from '
                         'an app-update key.')
    for key_id, entry in keys.items():
        if entry['status'] == 'required':
            raise ValueError(f'Pinned list key {key_id!r} is marked required: the device only knows active and retired list keys.')
        if not allow_test_keys and (key_id.startswith(TEST_KEY_PREFIX) or entry['publicKey'] in published):
            raise ValueError(f'Pinned list key {key_id!r} is a test key; it is never pinned.')
        if entry['publicKey'] in app_keys:
            raise ValueError(f'Pinned list key {key_id!r} is an app-update key, which never signs lists.')
    return keys


def list_entry(name, path, url, sources):
    """A manifest entry for the rule list in `path`."""
    path = Path(path)
    if path.is_symlink() or not path.is_file():
        raise ValueError(f'Not a file: {path}')
    data = path.read_bytes()
    rules = json.loads(data.decode('utf-8'))
    if not isinstance(rules, list):
        raise ValueError(f'A rule list is a JSON array: {path}')
    return {'name': name, 'url': url, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
            'ruleCount': len(rules), 'sources': sources}


def make_manifest(*, list_format, sequence, min_app_version, lists, issued_at=None, valid_days=DEFAULT_VALIDITY_DAYS):
    issued = int(time.time()) if issued_at is None else (um.parse_time(issued_at) if isinstance(issued_at, str)
                                                          else int(issued_at))
    if list_format not in FORMATS:
        raise ValueError(f'The format is {" or ".join(FORMATS)}')
    manifest = {'schemaVersion': SCHEMA_VERSION, 'type': TYPE, 'format': list_format, 'sequence': sequence,
                'issuedAt': um.format_time(issued), 'expiresAt': um.format_time(issued + int(valid_days) * 86400),
                'minAppVersion': min_app_version, 'lists': lists}
    return check_manifest(manifest)


def sign_envelope(envelope, key_id, private_pem, keys, ed25519=None):
    """Add (or replace) `key_id`'s signature on the envelope's manifest, which must be a filter-list manifest: the list
    key signs nothing else."""
    manifest = check_manifest(envelope['manifest'])
    if manifest['type'] != TYPE or manifest['format'] not in FORMATS:
        raise ValueError(f'The list key signs only {TYPE} manifests of the formats {", ".join(FORMATS)}.')
    signed = um.sign_envelope(envelope, key_id, private_pem, keys, ed25519, check=check_manifest)
    if len(um.dumps(signed)) > um.MAX_ENVELOPE:
        raise ValueError('The envelope would be larger than 64 KiB.')
    return signed


# --- command line --------------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    create = sub.add_parser('create')
    create.add_argument('--format', required=True, choices=FORMATS)
    create.add_argument('--sequence', type=int, required=True, help='above every sequence published for this format')
    create.add_argument('--min-app-version', required=True)
    create.add_argument('--lists', type=Path, required=True)
    create.add_argument('--issued-at', help='default: now')
    create.add_argument('--valid-days', type=int, default=DEFAULT_VALIDITY_DAYS)
    create.add_argument('--output', type=Path, required=True)
    for command in (create, sub.add_parser('sign')):
        if command is not create:
            command.add_argument('envelope', type=Path)
        command.add_argument('--key-id', required=True)
        command.add_argument('--private-key', type=Path, required=True)
        command.add_argument('--keys', type=Path, default=KEYS)
    check = sub.add_parser('verify')
    check.add_argument('envelope', type=Path)
    check.add_argument('--keys', type=Path, default=KEYS)
    check.add_argument('--format', required=True, choices=FORMATS)
    group = check.add_mutually_exclusive_group(required=True)
    group.add_argument('--current-sequence', type=int)
    group.add_argument('--staging', action='store_true', help='the publishing side: no installed lists to compare')
    check.add_argument('--app-version')
    check.add_argument('--file', nargs=2, action='append', metavar=('URL', 'PATH'))
    check.add_argument('--now')
    args = parser.parse_args(argv)
    try:
        keys = load_keys(args.keys)
        if args.command == 'verify':
            result = verify(args.envelope.read_bytes(), keys, device_format=args.format, now=args.now,
                            app_version=args.app_version, current_sequence=args.current_sequence,
                            staging=args.staging, files=dict(args.file) if args.file else None)
            print(json.dumps({'result': 'accept', 'keyId': result['keyId'], 'format': result['manifest']['format'],
                              'sequence': result['manifest']['sequence']}))
            return 0
        private = args.private_key.read_text()
        files = None
        if args.command == 'create':
            spec = um.parse_strict(args.lists.read_bytes())
            wanted = {'name', 'file', 'url', 'sources'}
            if not isinstance(spec, dict) or set(spec) != {'lists'} or not isinstance(spec['lists'], list) or \
                    not all(isinstance(item, dict) and set(item) == wanted for item in spec['lists']):
                raise ValueError('SPEC.json is {"lists": [{"name", "file", "url", "sources"}]}')
            paths = [args.lists.parent / item['file'] for item in spec['lists']]
            lists = [list_entry(item['name'], path, item['url'], item['sources'])
                     for item, path in zip(spec['lists'], paths)]
            manifest = make_manifest(list_format=args.format, sequence=args.sequence,
                                     min_app_version=args.min_app_version, lists=lists, issued_at=args.issued_at,
                                     valid_days=args.valid_days)
            envelope, output = {'manifest': manifest, 'signatures': []}, args.output
            files = {entry['url']: path for entry, path in zip(lists, paths)}
        else:
            envelope, output = parse(args.envelope.read_bytes()), args.envelope
        envelope = sign_envelope(envelope, args.key_id, private, keys)
        verify(um.dumps(envelope), keys, device_format=envelope['manifest']['format'], staging=True,
               now=um.parse_time(envelope['manifest']['issuedAt']), files=files)
        temporary = Path(str(output) + '.tmp')
        temporary.write_bytes(um.dumps(envelope))
        temporary.replace(output)
        print(json.dumps({'output': str(output), 'format': envelope['manifest']['format'],
                          'sequence': int(envelope['manifest']['sequence']),
                          'signatures': [s['keyId'] for s in envelope['signatures']]}, indent=2))
    except Rejected as error:
        print(json.dumps({'result': 'reject', 'reason': error.reason, 'detail': error.detail}))
        return 2
    except (ValueError, OSError, RuntimeError, OverflowError, RecursionError) as error:
        print(f'filter_list_manifest: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
