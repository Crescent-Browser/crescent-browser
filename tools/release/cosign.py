#!/usr/bin/env python3
"""Adds the owner's signature to the update manifests of a draft release, on the computer that has the owner's key.

  cosign.py DIR --private-key PATH [--key-id crescent-owner-key] [--keys FILE]

DIR holds the draft's files as `gh release download` leaves them. For every `<installer>.update.json` in it: the manifest must
already be signed by the build's key, the installer beside it must be the file the manifest names (size and SHA-256), and
SHA256SUMS.txt must hold both files as they are. Everything is checked before anything is written. Then the manifest gets the
second signature and its new checksum. Upload the two kinds of file again and publish (docs/signing.md, "The key that is not on
GitHub"). It uses no network and reads the private key from PATH only.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_manifest as um  # noqa: E402
import verify as release_verify  # noqa: E402

LINE = re.compile(r'([0-9a-f]{64})  (\S+)')


def cosign(directory, key_id, private_pem, keys, ed25519=None):
    """Signs every update manifest of `directory`; the names of the files changed. Raises ValueError and writes nothing when one is not right."""
    directory, ed25519 = Path(directory), ed25519 or um.backend()
    um.signing_key(private_pem, key_id, keys, ed25519)
    sums_file = directory / 'SHA256SUMS.txt'
    rows = [LINE.fullmatch(line) for line in sums_file.read_text().splitlines()]
    if not all(rows):
        raise ValueError('SHA256SUMS.txt has a line that is not "<sha256>  <file>".')
    sums = {row[2]: row[1] for row in rows}
    manifests = sorted(directory.glob('*' + release_verify.UPDATE_MANIFEST_SUFFIX))
    if not manifests:
        raise ValueError(f'No *{release_verify.UPDATE_MANIFEST_SUFFIX} in {directory}: download the whole draft.')
    signed = {}
    for path in manifests:
        installer = directory / path.name.removesuffix(release_verify.UPDATE_MANIFEST_SUFFIX)
        for file in (path, installer):
            if file.is_symlink() or not file.is_file():
                raise ValueError(f'{file.name} is missing: download the whole draft.')
            if sums.get(file.name) != um.file_sha256(file):
                raise ValueError(f'{file.name} is not the file SHA256SUMS.txt names.')
        try:
            um.verify(path.read_bytes(), keys, staging=True, file=installer, ed25519=ed25519)
        except um.Rejected as error:
            raise ValueError(f'{path.name}: {error}')
        text = um.dumps(um.sign_envelope(json.loads(path.read_bytes()), key_id, private_pem, keys, ed25519))
        data = text if isinstance(text, bytes) else text.encode()
        um.verify(data, keys, installed_build=0, file=installer, ed25519=ed25519)  # as a browser will read it
        signed[path] = data
    for path, data in signed.items():
        path.write_bytes(data)
        sums[path.name] = hashlib.sha256(data).hexdigest()
    sums_file.write_text(''.join(f'{digest}  {name}\n' for name, digest in sums.items()))
    return [path.name for path in signed] + [sums_file.name]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--private-key', type=Path, required=True)
    parser.add_argument('--key-id', default='crescent-owner-key')
    parser.add_argument('--keys', type=Path, default=release_verify.UPDATE_KEYS)
    args = parser.parse_args(argv)
    try:
        keys = um.refuse_published_keys(um.load_keys(args.keys))
        changed = cosign(args.directory, args.key_id, args.private_key.read_text(), keys)
    except (ValueError, OSError, um.Rejected) as error:
        print(f'cosign: {error}', file=sys.stderr)
        return 1
    print('Signed. Upload these again, then publish:\n  ' + '\n  '.join(changed))
    return 0


if __name__ == '__main__':
    sys.exit(main())
