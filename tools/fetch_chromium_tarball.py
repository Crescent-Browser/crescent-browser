#!/usr/bin/env python3
"""Fetch Chromium's pinned lite source tarball, verify it, and extract it safely.

An alternative to the git checkout (depot_tools, gclient and a .git directory) for a release
builder that wants a source tree it can verify by one hash: the tarball Google publishes next to
each release. This tool only gets and checks the source; it never builds, and it never touches the
development checkout in .cache/chromium.

  python3 tools/fetch_chromium_tarball.py                   # plan only (the default): nothing is written
  python3 tools/fetch_chromium_tarball.py --execute         # download (resumable), verify, extract
  python3 tools/fetch_chromium_tarball.py --verify-only     # re-hash an already downloaded file
  python3 tools/fetch_chromium_tarball.py --check-pin       # fetch the small .hashes file and compare it with the pin

The pin is tools/chromium-tarball.json (file name, address, size and sha256). The download is checked
for size and sha256 before a single byte is extracted, and extraction refuses anything that would
write outside the destination: absolute or '..' paths, links that point outside, device files, and
setuid or setgid bits. It also refuses to start without enough free disk (the build floors of
tools/build-chromium.py apply to the volume afterwards).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tarfile
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
PIN_FILE = ROOT / 'tools/chromium-tarball.json'
ALLOWED_HOSTS = {'commondatastorage.googleapis.com'}
ALLOWED_PREFIX = '/chromium-browser-official/'
GIB = 1024 ** 3
# What an extraction may write: the lite tarball is about 2 GB compressed. Anything wildly larger is not it.
MAX_EXTRACTED_BYTES = 24 * GIB
MAX_MEMBERS = 4_000_000
CHUNK = 1024 * 1024


class TarballError(Exception):
    pass


def load_pin(path=PIN_FILE):
    pin = json.loads(Path(path).read_text())
    version = pin.get('version', '')
    if not re.fullmatch(r'\d+\.\d+\.\d+\.\d+', version):
        raise TarballError('The pin has no valid version.')
    if pin.get('file') != f'chromium-{version}-lite.tar.xz':
        raise TarballError('The pin names a file that is not the lite tarball of its version.')
    if pin.get('topDirectory') != f'chromium-{version}':
        raise TarballError('The pin names a different top directory than its version.')
    if not re.fullmatch(r'[0-9a-f]{64}', pin.get('sha256', '')):
        raise TarballError('The pin has no valid sha256.')
    if not isinstance(pin.get('size'), int) or pin['size'] <= 0:
        raise TarballError('The pin has no valid size.')
    for key in ('url', 'hashesUrl'):
        check_address(pin.get(key, ''), pin['file'] + ('.hashes' if key == 'hashesUrl' else ''))
    return pin


def check_address(url, expected_name):
    """Only Google's release bucket, over https, for exactly this file."""
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme == 'file':  # tests serve a synthetic tarball from disk
        if os.environ.get('CRESCENT_TARBALL_ALLOW_FILE') != '1':
            raise TarballError('A file address is only accepted by the tests.')
        return
    if parsed.scheme != 'https' or parsed.hostname not in ALLOWED_HOSTS:
        raise TarballError(f'The address is not Google\'s release bucket over https: {url}')
    if parsed.username or parsed.password or parsed.query or parsed.fragment:
        raise TarballError('The address carries more than a path.')
    if parsed.path != ALLOWED_PREFIX + expected_name:
        raise TarballError('The address names another file than the pin does.')


def parse_hashes(text, filename):
    """The `.hashes` file Google publishes: lines of `<algorithm> <hex> <file>`."""
    found = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == filename:
            found[parts[0].lower()] = parts[1].lower()
    return found


def sha256_of(path, progress=None):
    digest = hashlib.sha256()
    done = 0
    with open(path, 'rb') as handle:
        while True:
            block = handle.read(CHUNK)
            if not block:
                break
            digest.update(block)
            done += len(block)
            if progress:
                progress(done)
    return digest.hexdigest()


def verify_file(path, pin, progress=None):
    path = Path(path)
    if not path.is_file():
        raise TarballError(f'{path} is not there.')
    if path.stat().st_size != pin['size']:
        raise TarballError(f'{path.name} is {path.stat().st_size} bytes, the pin says {pin["size"]}.')
    actual = sha256_of(path, progress)
    if actual != pin['sha256']:
        raise TarballError(f'{path.name} has sha256 {actual}, the pin says {pin["sha256"]}.')


def free_bytes(path):
    path = Path(path)
    while not path.exists():
        path = path.parent
    return shutil.disk_usage(path).free


def need_bytes(pin, extract):
    # The download, and (when extracting) a tree several times its size.
    return pin['size'] * (1 + (4 if extract else 0))


def open_url(url, start=0, opener=None):
    request = urllib.request.Request(url, headers={'User-Agent': 'crescent-source-fetch'})
    if start:
        request.add_header('Range', f'bytes={start}-')
    return (opener or urllib.request.urlopen)(request, timeout=60)


def download(pin, destination, opener=None, log=print):
    """Resumable: bytes already in `<file>.part` are kept when the server honours a range, and the finished
    file is checked before it gets its name."""
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    final = destination / pin['file']
    part = destination / (pin['file'] + '.part')
    if final.exists():
        try:
            verify_file(final, pin)
            log(f'{final.name} is already here and verified.')
            return final
        except TarballError:
            final.unlink()
    start = part.stat().st_size if part.exists() else 0
    if start > pin['size']:
        part.unlink()
        start = 0
    with open_url(pin['url'], start, opener) as response:
        status = getattr(response, 'status', 200)
        if start and status != 206:
            start = 0  # the server sent the whole file: begin again
        with open(part, 'ab' if start else 'wb') as out:
            written = start
            while True:
                block = response.read(CHUNK)
                if not block:
                    break
                written += len(block)
                if written > pin['size']:
                    raise TarballError('More bytes arrived than the pin says the file has.')
                out.write(block)
    verify_file(part, pin)
    part.replace(final)
    log(f'Downloaded and verified {final.name}.')
    return final


def safe_members(archive, top, destination):
    """Members to extract, each renamed to drop the top directory; anything unsafe stops the run."""
    destination = Path(destination).resolve()
    total = 0
    count = 0
    for member in archive:
        count += 1
        if count > MAX_MEMBERS:
            raise TarballError('The archive has more members than the lite tarball can.')
        name = member.name
        if name == top or name == top + '/':
            continue
        if not name.startswith(top + '/'):
            raise TarballError(f'A member sits outside the top directory: {name}')
        relative = name[len(top) + 1:]
        parts = Path(relative).parts
        if os.path.isabs(relative) or '..' in parts or not parts:
            raise TarballError(f'An unsafe member path: {name}')
        if member.isdev() or member.isfifo():
            raise TarballError(f'A device or pipe in the archive: {name}')
        if member.issym() or member.islnk():
            link = member.linkname
            if member.islnk():
                # A hard link names another member of the archive (with its top directory).
                if not link.startswith(top + '/') or '..' in Path(link).parts:
                    raise TarballError(f'A hard link that leaves the tree: {name}')
                member.linkname = link[len(top) + 1:]
            else:
                target = (destination / Path(relative).parent / link).resolve()
                if os.path.isabs(link) or not (target == destination or destination in target.parents):
                    raise TarballError(f'A symbolic link that leaves the tree: {name}')
        total += max(member.size, 0)
        if total > MAX_EXTRACTED_BYTES:
            raise TarballError('The archive would extract more than the lite tarball can.')
        member.name = relative
        member.mode &= 0o777  # no setuid, setgid or sticky
        yield member


def extract(tarball, destination, top, log=print):
    destination = Path(destination)
    if destination.exists() and any(destination.iterdir()):
        raise TarballError(f'{destination} is not empty; extract into a new folder.')
    destination.mkdir(parents=True, exist_ok=True)
    marker = destination / '.crescent-source.json'
    with tarfile.open(tarball, 'r:xz') as archive:
        count = 0
        for member in safe_members(archive, top, destination):
            archive.extract(member, destination, filter='data')
            count += 1
            if count % 100000 == 0:
                log(f'  {count} files...')
    marker.write_text(json.dumps({'kind': 'tarball', 'file': Path(tarball).name, 'members': count}, indent=2) + '\n')
    log(f'Extracted {count} entries into {destination}.')
    return count


def compare_tree(extracted, checkout, sample=400):
    """A spot check that the tarball is the pinned revision's source: the same bytes as the git checkout for a
    deterministic sample of files that both have. Reports (compared, differing, names of the first differing)."""
    extracted, checkout = Path(extracted), Path(checkout)
    names = sorted(str(path.relative_to(extracted)) for path in extracted.rglob('*')
                   if path.is_file() and not path.is_symlink() and path.name != '.crescent-source.json')
    step = max(len(names) // sample, 1)
    compared = 0
    differing = []
    for name in names[::step]:
        other = checkout / name
        if not other.is_file() or other.is_symlink():
            continue
        compared += 1
        if sha256_of(extracted / name) != sha256_of(other):
            differing.append(name)
    return compared, len(differing), differing[:20]


def pinned_chromium_version(path=ROOT / 'tools/chromium-target.json'):
    """The Chromium version the patch stack is pinned to, or None when the file cannot be read."""
    try:
        return json.loads(Path(path).read_text()).get('version')
    except (OSError, ValueError):
        return None


def main(argv=None, opener=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--dest', default=str(ROOT / '.cache/chromium-tarball'), help='where the file and the extracted tree go')
    parser.add_argument('--execute', action='store_true', help='really download and extract (the default only prints the plan)')
    parser.add_argument('--download-only', action='store_true')
    parser.add_argument('--verify-only', action='store_true', help='re-hash the downloaded file against the pin')
    parser.add_argument('--check-pin', action='store_true', help='fetch the .hashes file and compare it with the pin')
    parser.add_argument('--compare-tree', metavar='CHECKOUT', help='spot-check the extracted tree against a git checkout')
    parser.add_argument('--min-free-gib', type=float, default=17.0, help='free space that must remain after the work')
    parser.add_argument('--pin', default=str(PIN_FILE))
    args = parser.parse_args(argv)
    try:
        pin = load_pin(args.pin)
        dest = Path(args.dest)
        if args.check_pin:
            with open_url(pin['hashesUrl'], 0, opener) as response:
                found = parse_hashes(response.read(65536).decode('utf-8', 'replace'), pin['file'])
            if found.get('sha256') != pin['sha256']:
                raise TarballError(f'Google publishes sha256 {found.get("sha256")}; the pin says {pin["sha256"]}.')
            print('The pin matches the published sha256.')
            return 0
        if args.verify_only:
            verify_file(dest / pin['file'], pin, progress=None)
            print(f'{pin["file"]} matches the pin.')
            return 0
        if args.compare_tree:
            compared, differing, names = compare_tree(dest / 'src', args.compare_tree)
            print(f'{compared} files compared, {differing} differ.')
            for name in names:
                print('  differs:', name)
            return 1 if compared == 0 or differing > compared // 50 else 0
        pinned = pinned_chromium_version()
        if pinned and pinned != pin['version']:
            print(f'Note: this tarball is Chromium {pin["version"]}, but tools/chromium-target.json pins {pinned} and the patch '
                  f'stack is for that one (a Dev or Beta build has no lite tarball). Do not build this tree with the stack.')
        extract_too = not args.download_only
        need = need_bytes(pin, extract_too)
        free = free_bytes(dest)
        floor = int(args.min_free_gib * GIB)
        print(f'{pin["file"]}: {pin["size"] / GIB:.2f} GiB to download, about {need / GIB:.1f} GiB of disk '
              f'needed{" with the extracted tree" if extract_too else ""}; {free / GIB:.1f} GiB free, '
              f'{args.min_free_gib:.0f} GiB must remain.')
        if free - need < floor:
            raise TarballError('Not enough free disk for this and the build floor afterwards. Nothing was written.')
        if not args.execute:
            print('Plan only: pass --execute to download and extract.')
            return 0
        tarball = download(pin, dest, opener)
        if extract_too:
            extract(tarball, dest / 'src', pin['topDirectory'])
        return 0
    except TarballError as error:
        print('Refused:', error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
