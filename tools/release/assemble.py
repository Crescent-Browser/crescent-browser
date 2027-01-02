#!/usr/bin/env python3
"""Put one desktop release together from the platform jobs of one release run.

Each platform job stages its installer with a fragment of the release input, `release-input-<target>.json`; the
release run downloads every platform's files into one folder, and `merge` writes the single `release-input.json` that
`verify.py` and `publish.py` read (docs/releases.md). `merge` refuses a release that lacks a requested platform, has one
that was not requested, or carries a file no target accounts for, so a release is made complete or not at all.

  assemble.py check-build --target T --product-dir D --tag desktop-vX.Y.Z --commit SHA
      before anything is signed, and for macOS before the app archive is even unpacked: D/build.json (written by the
      build job) says a release build of that tag's version and commit for T, the file to be signed (the installer, the
      Linux files, the macOS app archive) and args.gn are the ones it recorded (size and SHA-256), and that args.gn is an
      official, non-component build.
  assemble.py fragment --target T --installer FILE --tag desktop-vX.Y.Z --commit SHA --build-args args.gn
                       --build-record build.json --out-dir D [--signature FILE.asc]
      copy the installer to D under its release-contract name (and a Linux signature as <name>.asc next to it) and write
      D/release-input-T.json. The build type is read from the build's args.gn, never assumed, and the build record must be
      of this release.
  assemble.py adopt --target T --dir D
      macOS: build_release.py staged D/release-input.json for one target; rename it to its fragment name.
  assemble.py merge --dir D --tag T --commit C --platforms macos,windows,linux
      check the fragments and files against the requested platforms and write D/release-input.json.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_args_preset  # noqa: E402
import tags  # noqa: E402
from verify import CONTRACT, UPDATED_PLATFORMS, UPDATE_MANIFEST_SUFFIX, inspect  # noqa: E402

# The installer each platform job builds today (release/contract.json recognizes more targets than are built).
PLATFORM_TARGETS = {'macos': 'macos-arm64', 'windows': 'windows-x64', 'linux': 'linux-x64'}
# The file each target's build job hands to its signing job (ci_build.py product, which records its digest).
PRODUCT_FILES = {'macos-arm64': 'crescent-macos-arm64-app.tar', 'windows-x64': 'mini_installer.exe',
                 'linux-x64': 'crescent-linux-x64-files.tar'}
FIELDS = {'tag', 'sourceCommit', 'buildType', 'componentBuild', 'targets'}


class AssembleError(Exception):
    pass


def version_of(tag):
    """vMAJOR.MINOR.PATCH of a tag a desktop release is made under: desktop-v only (browser-v* was the first release's old
    name; a release is no longer started under it)."""
    version = tags.new_version(tag)
    if not version:
        raise AssembleError('Only stable desktop-vMAJOR.MINOR.PATCH tags make a desktop release.')
    return version


def file_name(target, tag):
    if target not in CONTRACT['targets']:
        raise AssembleError(f'Unknown release target {target!r}.')
    return 'Crescent-Browser-' + version_of(tag) + '-' + target + CONTRACT['targets'][target]['extension']


def companions(target, name):
    """Files that travel with an installer: the update manifest (macOS, Windows), the Linux detached signature."""
    os_name = CONTRACT['targets'][target]['os']
    return [name + UPDATE_MANIFEST_SUFFIX] if os_name in UPDATED_PLATFORMS else [name + '.asc']


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def parse_platforms(text):
    names = [part.strip() for part in text.split(',') if part.strip()]
    if not names or len(set(names)) != len(names) or set(names) - set(PLATFORM_TARGETS):
        raise AssembleError('Platforms are a comma-separated list of macos, windows and linux, each at most once.')
    return names


def release_build_type(args_text):
    values = check_args_preset.parse(args_text, 'args.gn')
    if values.get('is_official_build') != 'true' or values.get('is_component_build') != 'false':
        raise AssembleError('Only an official, non-component build is released (is_official_build = true, '
                            'is_component_build = false in its args.gn).')
    return 'official'


def check_record(build_record, target, tag, commit, build_args):
    """The build record (build.json, written by the build job beside what it built) is of a release build of `commit`,
    the version `tag` names and `target`, and `build_args` is the args.gn it recorded. Returns the record."""
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise AssembleError('A full 40-character source commit is required.')
    version = version_of(tag).removeprefix('v')
    if target not in CONTRACT['targets']:
        raise AssembleError(f'Unknown release target {target!r}.')
    try:
        record = json.loads(Path(build_record).read_text())
        args_digest = sha256(build_args)
    except (OSError, ValueError) as error:
        raise AssembleError(f'Cannot read the build record or its args.gn: {error}')
    if not isinstance(record, dict):
        raise AssembleError(f'{build_record} is not a build record.')
    wanted = {'platform': CONTRACT['targets'][target]['os'], 'cpu': CONTRACT['targets'][target]['arch'], 'release': True,
              'sourceCommit': commit, 'version': version}
    differing = [f'{key} is {record.get(key)!r}, not {value!r}' for key, value in wanted.items()
                 if type(record.get(key)) is not type(value) or record[key] != value]
    if differing:
        raise AssembleError(f'The build record is not of this release: {"; ".join(differing)}.')
    if record.get('argsSha256') != args_digest:
        raise AssembleError(f'{build_args} is not the args.gn the build record names.')
    return record


def check_build(product_dir, target, tag, commit):
    """Before signing (and, on macOS, before unpacking): the build record in `product_dir` is of this release, the file to
    be signed is the one the build job recorded, and the build's settings (the args.gn the record names) are those of an
    official, non-component build. Returns the record."""
    if target not in PRODUCT_FILES:
        raise AssembleError(f'There is no build job for {target!r}.')
    product_dir = Path(product_dir)
    record = check_record(product_dir / 'build.json', target, tag, commit, product_dir / 'args.gn')
    try:
        release_build_type((product_dir / 'args.gn').read_text())
    except (OSError, ValueError) as error:
        raise AssembleError(f'Cannot read the build settings {product_dir / "args.gn"}: {error}')
    payload = product_dir / PRODUCT_FILES[target]
    if payload.is_symlink() or not payload.is_file():
        raise AssembleError(f'{payload} is not a regular file.')
    if record.get('payload') != {'file': payload.name, 'size': payload.stat().st_size, 'sha256': sha256(payload)}:
        raise AssembleError(f'{payload.name} is not the file the build record names (size and SHA-256).')
    return record


def fragment(target, installer, tag, commit, build_args, out_dir, signature=None, build_record=None):
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise AssembleError('A full 40-character source commit is required.')
    build_type = release_build_type(Path(build_args).read_text())
    name = file_name(target, tag)
    installer, out_dir = Path(installer), Path(out_dir)
    if installer.is_symlink() or not installer.is_file():
        raise AssembleError(f'{installer} is not a regular file.')
    os_name = CONTRACT['targets'][target]['os']
    if os_name == 'macos':
        raise AssembleError('macOS installers are staged by build_release.py (with their update manifest); use adopt.')
    if os_name == 'linux' and not signature:
        raise AssembleError('A Linux installer needs its detached signature (--signature).')
    if signature and os_name != 'linux':
        raise AssembleError(f'{target} installers carry no detached signature.')
    if not build_record:
        raise AssembleError('Staging needs the build record of the installer (--build-record build.json).')
    # Signing may have changed the installer's bytes: check_build holds those to the record before signing.
    check_record(build_record, target, tag, commit, build_args)
    out_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(installer, out_dir / name)
    if signature:
        shutil.copyfile(signature, out_dir / (name + '.asc'))
    data = {'tag': tag, 'sourceCommit': commit, 'buildType': build_type, 'componentBuild': False,
            'targets': {target: {'file': name, 'sha256': sha256(out_dir / name)}}}
    (out_dir / f'release-input-{target}.json').write_text(json.dumps(data, indent=2) + '\n')
    return data


def adopt(target, directory):
    directory = Path(directory)
    path = directory / 'release-input.json'
    data = json.loads(path.read_text())
    if not isinstance(data, dict) or set(data.get('targets', {})) != {target}:
        raise AssembleError(f'{path} must stage exactly the target {target}.')
    path.rename(directory / f'release-input-{target}.json')
    return data


def merge(directory, tag, commit, platforms):
    directory = Path(directory)
    wanted = {PLATFORM_TARGETS[name] for name in parse_platforms(platforms)}
    found = {path.name[len('release-input-'):-len('.json')]: path for path in directory.glob('release-input-*.json')}
    if set(found) != wanted:
        missing, extra = sorted(wanted - set(found)), sorted(set(found) - wanted)
        raise AssembleError('The release must hold exactly the requested platforms: '
                            + '; '.join(part for part in (missing and 'missing ' + ', '.join(missing),
                                                          extra and 'not requested ' + ', '.join(extra)) if part))
    if (directory / 'release-input.json').exists():
        raise AssembleError('release-input.json is already there: a platform staged it instead of its fragment.')
    merged = {'tag': tag, 'sourceCommit': commit, 'buildType': 'official', 'componentBuild': False, 'targets': {}}
    allowed = set()
    for target, path in sorted(found.items()):
        data = json.loads(path.read_text())
        if not isinstance(data, dict) or set(data) != FIELDS:
            raise AssembleError(f'{path.name} has missing or unexpected fields.')
        if (data['tag'], data['sourceCommit'], data['buildType'], data['componentBuild']) != (tag, commit, 'official', False):
            raise AssembleError(f'{path.name} was built from another tag or commit, or is not an official build.')
        if set(data['targets']) != {target}:
            raise AssembleError(f'{path.name} must describe {target} only.')
        item = data['targets'][target]
        if not isinstance(item, dict) or item.get('file') != file_name(target, tag):
            raise AssembleError(f'{path.name} names an unexpected installer.')
        merged['targets'][target] = item
        allowed.update([path.name, item['file'], *companions(target, item['file'])])
    present = {str(p.relative_to(directory)) for p in directory.rglob('*') if not p.is_dir()}
    if present - allowed:
        raise AssembleError('Files no target accounts for (two platforms wrote the same name, or a stray file): '
                            + ', '.join(sorted(present - allowed)))
    for target, item in merged['targets'].items():
        for name in companions(target, item['file']):
            if not (directory / name).is_file():
                raise AssembleError(f'{name} is missing.')
    (directory / 'release-input.json').write_text(json.dumps(merged, indent=2) + '\n')
    for path in found.values():
        path.unlink()
    try:
        inspect(directory, tag, commit)  # the release gate's own checks of names, sizes and digests
    except ValueError as error:
        raise AssembleError(str(error))
    return merged


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    sub = commands.add_parser('check-build')
    for name in ('--target', '--product-dir', '--tag', '--commit'):
        sub.add_argument(name, required=True)
    sub = commands.add_parser('fragment')
    for name in ('--target', '--installer', '--tag', '--commit', '--build-args', '--build-record', '--out-dir'):
        sub.add_argument(name, required=True)
    sub.add_argument('--signature')
    sub = commands.add_parser('adopt')
    sub.add_argument('--target', required=True)
    sub.add_argument('--dir', required=True)
    sub = commands.add_parser('merge')
    for name in ('--dir', '--tag', '--commit', '--platforms'):
        sub.add_argument(name, required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == 'check-build':
            data = check_build(args.product_dir, args.target, args.tag, args.commit)
        elif args.command == 'fragment':
            data = fragment(args.target, args.installer, args.tag, args.commit, args.build_args, args.out_dir, args.signature,
                            args.build_record)
        elif args.command == 'adopt':
            data = adopt(args.target, args.dir)
        else:
            data = merge(args.dir, args.tag, args.commit, args.platforms)
    except (AssembleError, ValueError, OSError) as error:
        print(f'::error::{error}', file=sys.stderr)
        return 1
    print(json.dumps(data, indent=2))
    return 0


if __name__ == '__main__':
    sys.exit(main())
