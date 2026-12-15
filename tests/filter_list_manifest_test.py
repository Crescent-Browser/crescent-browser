"""Filter-list manifest tests (docs/plans/filter-list-updates.md): every rule of tools/release/filter_list_manifest.py
and the conformance vectors in tests/fixtures/filter-list-manifest-vectors.json, which the C++ verifier
(native/core/filter_list) and the phone's verifier pass too.

Keys are throwaway: made for each run, held in memory or in a temporary folder, and gone with it. The vectors publish
only their public halves, under ids beginning `test-only-`, which nothing pins. Run
`python3 -B tests/filter_list_manifest_test.py --write-vectors` to write the vectors again: new keys, so new signatures,
and otherwise the same file (a test holds the committed one to that). It also writes
native/core/filter_list/refused_keys.h, the public keys the C++ loader refuses; `--write-refused-keys` writes that alone,
for when the app-update keys change."""
import base64
import copy
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import filter_list_manifest as flm  # noqa: E402
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

TOOL = ROOT / 'tools/release/filter_list_manifest.py'
VECTORS = ROOT / 'tests/fixtures/filter-list-manifest-vectors.json'
REFUSED = ROOT / 'native/core/filter_list/refused_keys.h'
BACKENDS = um.available_backends()
NEEDS_BACKEND = unittest.skipUnless(BACKENDS, 'no Ed25519 backend (OpenSSL with pkeyutl -rawin, or Node.js)')

# The ids sort as after a rotation: the retired key's, then an unknown one, then the active keys', then a newer unknown.
RETIRED, UNKNOWN_OLD = 'test-only-lists-0', 'test-only-lists-00'
CURRENT, NEXT, UNPINNED = 'test-only-lists-1', 'test-only-lists-2', 'test-only-lists-3'
BASE64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
PHONE, DESKTOP = 'wkcontentrulelist-1', 'chromium-dnr-1'
NOW = '2026-12-09T00:00:00Z'
PAYLOADS = {
    (PHONE, 'ads'): b'[{"trigger":{"url-filter":"ads\\\\.example"},"action":{"type":"block"}}]\n',
    (PHONE, 'trackers'): b'[{"trigger":{"url-filter":"tracker\\\\.example"},"action":{"type":"block"}}]\n',
    (PHONE, 'cookie-banners'): b'[{"trigger":{"url-filter":".*"},"action":{"type":"css-display-none","selector":".cmp"}}]\n',
    (DESKTOP, 'ads'): b'[{"id":1,"priority":1,"condition":{"urlFilter":"||ads.example^"},"action":{"type":"block"}}]\n',
}
SOURCES = {
    'ads': ('EasyList', 'https://easylist.to/'),
    'trackers': ('EasyPrivacy', 'https://easylist.to/'),
    'cookie-banners': ('EasyList Cookie List', 'https://github.com/easylist/easylist'),
}
# The cases the plan asks for by name ("Test vectors both sides must pass").
PLANNED = ('valid', 'valid-reformatted', 'tampered', 'unpinned-key', 'retired-key-only', 'rotation-both-keys',
           'expired', 'not-yet-valid', 'clock-skew-edge', 'sequence-equal', 'sequence-lower', 'wrong-format',
           'wrong-type', 'min-app-above', 'size-mismatch', 'sha256-mismatch', 'unknown-field', 'duplicate-field',
           'lists-none', 'lists-nine')
PLANNED_SELECTION = ('tie-with-the-bundled-list', 'bundled-newer-than-the-download')


def url(list_format, name, sequence=17):
    return f'https://updates.crescentbrowser.com/lists/v1/{list_format}/{sequence}/{name}.json'


def entry(name='ads', list_format=PHONE, sequence=17, **changes):
    payload = PAYLOADS.get((list_format, name), PAYLOADS[(list_format, 'ads')])
    source, home = SOURCES.get(name, SOURCES['ads'])
    made = {'name': name, 'url': url(list_format, name, sequence), 'size': len(payload),
            'sha256': hashlib.sha256(payload).hexdigest(), 'ruleCount': 1,
            'sources': [{'name': source, 'licence': 'CC-BY-SA-4.0', 'url': home}]}
    made.update(changes)
    return made


def base_manifest(lists=None, **changes):
    list_format = changes.get('format', PHONE)
    sequence = changes.get('sequence', 17)
    if lists is None:
        lists = [entry('ads', list_format if list_format == DESKTOP else PHONE,
                       sequence if type(sequence) is int else 17)]
    manifest = {'schemaVersion': 1, 'type': 'crescent-filter-lists', 'format': PHONE, 'sequence': 17,
                'issuedAt': '2026-12-08T00:00:00Z', 'expiresAt': '2027-01-07T00:00:00Z', 'minAppVersion': '1.0.0',
                'lists': lists}
    manifest.update(changes)
    return manifest


def files_of(manifest):
    """The downloads that match `manifest`, as far as it is well formed enough to have any."""
    lists = manifest.get('lists') if isinstance(manifest, dict) else None
    return {item['url']: {'size': item['size'], 'sha256': item['sha256']}
            for item in lists if isinstance(item, dict) and isinstance(item.get('url'), str)
            and type(item.get('size')) is int and isinstance(item.get('sha256'), str)} \
        if isinstance(lists, list) else {}


def text(value):
    return um.canonicalize(value).decode()


def without(value, *members):
    return {key: item for key, item in value.items() if key not in members}


def build_vectors(ed):
    """The conformance vectors, signed with keys made here and kept only in memory."""
    private = {key_id: ed.generate() for key_id in (RETIRED, UNKNOWN_OLD, CURRENT, NEXT, UNPINNED)}
    # The retired key is listed first: no verifier may decide by whichever pinned key it meets first.
    keys = {'schemaVersion': 1, 'keys': [
        {'keyId': key_id, 'publicKey': base64.b64encode(ed.public_key(private[key_id])).decode(), 'status': status}
        for key_id, status in ((RETIRED, 'retired'), (CURRENT, 'active'), (NEXT, 'active'))]}
    cases, selection = [], []

    def signature(key_id, manifest):
        return base64.b64encode(ed.sign(private[key_id], um.canonicalize(manifest))).decode()

    def signed(manifest, *signers):
        return {'manifest': manifest, 'signatures': [{'keyId': key_id, 'signature': signature(key_id, manifest)}
                                                     for key_id in signers or (CURRENT,)]}

    def add(name, basis, why, result, manifest=None, signers=(), envelope=None, pad=None, **context):
        manifest = base_manifest() if manifest is None else manifest
        case = {'name': name, 'basis': basis, 'why': why,
                'envelope': text(signed(manifest, *signers)) if envelope is None else envelope,
                'context': {'now': NOW, 'format': PHONE, 'appVersion': '1.0.0', 'currentSequence': 16,
                            'files': files_of(manifest), **context},
                'result': result}
        if pad is not None:
            case['padEnvelopeTo'] = pad
        cases.append(case)
        return case

    def changed(envelope, old, new):
        assert envelope.count(old) == 1, old
        return envelope.replace(old, new)

    good = base_manifest([entry('ads'), entry('trackers'), entry('cookie-banners')])
    valid = add('valid', 'plan', 'a correct manifest with its three lists', 'accept', good)
    valid['canonicalManifest'] = text(good)
    valid['signature'] = signature(CURRENT, good)
    plain = text(signed(base_manifest()))

    def backwards(value):
        if isinstance(value, dict):
            return {key: backwards(value[key]) for key in reversed(list(value))}
        return [backwards(item) for item in value] if isinstance(value, list) else value

    pretty = json.dumps(backwards(signed(good)), indent=2)
    for old, new in (('"sequence": 17', '"sequence": 1.7e1'), ('"schemaVersion": 1', '"schemaVersion": 1.0'),
                     ('"name": "ads"', '"name": "\\u0061ds"'),
                     ('"url": "https://updates.crescentbrowser.com/lists/v1/wkcontentrulelist-1/17/ads.json"',
                      '"url": "https:\\/\\/updates.crescentbrowser.com/lists/v1/wkcontentrulelist-1/17/ads.json"')):
        pretty = changed(pretty, old, new)
    add('valid-reformatted', 'plan', 'whitespace, member order, number spelling and string escapes do not matter: the '
        'signature covers the canonical bytes', 'accept', good, envelope=pretty)
    desktop = base_manifest(format=DESKTOP)
    add('valid-desktop', 'plan', "the computer's format, on the computer", 'accept', desktop, format=DESKTOP)
    add('before-the-download', 'open', 'without `files` the manifest alone is judged: what a device does before it '
        'fetches the lists', 'accept', good, files=None)

    # Signatures and keys.
    tampered = signed(base_manifest())
    tampered['manifest'] = base_manifest(sequence=18)
    add('tampered', 'plan', 'the sequence and its URLs were changed after signing', 'bad-signature',
        tampered['manifest'], envelope=text(tampered))
    forged = signed(base_manifest())
    forged['signatures'][0]['signature'] = signature(UNPINNED, base_manifest())
    add('wrong-key', 'release', 'signed by another key under a pinned key id', 'bad-signature', envelope=text(forged))
    spoiled = signed(base_manifest(), CURRENT, NEXT)
    spoiled['signatures'][1]['signature'] = signature(UNPINNED, base_manifest())
    add('one-bad-signature', 'release', 'a good signature does not make up for a bad one by another pinned key',
        'bad-signature', envelope=text(spoiled))
    add('unpinned-key', 'plan', 'only a key the device does not pin signed it', 'untrusted-key', signers=(UNPINNED,))
    add('retired-key-only', 'plan', 'only a retired key signed it', 'retired-key', signers=(RETIRED,))
    add('retired-and-unpinned', 'release', 'a retired and an unknown key', 'retired-key', signers=(RETIRED, UNPINNED))
    add('rotation-both-keys', 'plan', 'signed by the current and the next key', 'accept', signers=(CURRENT, NEXT))
    add('rotation-next-key-alone', 'plan', 'after a rotation the next key signs alone', 'accept', signers=(NEXT,))
    add('rotation-with-a-retired-key', 'plan', 'an active and a retired signature: the active one counts', 'accept',
        signers=(CURRENT, RETIRED))
    add('unpinned-extra-signature', 'release', 'a signature by an unknown key is ignored', 'accept',
        signers=(CURRENT, UNPINNED))

    # Time (the manifest is issued 2026-12-08 and expires 2027-01-07).
    add('expired', 'plan', 'now is at expiresAt', 'expired', now='2027-01-07T00:00:00Z')
    add('last-second-before-expiry', 'release', 'one second before expiresAt', 'accept', now='2027-01-06T23:59:59Z')
    add('not-yet-valid', 'plan', 'issuedAt is 301 s after now', 'not-yet-valid', now='2026-12-07T23:54:59Z')
    add('clock-skew-edge', 'plan', 'issuedAt is exactly 300 s after now', 'accept', now='2026-12-07T23:55:00Z')
    add('validity-of-45-days', 'plan', 'the longest validity', 'accept',
        base_manifest(expiresAt='2027-01-22T00:00:00Z'))
    add('validity-too-long', 'plan', 'one second more than 45 days', 'invalid-field',
        base_manifest(expiresAt='2027-01-22T00:00:01Z'))
    add('expires-when-issued', 'release', 'expiresAt is not after issuedAt', 'invalid-field',
        base_manifest(expiresAt='2026-12-08T00:00:00Z'))
    add('time-with-offset', 'release', 'times are YYYY-MM-DDTHH:MM:SSZ', 'invalid-field',
        base_manifest(issuedAt='2026-12-08T00:00:00+00:00'))
    add('impossible-date', 'release', '2027 has no 29 February', 'invalid-field',
        base_manifest(issuedAt='2027-02-29T00:00:00Z', expiresAt='2027-03-15T00:00:00Z'))

    # Sequence.
    add('sequence-equal', 'plan', 'the sequence in use already', 'rollback', currentSequence=17)
    add('sequence-lower', 'plan', 'below the sequence in use', 'rollback', currentSequence=18)

    # Type, format and app version.
    add('wrong-format', 'plan', "the computer's lists offered to the phone", 'wrong-format', desktop)
    add('wrong-format-on-the-computer', 'plan', "the phone's lists offered to the computer", 'wrong-format',
        format=DESKTOP)
    add('unknown-format', 'plan', 'a format no device takes yet', 'wrong-format',
        base_manifest(format='wkcontentrulelist-2'))
    add('wrong-type', 'open', 'another type of manifest, signed by a pinned key: the plan names no code; '
        'wrong-target, as for another product in an update manifest', 'wrong-target',
        base_manifest(type='crescent-update'))
    add('min-app-above', 'open', 'the lists need a newer app: the plan says such a download is ignored and names no '
        'code', 'wrong-target', base_manifest(minAppVersion='1.0.1'))
    add('app-version-of-two-parts', 'open', 'an app "1.0" is 1.0.0', 'accept', appVersion='1.0')
    add('app-version-by-number', 'open', '1.10.0 is above 1.9.0', 'accept', base_manifest(minAppVersion='1.9.0'),
        appVersion='1.10.0')
    add('app-version-by-number-below', 'open', '1.9.0 is below 1.10.0', 'wrong-target',
        base_manifest(minAppVersion='1.10.0'), appVersion='1.9.0')

    # The files.
    ads = url(PHONE, 'ads')
    downloads = files_of(good)
    add('size-mismatch', 'plan', 'a downloaded file has another size', 'size-mismatch', good,
        files={**downloads, ads: {**downloads[ads], 'size': downloads[ads]['size'] + 1}})
    add('sha256-mismatch', 'plan', 'the second file has another SHA-256', 'sha256-mismatch', good,
        files={**downloads, url(PHONE, 'trackers'): {**downloads[url(PHONE, 'trackers')],
                                                     'sha256': hashlib.sha256(b'other').hexdigest()}})
    add('file-missing', 'open', 'a list without its file', 'size-mismatch', good,
        files={key: value for key, value in downloads.items() if key != url(PHONE, 'cookie-banners')})

    # Unknown, missing and repeated members.
    add('unknown-field', 'plan', 'a signed manifest with a member the format does not define', 'unknown-field',
        base_manifest(rollout=1))
    add('unknown-list-field', 'plan', 'a member of a list the format does not define', 'unknown-field',
        base_manifest([entry(delta='x')]))
    add('unknown-source-field', 'plan', 'a member of a source the format does not define', 'unknown-field',
        base_manifest([entry(sources=[{'name': 'EasyList', 'licence': 'CC-BY-SA-4.0', 'url': 'https://easylist.to/',
                                       'author': 'x'}])]))
    add('unknown-envelope-field', 'release', 'an envelope member the format does not define', 'unknown-field',
        envelope=text({**signed(base_manifest()), 'comment': 'x'}))
    extra = signed(base_manifest())
    extra['signatures'][0]['algorithm'] = 'ed25519'
    add('unknown-signature-field', 'release', 'a signature member the format does not define', 'unknown-field',
        envelope=text(extra))
    add('missing-field', 'release', 'minAppVersion is missing', 'missing-field',
        {key: value for key, value in base_manifest().items() if key != 'minAppVersion'})
    add('missing-list-field', 'release', 'ruleCount is missing', 'missing-field',
        base_manifest([{key: value for key, value in entry().items() if key != 'ruleCount'}]))
    add('missing-source-field', 'release', 'licence is missing', 'missing-field',
        base_manifest([entry(sources=[{'name': 'EasyList', 'url': 'https://easylist.to/'}])]))
    add('missing-signatures', 'release', 'no signatures member', 'missing-field',
        envelope=text({'manifest': base_manifest()}))
    add('duplicate-field', 'plan', 'a member appears twice', 'malformed',
        envelope=changed(plain, '"format":"wkcontentrulelist-1",',
                         '"format":"wkcontentrulelist-1","format":"wkcontentrulelist-1",'))
    add('duplicate-list-field', 'plan', 'a member of a list appears twice', 'malformed',
        envelope=changed(plain, '"name":"ads",', '"name":"ads","name":"ads",'))

    # The lists.
    many = [entry(name, url=url(PHONE, f'{name}-{i}'))
            for i, name in zip(range(1, 10), ('ads', 'trackers', 'cookie-banners') * 3)]
    add('lists-none', 'plan', 'no list', 'invalid-field', base_manifest([]))
    add('lists-eight', 'open', 'the most lists; with three names some repeat, each with its own file', 'accept',
        base_manifest(many[:8]))
    add('lists-nine', 'plan', 'nine lists', 'invalid-field', base_manifest(many))
    add('list-name-unknown', 'plan', 'a name that is not ads, trackers or cookie-banners', 'invalid-field',
        base_manifest([entry(name='annoyances')]))
    add('list-name-banners', 'plan', 'the cookie list is cookie-banners; banners is no name', 'invalid-field',
        base_manifest([entry(name='banners')]))
    add('lists-not-an-array', 'release', 'a member of another type is a bad field', 'invalid-field',
        base_manifest(lists={}))
    add('list-not-an-object', 'release', 'a list that is not an object', 'invalid-field', base_manifest([1]))
    add('sources-none', 'open', 'a list names at least one source: the Licences screen is made from them',
        'invalid-field', base_manifest([entry(sources=[])]))
    add('source-name-empty', 'open', 'a source without a name', 'invalid-field', base_manifest([entry(sources=[
        {'name': '', 'licence': 'CC-BY-SA-4.0', 'url': 'https://easylist.to/'}])]))
    add('rule-count-zero', 'open', 'an empty list would leave the device with none', 'invalid-field',
        base_manifest([entry(ruleCount=0)]))
    add('phone-list-above-the-computers-limit', 'plan', "the plan's example count: the 30000 limit is the computer's",
        'accept', base_manifest([entry(ruleCount=48211)]))

    def desktop_lists(first, second):
        return base_manifest([entry('ads', DESKTOP, ruleCount=first),
                              entry('trackers', DESKTOP, ruleCount=second)], format=DESKTOP)

    add('desktop-rules-at-the-limit', 'open', '30000 rules in all', 'accept', desktop_lists(15000, 15000),
        format=DESKTOP)
    add('desktop-rules-over-the-limit', 'open', "30001 rules in all: the plan's limit, read as one pool for all the "
        'lists and checked with the fields', 'invalid-field', desktop_lists(15000, 15001), format=DESKTOP)

    # Field values.
    add('string-not-ascii', 'plan', 'strings are printable ASCII', 'invalid-field', base_manifest([entry(sources=[
        {'name': 'EasyList \u00e9', 'licence': 'CC-BY-SA-4.0', 'url': 'https://easylist.to/'}])]))
    add('string-with-quote', 'plan', 'no quote or backslash in a string', 'invalid-field', base_manifest([entry(sources=[
        {'name': 'EasyList', 'licence': 'CC "BY"', 'url': 'https://easylist.to/'}])]))
    add('string-with-newline', 'plan', 'no control character in a string', 'invalid-field',
        base_manifest(type='crescent-filter-lists\n'))
    add('list-url-not-https', 'release', 'a list URL is https', 'invalid-field',
        base_manifest([entry(url=url(PHONE, 'ads').replace('https', 'http'))]))
    add('source-url-with-fragment', 'release', 'a URL has no fragment', 'invalid-field', base_manifest([entry(sources=[
        {'name': 'EasyList', 'licence': 'CC-BY-SA-4.0', 'url': 'https://easylist.to/#x'}])]))
    add('sha256-uppercase', 'release', 'a SHA-256 is lowercase hex', 'invalid-field',
        base_manifest([entry(sha256=entry()['sha256'].upper())]))
    add('size-zero', 'release', 'a list file is not empty', 'invalid-field', base_manifest([entry(size=0)]))
    add('size-too-large', 'release', 'a size is at most 2^31-1', 'invalid-field',
        base_manifest([entry(size=2 ** 31)]))
    add('sequence-zero', 'open', 'a sequence starts at 1', 'invalid-field', base_manifest(sequence=0))
    add('sequence-not-an-integer', 'plan', 'the sequence is an integer', 'invalid-field', base_manifest(sequence=17.5))
    add('sequence-a-string', 'plan', 'the sequence is a number', 'invalid-field', base_manifest(sequence='17'))
    add('integer-beyond-2-53', 'release', 'an integer past 2^53-1 cannot be canonicalized exactly', 'malformed',
        envelope=changed(plain, '"sequence":17', '"sequence":9007199254740992'))
    add('number-not-finite', 'release', 'a number too large to be one', 'malformed',
        envelope=changed(plain, '"sequence":17', '"sequence":1e400'))
    add('schema-version-2', 'release', 'another schema version', 'invalid-field', base_manifest(schemaVersion=2))
    add('type-not-a-string', 'release', 'a member of another type is a bad field', 'invalid-field',
        base_manifest(type=1))
    add('min-app-version-of-two-parts', 'open', 'minAppVersion is MAJOR.MINOR.PATCH', 'invalid-field',
        base_manifest(minAppVersion='1.0'))

    # The envelope.
    add('manifest-not-an-object', 'release', 'the manifest is an object', 'malformed',
        envelope=text({**signed(base_manifest()), 'manifest': []}))
    add('no-signatures', 'release', 'at least one signature', 'malformed',
        envelope=text({**signed(base_manifest()), 'signatures': []}))
    add('five-signatures', 'release', 'at most four signatures', 'malformed', envelope=text({
        'manifest': base_manifest(), 'signatures': [
            {'keyId': f'key-{i}', 'signature': signature(CURRENT, base_manifest())} for i in range(5)]}))
    add('repeated-key-id', 'release', 'a key signs once', 'malformed',
        envelope=text({**signed(base_manifest()), 'signatures': signed(base_manifest())['signatures'] * 2}))
    unpadded = signed(base_manifest())
    unpadded['signatures'][0]['signature'] = unpadded['signatures'][0]['signature'].rstrip('=')
    add('signature-not-canonical-base64', 'release', 'base64 without its padding', 'malformed', envelope=text(unpadded))
    add('byte-order-mark', 'release', 'no byte-order mark', 'malformed', envelope='\ufeff' + plain)
    add('lone-surrogate', 'release', 'an escape that is half a character', 'malformed',
        envelope=changed(plain, '"name":"EasyList"', '"name":"\\ud800"'))
    add('not-json', 'release', 'not JSON', 'malformed', envelope=plain[:-1])
    add('data-after-the-envelope', 'release', 'nothing follows the envelope', 'malformed', envelope=plain + '{}')
    add('not-a-number', 'release', 'NaN is not JSON', 'malformed',
        envelope=changed(plain, '"sequence":17', '"sequence":NaN'))
    add('envelope-of-64-kib', 'plan', 'the largest envelope (padded with spaces)', 'accept', envelope=plain,
        pad=um.MAX_ENVELOPE)
    add('envelope-over-64-kib', 'plan', 'one byte too large', 'malformed', envelope=plain, pad=um.MAX_ENVELOPE + 1)

    # With two faults, the first check in the plan's order answers.
    both = signed(base_manifest())
    both['manifest'] = base_manifest(comment='x')
    add('order-fields-before-signature', 'release', 'an unknown member and a signature that does not cover it',
        'unknown-field', envelope=text(both))
    late = signed(base_manifest())
    late['manifest'] = base_manifest(format=DESKTOP)
    add('order-signature-before-format', 'plan', 'tampered, and the wrong format', 'bad-signature', envelope=text(late))
    add('order-format-before-time', 'plan', 'the wrong format, expired', 'wrong-format', desktop,
        now='2027-02-01T00:00:00Z')
    add('order-type-before-format', 'open', 'the wrong type and the wrong format', 'wrong-target',
        base_manifest(type='crescent-update', format=DESKTOP))
    add('order-app-before-time', 'open', 'needs a newer app, expired', 'wrong-target',
        base_manifest(minAppVersion='2.0.0'), now='2027-02-01T00:00:00Z')
    add('order-time-before-sequence', 'plan', 'expired, and the sequence in use', 'expired',
        now='2027-02-01T00:00:00Z', currentSequence=17)
    add('order-sequence-before-files', 'plan', 'the sequence in use, and a wrong file', 'rollback',
        files={ads: {'size': 1, 'sha256': '0' * 64}}, currentSequence=17)
    add('order-size-before-sha256', 'release', 'both the size and the SHA-256 differ', 'size-mismatch',
        files={ads: {'size': 1, 'sha256': '0' * 64}})

    # Which key decides, and every pinned signature is verified.
    add('rotation-retired-key-sorts-first', 'plan', 'sorted by key id the retired signature comes first: any active one '
        'is enough', 'accept', signers=(RETIRED, CURRENT))
    add('unknown-key-sorts-first', 'release', 'sorted by key id an unknown signature comes first', 'accept',
        signers=(UNKNOWN_OLD, CURRENT))
    add('retired-then-unknown', 'release', 'neither is active', 'retired-key', signers=(RETIRED, UNKNOWN_OLD))
    add('unknown-then-retired', 'release', 'neither is active', 'retired-key', signers=(UNKNOWN_OLD, RETIRED))

    def forged_by(*signers, wrong):
        envelope = signed(base_manifest(), *signers)
        envelope['signatures'][signers.index(wrong)]['signature'] = signature(UNPINNED, base_manifest())
        return text(envelope)

    add('retired-signature-that-does-not-verify', 'release', 'a retired key is pinned too: its bad signature is not '
        'retired-key', 'bad-signature', envelope=forged_by(RETIRED, wrong=RETIRED))
    add('bad-retired-signature-before-a-good-one', 'release', 'a good signature does not make up for it',
        'bad-signature', envelope=forged_by(RETIRED, CURRENT, wrong=RETIRED))
    add('bad-retired-signature-after-a-good-one', 'release', 'nor does one that came first', 'bad-signature',
        envelope=forged_by(CURRENT, RETIRED, wrong=RETIRED))

    # The signature entries. Each comes with a good signature, which a lax verifier would accept.
    def with_signature(key_id, value=None):
        envelope = signed(base_manifest())
        envelope['signatures'].append({'keyId': key_id,
                                       'signature': signature(UNPINNED, base_manifest()) if value is None else value})
        return text(envelope)

    add('unknown-signature-is-not-judged', 'release', "an unknown key's signature is ignored, whatever it is",
        'accept', envelope=with_signature(UNPINNED, 'A' * 86 + '=='))
    add('key-id-of-64-characters', 'release', 'the longest key id', 'accept', envelope=with_signature('k' * 64))
    add('key-id-with-punctuation', 'release', 'dots, underscores and hyphens after the first character', 'accept',
        envelope=with_signature('0.a_b-c'))
    for name, key_id, why in (
            ('key-id-of-65-characters', 'k' * 65, 'too long'), ('key-id-empty', '', 'empty'),
            ('key-id-in-capitals', 'Other-Key', 'capitals'), ('key-id-starting-with-a-hyphen', '-key', 'a hyphen first'),
            ('key-id-starting-with-a-dot', '.key', 'a dot first'), ('key-id-with-a-space', 'a key', 'a space'),
            ('key-id-with-a-slash', 'a/key', 'a slash'), ('key-id-not-a-string', 7, 'a number')):
        add(name, 'release', 'a key id is [a-z0-9][a-z0-9._-]{0,63}: ' + why, 'malformed',
            envelope=with_signature(key_id))
    stray = signed(base_manifest())
    written = stray['signatures'][0]['signature']
    stray['signatures'][0]['signature'] = written[:85] + BASE64[BASE64.index(written[85]) + 1] + '=='
    add('signature-with-stray-bits', 'release', 'the bits left over in the last base64 character are not zero: the '
        'same bytes, not their canonical spelling', 'malformed', envelope=text(stray))
    add('signature-of-63-bytes', 'release', 'a signature is 64 bytes', 'malformed',
        envelope=with_signature(UNPINNED, base64.b64encode(bytes(63)).decode()))
    add('signature-with-a-newline', 'release', 'base64 holds no white space', 'malformed',
        envelope=with_signature(UNPINNED, 'A' * 43 + '\n' + 'A' * 43 + '=='))
    add('signatures-not-an-array', 'release', 'signatures is an array', 'malformed',
        envelope=text({'manifest': base_manifest(), 'signatures': {}}))
    add('signature-not-an-object', 'release', 'a signature is an object', 'malformed',
        envelope=text({**signed(base_manifest()), 'signatures': signed(base_manifest())['signatures'] + ['x']}))

    # Numbers. true is not 1; a number is read as an IEEE 754 double.
    add('schema-version-true', 'release', 'true is not the number 1', 'invalid-field',
        base_manifest(schemaVersion=True))
    add('sequence-true', 'release', 'true is not the number 1', 'invalid-field', base_manifest(sequence=True),
        currentSequence=0)
    add('size-true', 'release', 'true is not the number 1', 'invalid-field', base_manifest([entry(size=True)]),
        files={ads: {'size': 1, 'sha256': entry()['sha256']}})
    add('rule-count-true', 'release', 'true is not the number 1', 'invalid-field',
        base_manifest([entry(ruleCount=True)]))
    add('sequence-above-2-31', 'plan', 'a sequence is not a 32-bit number', 'accept', base_manifest(sequence=2 ** 31))
    add('sequence-of-2-53-minus-1', 'release', 'the largest sequence', 'accept',
        base_manifest(sequence=um.MAX_SAFE))
    add('size-of-2-31-minus-1', 'release', 'the largest size', 'accept', base_manifest([entry(size=um.MAX_SIZE)]))
    add('rule-count-of-2-31-minus-1', 'open', 'the largest rule count', 'accept',
        base_manifest([entry(ruleCount=um.MAX_SIZE)]))
    add('rule-count-above-2-31', 'open', 'a rule count is at most 2^31-1', 'invalid-field',
        base_manifest([entry(ruleCount=um.MAX_SIZE + 1)]))

    def respelled(manifest, *changes):
        envelope = text(signed(manifest))
        for old, new in changes:
            envelope = changed(envelope, old, new)
        return envelope

    size = entry()['size']
    add('numbers-that-round-to-integers', 'release', 'read as a double each is the integer that was signed', 'accept',
        envelope=respelled(base_manifest(),
                           ('"sequence":17,', '"sequence":17.000000000000000000001,'),
                           ('"schemaVersion":1,', '"schemaVersion":1.00000000000000000000001,'),
                           (f'"size":{size},', f'"size":{size}.000000000000000000001,'),
                           ('"ruleCount":1,', '"ruleCount":1.00000000000000000000001,')))
    largest = base_manifest(sequence=um.MAX_SAFE)
    add('rounds-to-the-largest-sequence', 'release', '9007199254740990.9999 is the double 2^53-1', 'accept', largest,
        envelope=respelled(largest, (f'"sequence":{um.MAX_SAFE},', '"sequence":9007199254740990.9999,')))
    beyond = base_manifest(sequence=float(2 ** 53))
    for name, spelled, why in (
            ('past-2-53-with-a-fraction', '9007199254740992.0', 'with a fraction'),
            ('past-2-53-with-an-exponent', '9.007199254740992e15', 'with an exponent'),
            ('rounds-past-2-53', '9007199254740991.5', 'that rounds up to 2^53')):
        add(name, 'release', f'beyond 2^53-1 {why}: not malformed, as an integer literal is, but outside the field\'s '
            'range', 'invalid-field', beyond,
            envelope=respelled(beyond, (f'"sequence":{2 ** 53},', f'"sequence":{spelled},')))
    add('integer-beyond-2-53-in-an-unknown-member', 'release', 'such an integer literal is malformed wherever it is',
        'malformed', envelope=plain[:-1] + ',"x":9007199254740993}')

    # Strings, hashes and sources.
    def sourced(**changes):
        return base_manifest([entry(sources=[{'name': 'EasyList', 'licence': 'CC-BY-SA-4.0',
                                              'url': 'https://easylist.to/', **changes}])])

    add('string-with-backslash', 'plan', 'no quote or backslash in a string', 'invalid-field',
        sourced(licence='CC\\BY'))
    add('string-with-delete', 'plan', 'DEL (U+007F) is not printable', 'invalid-field', sourced(name='EasyList\x7f'))
    add('source-licence-empty', 'open', 'a source without a licence', 'invalid-field', sourced(licence=''))
    digest = entry()['sha256']
    for name, value, why in (('sha256-of-63-digits', digest[:63], 'one short'),
                             ('sha256-of-65-digits', digest + '0', 'one too many'), ('sha256-empty', '', 'none')):
        add(name, 'release', 'a SHA-256 is 64 hex digits: ' + why, 'invalid-field',
            base_manifest([entry(sha256=value)]))

    # Addresses: any https address of the update manifest's shape.
    start = 'https://a.example/'
    for name, address, why in (
            ('url-on-another-host', 'https://lists.example.org/ads.json', 'any host'),
            ('url-with-a-port', 'https://a-b.1.example:8443/ads.json', 'a port, and hyphens and digits in the host'),
            ('url-with-every-path-character', start + "Az09-._~/?=&+%20:@!$'()*,;", 'every character a path may hold'),
            ('url-of-2048-characters', start + 'a' * (2048 - len(start)), 'the longest')):
        add(name, 'plan', why, 'accept', base_manifest([entry(url=address)]))
    for name, address, why in (
            ('url-scheme-in-capitals', 'HTTPS://a.example/x', 'the scheme is lowercase'),
            ('url-with-one-slash', 'https:/a.example/x', 'https://'),
            ('url-without-a-scheme', '//a.example/x', 'https://'),
            ('url-after-a-space', ' https://a.example/x', 'nothing before the scheme'),
            ('url-without-a-host', 'https:///x', 'a host'),
            ('url-host-in-capitals', 'https://A.example/x', 'a lowercase host'),
            ('url-host-without-a-dot', 'https://localhost/x', 'a host with a dot'),
            ('url-host-label-starting-with-a-hyphen', 'https://-a.example/x', 'a label starts with no hyphen'),
            ('url-host-label-ending-with-a-hyphen', 'https://a-.example/x', 'a label ends with no hyphen'),
            ('url-host-with-an-empty-label', 'https://a..example/x', 'no empty label'),
            ('url-host-ending-in-a-dot', 'https://a.example./x', 'no final dot'),
            ('url-host-with-an-underscore', 'https://a_b.example/x', 'no underscore'),
            ('url-with-a-user', 'https://name@a.example/x', 'no credentials'),
            ('url-with-a-user-and-a-word', 'https://name:word@a.example/x', 'no credentials'),
            ('url-with-port-zero', 'https://a.example:0/x', 'a port starts with 1 to 9'),
            ('url-with-a-port-starting-with-zero', 'https://a.example:0443/x', 'a port starts with 1 to 9'),
            ('url-with-a-port-of-six-digits', 'https://a.example:123456/x', 'at most five digits'),
            ('url-with-an-empty-port', 'https://a.example:/x', 'a colon needs a port'),
            ('url-with-a-port-that-is-no-number', 'https://a.example:44x/x', 'digits'),
            ('url-without-a-path', 'https://a.example', 'a path'),
            ('url-with-a-query-and-no-path', 'https://a.example?x=1', 'a path'),
            ('url-with-a-fragment', start + 'x#y', 'no fragment'),
            ('url-with-a-space', start + 'a b', 'no space'),
            ('url-with-a-less-than-sign', start + '<', 'not a path character'),
            ('url-with-a-greater-than-sign', start + '>', 'not a path character'),
            ('url-with-a-square-bracket', start + '[', 'not a path character'),
            ('url-with-a-brace', start + '{', 'not a path character'),
            ('url-with-a-pipe', start + '|', 'not a path character'),
            ('url-with-a-caret', start + '^', 'not a path character'),
            ('url-with-a-backquote', start + '`', 'not a path character'),
            ('url-of-2049-characters', start + 'a' * (2049 - len(start)), 'one too long')):
        add(name, 'release', 'an https URL: ' + why, 'invalid-field', base_manifest([entry(url=address)]))
    for name, address, why in (('source-url-not-https', 'http://easylist.to/', 'https'),
                               ('source-url-with-a-user', 'https://name@easylist.to/', 'no credentials'),
                               ('source-url-without-a-path', 'https://easylist.to', 'a path')):
        add(name, 'release', "a source's address follows the same rule: " + why, 'invalid-field', sourced(url=address))

    # Times.
    for name, issued, expires, now, why in (
            ('hour-24', '2026-12-08T24:00:00Z', '2027-01-07T00:00:00Z', NOW, 'there is no hour 24'),
            ('minute-60', '2026-12-08T00:60:00Z', '2027-01-07T00:00:00Z', NOW, 'there is no minute 60'),
            ('leap-second', '2026-12-08T00:00:00Z', '2026-12-31T23:59:60Z', NOW, 'a leap second is not a time here'),
            ('month-13', '2026-13-01T00:00:00Z', '2027-01-15T00:00:00Z', '2027-01-02T00:00:00Z', 'there is no month 13'),
            ('day-zero', '2026-12-00T00:00:00Z', '2027-01-07T00:00:00Z', NOW, 'there is no day 0'),
            ('year-before-2020', '2019-12-31T00:00:00Z', '2020-02-10T00:00:00Z', '2020-01-15T00:00:00Z',
             'years start at 2020'),
            ('time-in-lowercase', '2026-12-08t00:00:00z', '2027-01-07T00:00:00Z', NOW, 'T and Z are capitals')):
        add(name, 'release', why, 'invalid-field', base_manifest(issuedAt=issued, expiresAt=expires), now=now)

    # minAppVersion and the app's version.
    for name, minimum, why in (
            ('min-app-version-with-a-leading-zero', '01.0.0', 'no leading zero'),
            ('min-app-version-with-a-zero-before-a-digit', '1.00.0', 'no leading zero'),
            ('min-app-version-of-four-parts', '1.0.0.0', 'three parts'),
            ('min-app-version-of-six-digits', '100000.0.0', 'at most five digits a part')):
        add(name, 'open', 'minAppVersion is MAJOR.MINOR.PATCH: ' + why, 'invalid-field',
            base_manifest(minAppVersion=minimum))
    add('min-app-version-of-five-digits', 'open', 'a valid version, above the app', 'wrong-target',
        base_manifest(minAppVersion='99999.0.0'))
    add('min-app-version-of-zeros', 'open', 'zero is a part', 'accept', base_manifest(minAppVersion='0.0.0'))
    add('app-version-of-one-part', 'open', 'an app "2" is 2.0.0', 'accept', appVersion='2')
    add('app-version-of-four-parts', 'open', 'a fourth part is read', 'accept', appVersion='1.0.0.5')
    add('app-version-of-four-parts-below', 'open', '0.9.9.9 is below 1.0.0', 'wrong-target', appVersion='0.9.9.9')
    for name, version, why in (
            ('app-version-of-five-parts', '2.0.0.0.0', 'five parts'), ('app-version-empty', '', 'nothing'),
            ('app-version-with-a-suffix', '2.0-beta', 'a suffix'), ('app-version-with-a-prefix', 'v2.0', 'a prefix'),
            ('app-version-with-an-empty-part', '2..0', 'an empty part'),
            ('app-version-ending-in-a-dot', '2.0.', 'a final dot'), ('app-version-with-a-space', '2.0 ', 'a space'),
            ('app-version-in-other-digits', '\u0662.0', 'digits that are not 0 to 9'),
            ('app-version-of-ten-digits', '1000000000', 'a part of more than nine digits')):
        add(name, 'open', 'an app version that cannot be read satisfies no minAppVersion: ' + why, 'wrong-target',
            appVersion=version)

    # Repeated members and nesting.
    add('duplicate-envelope-member', 'release', 'an envelope member appears twice', 'malformed',
        envelope=plain[:-1] + ',"signatures":[]}')
    add('duplicate-source-field', 'release', 'a member of a source appears twice', 'malformed',
        envelope=changed(plain, '"licence":"CC-BY-SA-4.0",', '"licence":"CC-BY-SA-4.0","licence":"CC-BY-SA-4.0",'))
    add('duplicate-signature-field', 'release', 'a member of a signature appears twice', 'malformed',
        envelope=changed(plain, f'"keyId":"{CURRENT}",', f'"keyId":"{CURRENT}","keyId":"{CURRENT}",'))
    add('duplicate-member-spelled-with-an-escape', 'release', 'the same name, one letter escaped', 'malformed',
        envelope=changed(plain, '"format":"wkcontentrulelist-1",',
                         '"format":"wkcontentrulelist-1","form\\u0061t":"wkcontentrulelist-1",'))
    for name, depth, inner, result, why in (
            ('nesting-of-64', 64, '', 'unknown-field', 'an array 64 deep is read'),
            ('nesting-of-65', 65, '', 'malformed', 'an array 65 deep is not'),
            ('nesting-of-65-ending-in-a-number', 64, '1', 'malformed', 'nor is any value 65 deep')):
        add(name, 'open', f'the top-level value is at depth 0: {why}', result,
            envelope=plain[:-1] + ',"x":' + '[' * depth + inner + ']' * depth + '}')

    # Which of two faults is named: the envelope and its signatures, then the members of every object, then any value.
    authored = {'name': 'EasyList', 'url': 'https://easylist.to/', 'author': 'x'}
    add('unknown-before-missing', 'plan', 'one member unknown, one missing', 'unknown-field',
        {**without(base_manifest(), 'minAppVersion'), 'rollout': 1})
    add('unknown-before-missing-in-a-list', 'plan', 'one member unknown, one missing', 'unknown-field',
        base_manifest([{**without(entry(), 'ruleCount'), 'delta': 'x'}]))
    add('unknown-before-missing-in-a-source', 'plan', 'one member unknown, one missing', 'unknown-field',
        base_manifest([entry(sources=[authored])]))
    add('unknown-before-missing-in-the-envelope', 'release', 'one member unknown, one missing', 'unknown-field',
        envelope=text({'manifest': base_manifest(), 'comment': 'x'}))
    add('unknown-before-missing-in-a-signature', 'release', 'one member unknown, one missing', 'unknown-field',
        envelope=text({'manifest': base_manifest(), 'signatures': [{'keyId': CURRENT, 'algorithm': 'ed25519'}]}))
    add('the-manifests-members-before-a-lists', 'plan', 'the manifest lacks a member and a list has an unknown one',
        'missing-field', without(base_manifest([entry(delta='x')]), 'minAppVersion'))
    add('a-lists-members-before-the-next-lists', 'plan', 'the first list lacks a member and the second has an unknown '
        'one', 'missing-field', base_manifest([without(entry(), 'ruleCount'), entry('trackers', delta='x')]))
    add('a-lists-sources-before-the-next-list', 'plan', "the first list's source has an unknown member and the second "
        'list lacks one', 'unknown-field', base_manifest([
            entry(sources=[{**authored, 'licence': 'CC-BY-SA-4.0'}]), without(entry('trackers'), 'ruleCount')]))
    add('members-before-values', 'plan', "a bad sequence, and an unknown member in the second list's source",
        'unknown-field', base_manifest([entry(), entry('trackers', sources=[{**authored, 'licence': 'x'}])],
                                       sequence='17'))
    add('members-before-a-lists-values', 'plan', 'a bad name in the first list, a member missing in the second',
        'missing-field', base_manifest([entry(name='annoyances'), without(entry('trackers'), 'ruleCount')]))
    add('members-before-the-string-rule', 'plan', 'a string that is not ASCII, and a member missing in the second list',
        'missing-field', base_manifest([entry(url=start + '\u00e9'), without(entry('trackers'), 'ruleCount')]))
    faulty = signed(base_manifest())
    faulty['manifest'] = base_manifest(comment='x')
    faulty['signatures'][0]['keyId'] = 'Bad'
    add('signatures-before-the-manifest', 'release', 'a bad key id, and an unknown member in the manifest', 'malformed',
        envelope=text(faulty))
    add('envelope-members-before-signatures', 'release', 'an unknown envelope member, and no signature',
        'unknown-field', envelope=text({**signed(base_manifest()), 'signatures': [], 'comment': 'x'}))

    def choose(name, basis, why, bundled, downloaded, in_use, delete, app_version='1.0.0'):
        selection.append({'name': name, 'basis': basis, 'why': why, 'format': bundled['format'],
                          'appVersion': app_version, 'bundled': text(bundled),
                          'downloaded': None if downloaded is None else text(signed(downloaded)),
                          'inUse': in_use, 'deleteDownloaded': delete})

    bundled = base_manifest()
    newer = base_manifest(sequence=18)
    older = base_manifest(sequence=16)
    choose('no-download', 'plan', 'only the bundled list', bundled, None, 'bundled', False)
    choose('download-newer', 'plan', 'the higher sequence wins', bundled, newer, 'downloaded', False)
    choose('tie-with-the-bundled-list', 'plan', 'a tie goes to the bundled list; the plan deletes only an older '
           'download', bundled, bundled, 'bundled', False)
    choose('bundled-newer-than-the-download', 'plan', 'an app update brought newer lists: the download is deleted',
           bundled, older, 'bundled', True)
    choose('download-needs-a-newer-app', 'plan', 'ignored (kept: the plan deletes only an older download)', bundled,
           base_manifest(sequence=18, minAppVersion='1.1.0'), 'bundled', False)
    choose('older-download-needs-a-newer-app', 'open', 'ignored, and older, so deleted', bundled,
           base_manifest(sequence=16, minAppVersion='1.1.0'), 'bundled', True)
    choose('download-newer-but-expired', 'plan', 'expiry is a soft failure: the last good list stays in use', bundled,
           base_manifest(sequence=18, issuedAt='2026-11-01T00:00:00Z', expiresAt='2026-12-01T00:00:00Z'),
           'downloaded', False)
    choose('download-of-another-format', 'open', "a download of the computer's format on the phone is ignored, "
           'however high its sequence', bundled, base_manifest(sequence=99, format=DESKTOP), 'bundled', False)
    choose('older-download-of-another-format', 'open', 'sequences count per format, so this one is not older', bundled,
           base_manifest(sequence=16, format=DESKTOP), 'bundled', False)
    choose('bundled-is-not-judged', 'plan', 'the bundled manifest is not verified: no signature, 12 months of '
           'validity and a newer app change nothing',
           base_manifest(issuedAt='2026-06-01T00:00:00Z', expiresAt='2027-06-01T00:00:00Z', minAppVersion='9.0.0'),
           None, 'bundled', False)
    expired = base_manifest(issuedAt='2026-06-01T00:00:00Z', expiresAt='2026-07-01T00:00:00Z')
    choose('download-older-than-an-expired-bundled-list', 'plan', 'the bundled list does not expire', expired, older,
           'bundled', True)
    choose('download-newer-than-an-expired-bundled-list', 'plan', 'the higher sequence wins', expired, newer,
           'downloaded', False)
    choose('bundled-rules-above-the-updates-limit', 'plan', "the computer's bundled rules are static ones: the 30000 "
           'limit is for downloads',
           base_manifest([entry('ads', DESKTOP, ruleCount=123188)], format=DESKTOP),
           base_manifest(sequence=18, format=DESKTOP), 'downloaded', False)
    choose('download-for-a-newer-app-by-number', 'open', '1.9.0 is below 1.10.0', bundled,
           base_manifest(sequence=18, minAppVersion='1.10.0'), 'bundled', False, '1.9.0')
    choose('download-for-an-older-app-by-number', 'open', '1.10.0 is above 1.9.0', bundled,
           base_manifest(sequence=18, minAppVersion='1.9.0'), 'downloaded', False, '1.10.0')
    choose('download-for-a-four-part-app-version', 'open', '1.1.0.7 is at least 1.1.0', bundled,
           base_manifest(sequence=18, minAppVersion='1.1.0'), 'downloaded', False, '1.1.0.7')
    choose('unreadable-app-version-ignores-the-download', 'open', 'it satisfies no minAppVersion', bundled, newer,
           'bundled', False, '2.0-beta')
    choose('download-with-a-sequence-above-2-31', 'plan', 'a sequence is not a 32-bit number', bundled,
           base_manifest(sequence=2 ** 31 + 5), 'downloaded', False)
    choose('download-older-by-one-above-2-31', 'plan', 'a sequence is not a 32-bit number',
           base_manifest(sequence=2 ** 31 + 5), base_manifest(sequence=2 ** 31 + 4), 'bundled', True)

    return {
        'comment': 'Conformance vectors for Crescent filter-list manifests (docs/plans/filter-list-updates.md). '
                   'THROWAWAY TEST KEYS: every keyId begins "test-only-", their private halves were never written to a '
                   'file and are gone, and no key here may ever be pinned in an app or in release/*-signing-keys.json. '
                   'For each case, verify the UTF-8 bytes of `envelope` (appending spaces until they are '
                   '`padEnvelopeTo` bytes long, when given) against `keys`, for a device that takes `context.format`, '
                   'has app version `context.appVersion`, uses lists of sequence `context.currentSequence`, at '
                   '`context.now`, with the downloaded files `context.files` (URL to size and SHA-256; null: not '
                   'downloaded yet, so the files are not judged). The answer is `result`: "accept" or the reason code. '
                   'A number is read as an IEEE 754 double. For each `selection` case, `bundled` is the manifest object '
                   'the app ships for its own lists: it is not signed or verified and does not expire, so read only its '
                   '`format` and `sequence`. `downloaded` is null or the envelope of a download the device accepted '
                   'earlier, which may be of another format than the device\'s: the choice must refuse that one, however '
                   'it was read. Say which lists the device uses and whether it deletes the download. `basis` says where '
                   'a rule comes from: "plan" (the plan itself, the owner\'s answers included), "release" (the update '
                   'manifest rules the plan takes over, '
                   'docs/releases.md) or "open" (the plan is silent; the choice made is described in `why` and awaits '
                   'the owner). The plan also names the codes compile-failed, which the installer reports, and stale, '
                   'for which it gives no condition: no case here answers either. Write again: python3 -B '
                   'tests/filter_list_manifest_test.py --write-vectors.',
        'testOnly': True,
        'keys': keys,
        'payloads': {url(list_format, name): payload.decode()
                     for (list_format, name), payload in PAYLOADS.items()},
        'cases': cases,
        'selection': selection,
    }


def shape(vectors):
    """The vectors without what a new set of keys changes: the signatures and the public keys."""
    dumped = json.dumps(vectors, sort_keys=True)
    dumped = re.sub(r'(?<![A-Za-z0-9+/])[A-Za-z0-9+/]{86}(?![A-Za-z0-9+/])', '<signature>', dumped)
    return json.loads(re.sub(r'(?<![A-Za-z0-9+/])[A-Za-z0-9+/]{43}=', '<public key>', dumped))


def refused_keys_header():
    """native/core/filter_list/refused_keys.h: the public keys load_keys refuses, for the C++ loader."""
    def array(name, keys):
        lines = ''.join(f'    "{base64.b64encode(key).decode()}",\n' for key in sorted(keys))
        return f'inline constexpr std::string_view {name}[] = {{\n{lines}}};\n'

    published = {key for key in release_verify.published_test_keys() if len(key) == 32}
    update = {entry['publicKey'] for entry in um.load_keys(release_verify.UPDATE_KEYS).values()}
    return ('// Copyright 2026 Crescent Authors. MIT License.\n'
            '// Public keys a filter-list key file may not pin, in canonical base64. Written by\n'
            '// `python3 -B tests/filter_list_manifest_test.py --write-refused-keys` (and --write-vectors): do not edit it by\n'
            '// hand. A test holds it to the vectors and to release/update-signing-keys.json.\n'
            '#pragma once\n\n#include <string_view>\n\nnamespace crescent::filter_list {\n\n'
            '// Published in the conformance vectors of this format or of the update manifest: refused except in tests.\n'
            + array('kTestPublicKeys', published) +
            '// The app-update keys: they never sign lists.\n'
            + array('kAppUpdatePublicKeys', update) +
            '\n}  // namespace crescent::filter_list\n')


def vector_keys(data):
    return flm.load_keys(data['keys'], allow_test_keys=True)


def answer(case, keys, ed):
    context = case['context']
    envelope = case['envelope'].encode()
    envelope += b' ' * max(0, case.get('padEnvelopeTo', 0) - len(envelope))
    try:
        flm.verify(envelope, keys, device_format=context['format'], now=context['now'],
                   app_version=context['appVersion'], current_sequence=context['currentSequence'],
                   files=context['files'], ed25519=ed)
        return 'accept'
    except flm.Rejected as error:
        return error.reason


def choice(case, keys, ed):
    downloaded = None
    if case['downloaded'] is not None:
        # A stored download is read as what it is: refusing one of another format is the choice's part.
        its_format = json.loads(case['downloaded'])['manifest']['format']
        downloaded = flm.read(case['downloaded'].encode(), keys, device_format=its_format, ed25519=ed)['manifest']
    return flm.select(flm.read_bundled(case['bundled'].encode()), downloaded, case['appVersion'])


@NEEDS_BACKEND
class Vectors(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(VECTORS.read_text())

    def test_the_committed_vectors_are_what_the_format_produces(self):
        self.assertEqual(shape(self.data), shape(build_vectors(um.backend())))

    def test_new_vectors_use_new_keys(self):
        fresh = build_vectors(um.backend())
        self.assertFalse({k['publicKey'] for k in fresh['keys']['keys']}
                         & {k['publicKey'] for k in self.data['keys']['keys']})
        self.assertEqual({answer(case, vector_keys(fresh), um.backend()) == case['result'] for case in fresh['cases']},
                         {True})

    def test_every_vector_gives_its_result_on_every_backend(self):
        keys = vector_keys(self.data)
        for name in BACKENDS:
            ed, ran = um.Ed25519(name), 0
            for case in self.data['cases']:
                with self.subTest(backend=name, case=case['name']):
                    self.assertEqual(answer(case, keys, ed), case['result'], case['why'])
                ran += 1
            for case in self.data['selection']:
                with self.subTest(backend=name, selection=case['name']):
                    self.assertEqual(choice(case, keys, ed),
                                     {'inUse': case['inUse'], 'deleteDownloaded': case['deleteDownloaded']}, case['why'])
                ran += 1
            self.assertEqual(ran, len(self.data['cases']) + len(self.data['selection']))

    def test_the_cases_the_plan_asks_for_are_there(self):
        names = [case['name'] for case in self.data['cases']]
        chosen = [case['name'] for case in self.data['selection']]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(len(chosen), len(set(chosen)))
        self.assertEqual([name for name in PLANNED if name not in names], [])
        self.assertEqual([name for name in PLANNED_SELECTION if name not in chosen], [])
        self.assertGreaterEqual(len(names), 223)
        self.assertGreaterEqual(len(chosen), 19)
        self.assertEqual({case['basis'] for case in self.data['cases'] + self.data['selection']},
                         {'plan', 'release', 'open'})

    def test_every_reason_the_verifier_has_is_answered_somewhere(self):
        self.assertEqual({case['result'] for case in self.data['cases']},
                         {'accept', 'malformed', 'unknown-field', 'missing-field', 'invalid-field', 'bad-signature',
                          'retired-key', 'untrusted-key', 'wrong-target', 'wrong-format', 'not-yet-valid', 'expired',
                          'rollback', 'size-mismatch', 'sha256-mismatch'})

    def test_the_valid_vector_spells_out_its_bytes(self):
        valid = next(case for case in self.data['cases'] if case['name'] == 'valid')
        manifest = json.loads(valid['envelope'])['manifest']

        def fixed(value, orders):
            """The fixed member order the plan asks a verifier to write, level by level."""
            if isinstance(value, list):
                return '[' + ','.join(fixed(item, orders) for item in value) + ']'
            if isinstance(value, dict):
                self.assertEqual(sorted(value), list(orders[0]))
                return '{' + ','.join(f'"{key}":' + fixed(value[key], orders[1:]) for key in orders[0]) + '}'
            return json.dumps(value)

        written = fixed(manifest, [flm.FIELDS, flm.LIST_FIELDS, flm.SOURCE_FIELDS])
        self.assertEqual(valid['canonicalManifest'], written)
        public = base64.b64decode(next(key for key in self.data['keys']['keys'] if key['keyId'] == CURRENT)['publicKey'])
        self.assertTrue(um.backend().verify(public, written.encode(), base64.b64decode(valid['signature'])))

    def test_the_payloads_are_what_the_valid_manifests_name(self):
        found = 0
        for case in self.data['cases']:
            if case['name'] not in ('valid', 'valid-desktop'):
                continue
            for item in json.loads(case['envelope'])['manifest']['lists']:
                payload = self.data['payloads'][item['url']].encode()
                self.assertEqual((len(payload), hashlib.sha256(payload).hexdigest()), (item['size'], item['sha256']))
                self.assertEqual(len(json.loads(payload)), item['ruleCount'])
                found += 1
        self.assertEqual(found, 4)


@NEEDS_BACKEND
class TestKeysArePinnedNowhere(unittest.TestCase):
    def setUp(self):
        self.data = json.loads(VECTORS.read_text())

    def pinned(self, public, key_id='crescent-lists-1'):
        return {'schemaVersion': 1, 'keys': [{'keyId': key_id, 'publicKey': public, 'status': 'active'}]}

    def test_the_vectors_say_what_they_are_and_hold_no_private_key(self):
        self.assertIs(self.data['testOnly'], True)
        self.assertTrue(all(key['keyId'].startswith(flm.TEST_KEY_PREFIX) for key in self.data['keys']['keys']))
        committed = VECTORS.read_text()
        for word in ('PRIVATE', 'privateKey', 'testSeeds', 'secretKey'):
            self.assertNotIn(word, committed)

    def test_a_vector_key_is_refused_as_a_list_key_under_any_name(self):
        with self.assertRaisesRegex(ValueError, 'test key'):
            flm.load_keys(self.data['keys'])
        for key in self.data['keys']['keys']:
            with self.subTest(key['keyId']), self.assertRaisesRegex(ValueError, 'test key'):
                flm.load_keys(self.pinned(key['publicKey']))

    def test_a_test_only_id_is_refused_whatever_the_key(self):
        public = base64.b64encode(um.backend().public_key(um.backend().generate())).decode()
        with self.assertRaisesRegex(ValueError, 'test key'):
            flm.load_keys(self.pinned(public, 'test-only-anything'))
        self.assertEqual(list(flm.load_keys(self.pinned(public))), ['crescent-lists-1'])

    def test_a_vector_key_is_refused_as_an_update_key_too(self):
        for key in self.data['keys']['keys']:
            with self.subTest(key['keyId']), self.assertRaisesRegex(ValueError, 'published test key'):
                release_verify.refuse_test_keys(um.load_keys(self.pinned(key['publicKey'])))

    def test_the_update_vectors_keys_are_refused_as_list_keys(self):
        update = json.loads((ROOT / 'tests/fixtures/update-manifest-vectors.json').read_text())
        for key in update['keys']['keys']:
            with self.subTest(key['keyId']), self.assertRaisesRegex(ValueError, 'test key'):
                flm.load_keys(self.pinned(key['publicKey']))

    def test_the_cpp_loader_refuses_what_this_one_does(self):
        header = REFUSED.read_text()
        self.assertEqual(header, refused_keys_header(),
                         'Write it again: python3 -B tests/filter_list_manifest_test.py --write-refused-keys')
        update = json.loads((ROOT / 'tests/fixtures/update-manifest-vectors.json').read_text())
        for key in self.data['keys']['keys'] + update['keys']['keys']:
            self.assertIn(f'"{key["publicKey"]}"', header.split('kAppUpdatePublicKeys')[0])
        for key in json.loads(release_verify.UPDATE_KEYS.read_text())['keys']:
            self.assertIn(f'"{key["publicKey"]}"', header.split('kAppUpdatePublicKeys')[1])

    def test_the_app_update_key_never_signs_lists(self):
        for key in json.loads(release_verify.UPDATE_KEYS.read_text())['keys']:
            for allow in (False, True):
                with self.assertRaisesRegex(ValueError, 'app-update key'):
                    flm.load_keys(self.pinned(key['publicKey']), allow_test_keys=allow)

    def test_the_repositorys_list_keys_are_fit_to_pin(self):
        if flm.KEYS.exists():  # the owner commits it once the real key exists
            flm.load_keys(flm.KEYS)
        else:
            with self.assertRaises(OSError):
                flm.load_keys(flm.KEYS)


@NEEDS_BACKEND
class Rules(unittest.TestCase):
    def setUp(self):
        self.ed = um.backend()
        self.private = self.ed.generate()
        self.keys = flm.load_keys({'schemaVersion': 1, 'keys': [{
            'keyId': 'a', 'status': 'active',
            'publicKey': base64.b64encode(self.ed.public_key(self.private)).decode()}]})

    def envelope(self, manifest=None):
        return um.dumps(flm.sign_envelope({'manifest': manifest or base_manifest(), 'signatures': []}, 'a',
                                          self.private, self.keys, self.ed))

    def reason(self, data, **changes):
        arguments = dict(device_format=PHONE, now=NOW, app_version='1.0.0', current_sequence=16, ed25519=self.ed)
        arguments.update(changes)
        try:
            flm.verify(data, self.keys, **arguments)
            return 'accept'
        except flm.Rejected as error:
            return error.reason

    def test_a_device_names_its_version_and_sequence(self):
        for missing in ({'app_version': None}, {'current_sequence': None}):
            with self.assertRaises(ValueError):
                self.reason(self.envelope(), **missing)
        self.assertEqual(self.reason(self.envelope(), app_version=None, current_sequence=None, staging=True), 'accept')
        self.assertEqual(self.reason(self.envelope(), current_sequence=17, staging=True), 'rollback')
        with self.assertRaises(ValueError):
            self.reason(self.envelope(), device_format='other-format-1')

    def test_an_app_version_that_cannot_be_read_satisfies_nothing(self):
        for version in ('', '1.0-beta', 'v1', '1.0.0.0.0', '\u0661.0', None):
            self.assertFalse(flm.new_enough(version, '0.0.0'), version)
        self.assertTrue(flm.new_enough('1.0.0.5', '1.0.0'))
        self.assertEqual(self.reason(self.envelope(), app_version='one'), 'wrong-target')

    def test_integers_come_back_as_integers(self):
        spelled = self.envelope().replace(b'"sequence":17', b'"sequence":17.0')
        result = flm.verify(spelled, self.keys, device_format=PHONE, now=NOW, app_version='1.0', current_sequence=0,
                            ed25519=self.ed)
        self.assertEqual((type(result['manifest']['sequence']), result['keyId']), (int, 'a'))

    def test_hostile_json_is_malformed_never_a_crash(self):
        for data in (b'[' * 60000, b'{"manifest":' + b'[' * 200 + b']' * 200 + b',"signatures":[]}', b'"\xff"',
                     b'{"a":' * 5000 + b'1' + b'}' * 5000, b'1' * 5000, '\ud800', b''):
            with self.subTest(data[:20]):
                self.assertEqual(self.reason(data), 'malformed')

    def test_a_bundled_manifest_is_read_not_verified(self):
        self.assertEqual(flm.read_bundled(text(base_manifest())), {'format': PHONE, 'sequence': 17})
        self.assertEqual(flm.read_bundled(b'{"format":"x","sequence":4.0,"other":true}'),
                         {'format': 'x', 'sequence': 4})
        for data in ('{}', '[]', 'not json', '{"format":1,"sequence":1}', '{"format":"x"}', '{"sequence":1}',
                     '{"format":"x","sequence":0}', '{"format":"x","sequence":true}', '{"format":"x","sequence":1.5}',
                     '{"format":"x","sequence":"1"}', '{"format":"x","sequence":9007199254740992.0}',
                     '{"format":"x","format":"x","sequence":1}', '[' * 100000, b'\xff'):
            with self.subTest(data[:40]), self.assertRaises(ValueError):
                flm.read_bundled(data)

    def test_nesting_is_limited_to_64(self):
        for depth, reason in ((64, 'unknown-field'), (65, 'malformed')):
            with self.subTest(depth):
                self.assertEqual(self.reason(b'{"x":' + b'[' * depth + b']' * depth + b'}'), reason)

    def test_files_are_read_from_disk(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'ads.json'
            path.write_bytes(PAYLOADS[(PHONE, 'ads')])
            files = {url(PHONE, 'ads'): path}
            self.assertEqual(self.reason(self.envelope(), files=files), 'accept')
            path.write_bytes(PAYLOADS[(PHONE, 'ads')][:-1] + b'?')
            self.assertEqual(self.reason(self.envelope(), files=files), 'sha256-mismatch')
            path.write_bytes(PAYLOADS[(PHONE, 'ads')] + b'x')
            self.assertEqual(self.reason(self.envelope(), files=files), 'size-mismatch')

    def test_a_download_of_another_format_is_ignored(self):
        self.assertEqual(flm.select(base_manifest(), base_manifest(format=DESKTOP, sequence=99), '1.0.0'),
                         {'inUse': 'bundled', 'deleteDownloaded': False})

    def test_the_list_key_signs_only_list_manifests(self):
        for changes in ({'type': 'crescent-update'}, {'format': 'other-format-1'}):
            with self.subTest(changes), self.assertRaisesRegex(ValueError, 'signs only'):
                self.envelope(base_manifest(**changes))
        with self.assertRaises(flm.Rejected):
            self.envelope({**base_manifest(), 'product': 'Crescent Browser'})
        with self.assertRaisesRegex(ValueError, 'not the pinned key'):
            flm.sign_envelope({'manifest': base_manifest(), 'signatures': []}, 'a', self.ed.generate(), self.keys,
                              self.ed)

    def test_an_update_manifest_is_not_a_list_manifest(self):
        update = {'schemaVersion': 1, 'product': 'Crescent Browser'}
        envelope = {'manifest': update, 'signatures': json.loads(self.envelope())['signatures']}
        self.assertEqual(self.reason(json.dumps(envelope).encode()), 'unknown-field')

    def test_a_rule_list_gives_its_own_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'ads.json'
            path.write_text('[{"a": 1}, {"a": 2}]')
            made = flm.list_entry('ads', path, url(PHONE, 'ads'), entry()['sources'])
            self.assertEqual((made['ruleCount'], made['size']), (2, path.stat().st_size))
            path.write_text('{"rules": []}')
            with self.assertRaisesRegex(ValueError, 'JSON array'):
                flm.list_entry('ads', path, url(PHONE, 'ads'), [])
            with self.assertRaisesRegex(ValueError, 'Not a file'):
                flm.list_entry('ads', Path(tmp) / 'absent.json', url(PHONE, 'ads'), [])


@NEEDS_BACKEND
class CommandLine(unittest.TestCase):
    """Throwaway keys in a temporary folder, deleted with it."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        made = []
        for key_id in ('k1', 'k2'):
            result = self.run_python(ROOT / 'tools/release/update_manifest.py', 'keygen', '--output',
                                     self.root / f'{key_id}.pem', '--key-id', key_id)
            self.assertEqual(result.returncode, 0, result.stderr)
            made.append(json.loads(result.stdout))
        self.keys = self.root / 'keys.json'
        self.keys.write_text(json.dumps({'schemaVersion': 1, 'keys': made}))
        (self.root / 'ads.json').write_bytes(PAYLOADS[(PHONE, 'ads')])
        self.spec = self.root / 'lists.json'
        self.spec.write_text(json.dumps({'lists': [{'name': 'ads', 'file': 'ads.json', 'url': url(PHONE, 'ads'),
                                                    'sources': entry()['sources']}]}))
        self.out = self.root / 'manifest.json'

    def tearDown(self):
        self.temp.cleanup()

    def run_python(self, tool, *args):
        return subprocess.run([sys.executable, '-B', str(tool), *map(str, args)], capture_output=True, text=True)

    def create(self, *extra):
        return self.run_python(TOOL, 'create', '--format', PHONE, '--sequence', 17, '--min-app-version', '1.0.0',
                               '--lists', self.spec, '--issued-at', '2026-12-08T00:00:00Z', '--key-id', 'k1',
                               '--private-key', self.root / 'k1.pem', '--keys', self.keys, '--output', self.out, *extra)

    def check(self, *args):
        return self.run_python(TOOL, 'verify', self.out, '--keys', self.keys, '--format', PHONE, *args)

    def test_create_sign_verify(self):
        result = self.create()
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads(self.out.read_text())['manifest']
        self.assertEqual((manifest['expiresAt'], manifest['lists'][0]['ruleCount']), ('2027-01-07T00:00:00Z', 1))
        result = self.run_python(TOOL, 'sign', self.out, '--key-id', 'k2', '--private-key', self.root / 'k2.pem',
                                 '--keys', self.keys)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(json.loads(self.out.read_text())['signatures']), 2)
        self.assertNotIn('PRIVATE', result.stdout + result.stderr)
        accepted = self.check('--current-sequence', 16, '--app-version', '1.0', '--now', NOW, '--file',
                              url(PHONE, 'ads'), self.root / 'ads.json')
        self.assertEqual((accepted.returncode, json.loads(accepted.stdout)['result']), (0, 'accept'), accepted.stdout)
        for args, reason in ((('--current-sequence', 17, '--app-version', '1.0', '--now', NOW), 'rollback'),
                             (('--staging', '--now', '2030-01-01T00:00:00Z'), 'expired'),
                             (('--staging', '--now', NOW, '--file', url(PHONE, 'ads'), self.keys), 'size-mismatch')):
            result = self.check(*args)
            self.assertEqual((result.returncode, json.loads(result.stdout)['reason']), (2, reason), result.stdout)
        self.assertNotEqual(self.check().returncode, 0)  # needs a sequence or --staging
        self.assertEqual(self.check('--current-sequence', 16, '--now', NOW).returncode, 1)  # needs the app version

    def test_create_writes_nothing_it_would_refuse(self):
        result = self.create('--valid-days', 46)
        self.assertEqual((result.returncode, json.loads(result.stdout)['reason']), (2, 'invalid-field'), result.stdout)
        self.spec.write_text(json.dumps({'lists': []}))
        self.assertEqual(self.create().returncode, 2)
        self.spec.write_text(json.dumps({'lists': [{'name': 'ads'}]}))
        self.assertEqual(self.create().returncode, 1)
        self.assertFalse(self.out.exists())

    def test_a_number_too_large_ends_in_a_message(self):
        result = self.create('--sequence', '1' + '0' * 400)
        self.assertEqual((result.returncode, json.loads(result.stdout)['reason']), (2, 'invalid-field'), result.stderr)
        for extra in (('--valid-days', 10 ** 18), ('--valid-days', '1' + '0' * 400), ('--valid-days', -10 ** 18)):
            result = self.create(*extra)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertTrue(result.stderr.startswith('filter_list_manifest: '), result.stderr[-300:])
            self.assertNotIn('Traceback', result.stderr)
        self.assertFalse(self.out.exists())

    def test_the_default_key_file_is_the_lists_own(self):
        self.assertEqual(flm.KEYS, ROOT / 'release/filter-list-signing-keys.json')
        self.assertNotEqual(flm.KEYS, release_verify.UPDATE_KEYS)


if __name__ == '__main__':
    if '--write-vectors' in sys.argv:
        VECTORS.write_text(json.dumps(build_vectors(um.backend()), indent=1) + '\n')
        REFUSED.write_text(refused_keys_header())
        print(f'wrote {VECTORS} and {REFUSED}')
    elif '--write-refused-keys' in sys.argv:
        REFUSED.write_text(refused_keys_header())
        print(f'wrote {REFUSED}')
    else:
        unittest.main()
