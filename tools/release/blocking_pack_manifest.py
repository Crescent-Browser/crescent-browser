#!/usr/bin/env python3
"""Write and check the signed description of the blocking pack (docs/plans/blocking-pack.md): the small file a browser reads to
learn which pack is current. native/core/blocking_pack is the browser's verifier; both pass
tests/fixtures/blocking-pack-manifest-vectors.json.

  blocking_pack_manifest.py create --crx PACK.crx --url URL --sequence N --min-app-version V
                                   --key-id ID --private-key PEM --output FILE [--history EARLIER ...]
  blocking_pack_manifest.py none   --pack-id ID --sequence N --min-app-version V --key-id ID --private-key PEM --output FILE --history EARLIER ...
  blocking_pack_manifest.py show   FILE

Every browser moves to the pack that is named, newer or older than its own: to take a bad pack back, name the last good one under
a higher sequence. `none` tells every browser to use no pack.

The pack's id and version are read from the CRX itself. Nothing here creates a key, and no key belongs in a repository: the
description's key is the owner's, and is another key than the one the CRX is signed with.
"""
import argparse
import base64
import hashlib
import io
import json
import re
import struct
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_manifest as um  # noqa: E402

TYPE = 'crescent-blocking-pack'
VERSION = re.compile(r'(0|[1-9][0-9]{0,8})(\.(0|[1-9][0-9]{0,8})){0,3}')
APP_VERSION = re.compile(r'(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}')  # not \d: that takes the digits of every script, and the browser does not
MAX_PACK = 64 * 1024 * 1024
# The one place a browser downloads a pack from (chromium/crescent/blocking_pack_endpoints.h).
PACK_URL = re.compile(r'https://github\.com/Crescent-Browser/crescent-blocking-pack/releases/download/[A-Za-z0-9._-]+/[A-Za-z0-9._-]+')


def _varint(data, at):
    value = shift = 0
    while True:
        byte = data[at]
        value |= (byte & 127) << shift
        at, shift = at + 1, shift + 7
        if byte < 128:
            return value, at


def _fields(data):
    """The length-delimited fields of a protocol buffer message, which is all a CRX3 header holds."""
    at = 0
    while at < len(data):
        tag, at = _varint(data, at)
        if tag & 7 != 2:
            raise ValueError('Not a CRX3 header.')
        size, at = _varint(data, at)
        if at + size > len(data):
            raise ValueError('Not a CRX3 header.')
        yield tag >> 3, data[at:at + size]
        at += size


def extension_id(public_key):
    return ''.join(chr(97 + (b >> 4)) + chr(97 + (b & 15)) for b in hashlib.sha256(public_key).digest()[:16])


def read_crx(data):
    """(id, version) of a CRX3 file. The browser checks its signature; this only refuses a file whose key is not the id's."""
    if data[:4] != b'Cr24' or len(data) < 12 or struct.unpack('<I', data[4:8])[0] != 3:
        raise ValueError('Not a CRX3 file.')
    size = struct.unpack('<I', data[8:12])[0]
    header = list(_fields(data[12:12 + size]))
    signed = [value for number, value in header if number == 10000]
    named = [value for value_ in signed for number, value in _fields(value_) if number == 1]
    keys = [value for number, proof in header if number in (2, 3) for inner, value in _fields(proof) if inner == 1]
    ids = [extension_id(key) for key in keys]
    if len(named) != 1 or len(named[0]) != 16:
        raise ValueError('The CRX does not name its id.')
    crx_id = ''.join(chr(97 + (b >> 4)) + chr(97 + (b & 15)) for b in named[0])
    if crx_id not in ids:
        raise ValueError('No key in the CRX gives the id it names.')
    with zipfile.ZipFile(io.BytesIO(data[12 + size:])) as archive:
        version = json.loads(archive.read('manifest.json'))['version']
    return crx_id, version


def make_manifest(*, pack_id, sequence, min_app_version, pack=None):
    """`pack`: {'version', 'url', 'size', 'sha256'}, or None for "use no pack". Refuses what the browser would refuse."""
    if type(sequence) is not int or not 1 <= sequence < 2 ** 53 or not re.fullmatch('[a-p]{32}', pack_id) or not APP_VERSION.fullmatch(min_app_version):
        raise ValueError('The sequence, the pack id or the minimum app version is not usable.')
    if pack is not None and (set(pack) != {'version', 'url', 'size', 'sha256'} or not VERSION.fullmatch(pack['version']) or type(pack['size']) is not int
                             or not 0 < pack['size'] <= MAX_PACK or not re.fullmatch('[0-9a-f]{64}', pack['sha256'])
                             or not PACK_URL.fullmatch(pack['url']) or len(pack['url']) > 2048):
        raise ValueError('The pack is not described in a way the browser accepts.')
    return {'type': TYPE, 'schemaVersion': 1, 'sequence': sequence, 'packId': pack_id, 'minAppVersion': min_app_version, 'pack': pack}


def same_version(version):
    """4 and 4.0.0 are one version to a browser."""
    return tuple([*map(int, version.split('.')), 0, 0, 0][:4])


def check_after(manifest, history):
    """Refuses a description that may not follow those that were published: the sequence goes up, and a version keeps its contents for good,
    also after it was taken back (a Profile that was closed all the while still has them, and a browser never installs a version again)."""
    if any(manifest['sequence'] <= before['sequence'] for before in history):
        raise ValueError('The sequence has to be higher than every one before.')
    pack = manifest['pack']
    for before in history:
        old = before['pack']
        if pack and old and same_version(pack['version']) == same_version(old['version']) and (pack['version'], pack['sha256']) != (old['version'], old['sha256']):
            raise ValueError(f"Other contents, or another spelling, of version {old['version']}, published as sequence {before['sequence']}.")


def sign(manifest_bytes, key_id, private_pem, ed25519=None):
    """The envelope: the exact bytes that were signed, so that nothing has to be written the same way twice."""
    ed25519 = ed25519 or um.backend()
    signature = base64.b64encode(ed25519.sign(private_pem, manifest_bytes)).decode()
    return {'payload': base64.b64encode(manifest_bytes).decode(), 'signatures': [{'keyId': key_id, 'signature': signature}]}


def dumps(value):
    return (json.dumps(value, indent=1) + '\n').encode()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    create = sub.add_parser('create')
    create.add_argument('--crx', type=Path, required=True)
    create.add_argument('--url', required=True)
    none = sub.add_parser('none')
    none.add_argument('--pack-id', required=True)
    for command in (create, none):
        command.add_argument('--sequence', type=int, required=True)
        command.add_argument('--min-app-version', required=True)
        command.add_argument('--key-id', required=True)
        command.add_argument('--private-key', type=Path, required=True)
        command.add_argument('--output', type=Path, required=True)
        command.add_argument('--history', type=Path, nargs='*', default=[], help='Every description published before, in any order.')
    show = sub.add_parser('show')
    show.add_argument('file', type=Path)
    args = parser.parse_args(argv)
    if args.command == 'show':
        envelope = um.parse_strict(args.file.read_bytes())
        print(base64.b64decode(envelope['payload'], validate=True).decode())
        return 0
    if args.command == 'none':
        pack_id, pack = args.pack_id, None
    else:
        data = args.crx.read_bytes()
        pack_id, version = read_crx(data)
        pack = {'version': version, 'url': args.url, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    manifest = make_manifest(pack_id=pack_id, sequence=args.sequence, min_app_version=args.min_app_version, pack=pack)
    history = [json.loads(base64.b64decode(um.parse_strict(path.read_bytes())['payload'], validate=True)) for path in args.history]
    if sorted(before['sequence'] for before in history) != list(range(1, len(history) + 1)) or args.sequence != len(history) + 1:
        raise SystemExit('--history has to hold every description before this one, sequences 1 to the last, and this one is the next.')
    check_after(manifest, history)
    envelope = dumps(sign(dumps(manifest), args.key_id, args.private_key.read_text()))
    if len(envelope) > 64 * 1024:
        raise SystemExit('The browser reads at most 64 KiB.')
    args.output.write_bytes(envelope)
    print(f"{pack_id} {pack['version'] if pack else 'none'}, sequence {args.sequence}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
