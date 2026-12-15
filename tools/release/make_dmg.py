#!/usr/bin/env python3
"""Build and verify the macOS disk image for a signed Crescent app.

Makes `Crescent-<version>-<arch>.dmg` (UDZO, HFS+) holding the app and an
`/Applications` link, under the volume name given. Before the image takes its
final name it is checked: `hdiutil verify`, then mounted read-only and hidden
(`-nobrowse`) at a temporary mount point, where the volume must hold exactly the
app and the link, and the app must have the same hash tree (every file's
SHA-256 and executable bit, every link's target, every folder) as the source.
The image is always detached, also when a check fails. A `<dmg>.sha256` file
(`shasum -a 256 -c` format) is written next to it.

Dry run by default (prints the commands); `--execute` builds. Running it again
with the same app keeps a matching image ("up to date") and refuses to replace a
different one unless `--force` is passed. The image's bytes are not
reproducible (hdiutil stamps times and identifiers); its name and contents are.
"""
import argparse
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from audit import Log  # noqa: E402

TOOL = 'make-dmg'
ARCHES = {'arm64': {'arm64'}, 'x64': {'x86_64'}, 'universal': {'arm64', 'x86_64'}}
VERSION = re.compile(r'(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})')


class DmgError(Exception):
    pass


def dmg_name(version, arch):
    if not VERSION.fullmatch(version or ''):
        raise DmgError(f'Version must be MAJOR.MINOR.PATCH: {version!r}')
    if arch not in ARCHES:
        raise DmgError(f'Architecture must be one of {", ".join(ARCHES)}: {arch!r}')
    return f'Crescent-{version}-{arch}.dmg'


def check_volume_name(name):
    if not name or len(name) > 64 or not re.fullmatch(r'[A-Za-z0-9 ._()-]+', name) or name != name.strip():
        raise DmgError(f'Volume name must be 1-64 letters, digits, spaces or ._()-: {name!r}')
    return name


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(chunk)
    return value.hexdigest()


def hash_tree(root):
    """{relative path: entry} for everything under `root`; links are not followed."""
    root = Path(root)
    if root.is_symlink():
        raise DmgError(f'{root} is a link; a bundle must be a real folder (a link would be compared with itself).')
    tree = {}
    for path in sorted(root.rglob('*')):
        relative = path.relative_to(root).as_posix()
        if path.is_symlink():
            tree[relative] = {'link': os.readlink(path)}
        elif path.is_dir():
            tree[relative] = {'dir': True}
        elif path.is_file():
            tree[relative] = {'sha256': digest(path), 'exec': bool(path.stat().st_mode & 0o111)}
        else:
            tree[relative] = {'special': True}
    return tree


def tree_sha256(tree):
    return hashlib.sha256(json.dumps(tree, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def compare_trees(want, have):
    """Human-readable differences, at most 20."""
    problems = []
    for name in sorted(set(want) | set(have)):
        if want.get(name) != have.get(name):
            problems.append(f'{name}: source {want.get(name)}, image {have.get(name)}')
    return problems[:20]


# Hidden entries a mounted HFS+ volume may show at its root, made by the system and not by us.
SYSTEM_ENTRIES = {'.fseventsd', '.Trashes', '.DS_Store', '.VolumeIcon.icns', '.metadata_never_index',
                   '.TemporaryItems', '.Spotlight-V100', '.HFS+ Private Directory Data\r', '.journal',
                   '.journal_info_block'}


def sidecar_path(dmg):
    return Path(str(dmg) + '.sha256')


def write_sidecar(dmg):
    dmg = Path(dmg)
    value = digest(dmg)
    temporary = sidecar_path(dmg).with_suffix('.sha256.tmp')
    temporary.write_text(f'{value}  {dmg.name}\n')
    temporary.replace(sidecar_path(dmg))
    return value


def check_sidecar(dmg):
    path = sidecar_path(dmg)
    if not path.is_file():
        return False
    return path.read_text() == f'{digest(dmg)}  {Path(dmg).name}\n'


def run(log, step, argv, execute=True):
    result = log.run(step, argv, execute)
    if result is not None and result.returncode:
        raise DmgError(f'{step} failed: ' + (result.stderr.strip() or result.stdout.strip())[-500:])
    return result


def detach(log, mount):
    result = log.run('detach', ['hdiutil', 'detach', mount])
    if result.returncode:
        result = log.run('detach (forced)', ['hdiutil', 'detach', '-force', mount])
    return result.returncode == 0


def verify(dmg, app, volume_name=None, log=None, expect_signed=None):
    """Check an image against the source app. Returns facts; raises DmgError.

    `expect_signed` True: the app must verify with `codesign --deep --strict`, in the image as well as at the
    source (a source that doesn't verify is an error, not a reason to skip the check). None (the default): the
    in-image check runs when the source verifies; False: never."""
    log = log or Log(TOOL)
    dmg, app = Path(dmg), Path(app)
    run(log, 'hdiutil verify', ['hdiutil', 'verify', dmg])
    want = hash_tree(app)
    source_signed = subprocess.run(['codesign', '--verify', '--deep', '--strict', str(app)],
                                   capture_output=True).returncode == 0
    if expect_signed and not source_signed:
        raise DmgError(f'{app.name} does not verify with codesign; an image of it is not made or accepted.')
    mount = Path(tempfile.mkdtemp(prefix='crescent-dmg-mount-'))
    attached = False
    leaked = None
    try:
        run(log, 'attach read-only', ['hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen',
                                      '-mountpoint', mount, dmg])
        attached = True
        names = sorted(p.name for p in mount.iterdir())
        stray = [n for n in names if n not in (app.name, 'Applications') and n not in SYSTEM_ENTRIES]
        if stray or app.name not in names or 'Applications' not in names:
            raise DmgError(f'The volume must hold only {app.name} and Applications, not {names}')
        inside = mount / app.name
        if inside.is_symlink() or not inside.is_dir() or not os.path.realpath(inside).startswith(
                os.path.realpath(mount) + os.sep):
            raise DmgError(f'{app.name} on the volume must be a real folder inside it, not a link.')
        link = mount / 'Applications'
        if not link.is_symlink() or os.readlink(link) != '/Applications':
            raise DmgError('Applications on the volume must be a link to /Applications.')
        if volume_name is not None:
            info = subprocess.run(['diskutil', 'info', '-plist', str(mount)], capture_output=True)
            name = plistlib.loads(info.stdout).get('VolumeName') if info.returncode == 0 else None
            if name != volume_name:
                raise DmgError(f'Volume name {name!r}, expected {volume_name!r}')
        problems = compare_trees(want, hash_tree(inside))
        if problems:
            raise DmgError('The app in the image differs from the source:\n  ' + '\n  '.join(problems))
        log.event('compare', 'ok', message=f'{len(want)} entries match the source app')
        if source_signed and expect_signed is not False:
            run(log, 'codesign verify in image',
                ['codesign', '--verify', '--deep', '--strict', '--verbose=2', inside])
    finally:
        if attached and not detach(log, str(mount)):
            leaked = mount
            log.event('detach', 'failed', message=f'still mounted at {mount}')
        else:
            shutil.rmtree(mount, ignore_errors=True)
    if leaked is not None:
        raise DmgError(f'The image is still mounted at {leaked} (hdiutil detach failed, also with -force); '
                       'detach it before continuing. No image was accepted.')
    return {'dmg': str(dmg), 'size': dmg.stat().st_size, 'sha256': digest(dmg), 'appTreeSha256': tree_sha256(want)}


def check_arch(app, arch):
    info = plistlib.loads((Path(app) / 'Contents/Info.plist').read_bytes())
    executable = Path(app) / 'Contents/MacOS' / info.get('CFBundleExecutable', '')
    result = subprocess.run(['lipo', '-archs', str(executable)], capture_output=True, text=True)
    have = set(result.stdout.split()) if result.returncode == 0 else set()
    if not ARCHES[arch] <= have:
        raise DmgError(f'{executable.name} is built for {sorted(have) or "nothing lipo reads"}, not {arch}')


def build(app, version, arch, output_dir, volume_name='Crescent Browser', *, execute=False, force=False, log=None,
          expect_signed=None):
    """Build (or print how to build) and verify the image. Returns facts."""
    log = log or Log(TOOL)
    app, output_dir = Path(app), Path(output_dir)
    name = dmg_name(version, arch)
    check_volume_name(volume_name)
    if app.suffix != '.app' or app.name == 'Applications.app':
        raise DmgError(f'Not an app bundle name: {app.name}')
    output = output_dir / name
    if not execute:
        for argv in (['cp', '-cR', app, '<staging>/'], ['ln', '-s', '/Applications', '<staging>/Applications'],
                     ['hdiutil', 'create', '-volname', volume_name, '-srcfolder', '<staging>', '-fs', 'HFS+',
                      '-format', 'UDZO', '-imagekey', 'zlib-level=9', '-ov', output],
                     ['hdiutil', 'verify', output],
                     ['hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen', '-mountpoint', '<temp>', output],
                     ['hdiutil', 'detach', '<temp>']):
            log.run('dmg', argv, execute=False)
        log.event('result', 'dry-run', message=f'would write {output} and {sidecar_path(output).name}')
        return {'dmg': str(output), 'executed': False}
    if app.is_symlink() or not app.is_dir():
        raise DmgError(f'Not an app bundle: {app}')
    if shutil.which('hdiutil') is None:
        raise DmgError('hdiutil is not available (macOS only).')
    check_arch(app, arch)
    output_dir.mkdir(parents=True, exist_ok=True)
    if output.exists():
        if not force:
            try:
                facts = verify(output, app, volume_name, log, expect_signed)
            except DmgError as error:
                raise DmgError(f'{output} exists and does not match the app ({error}); pass --force to replace it.')
            if not check_sidecar(output):
                write_sidecar(output)
            log.event('result', 'up-to-date', message=str(output), sha256=facts['sha256'])
            return {**facts, 'executed': True, 'reused': True}
        log.event('replace', 'ok', message=f'--force: replacing {output}')
    staging = Path(tempfile.mkdtemp(prefix='.crescent-dmg-staging-', dir=output_dir))
    partial = output_dir / ('.' + name[:-4] + '.partial.dmg')
    try:
        copy = log.run('stage app', ['cp', '-cR', app, str(staging) + '/'])
        if copy.returncode:
            shutil.rmtree(staging / app.name, ignore_errors=True)
            run(log, 'stage app (ditto)', ['ditto', app, staging / app.name])
        os.symlink('/Applications', staging / 'Applications')
        log.event('stage link', 'ok', message='Applications -> /Applications')
        run(log, 'hdiutil create', ['hdiutil', 'create', '-volname', volume_name, '-srcfolder', staging,
                                    '-fs', 'HFS+', '-format', 'UDZO', '-imagekey', 'zlib-level=9', '-ov', '-quiet',
                                    partial])
        facts = verify(partial, app, volume_name, log, expect_signed)
        partial.replace(output)
        facts['dmg'] = str(output)
        write_sidecar(output)
        log.event('result', 'ok', message=f'{output} ({facts["size"]} bytes)', sha256=facts['sha256'])
        return {**facts, 'executed': True, 'reused': False}
    finally:
        shutil.rmtree(staging, ignore_errors=True)
        partial.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=Path, help='the signed Crescent Browser.app')
    parser.add_argument('--version', required=True, help='MAJOR.MINOR.PATCH')
    parser.add_argument('--arch', required=True, choices=sorted(ARCHES))
    parser.add_argument('--output-dir', required=True, type=Path)
    parser.add_argument('--volume-name', default='Crescent Browser')
    parser.add_argument('--execute', action='store_true')
    parser.add_argument('--force', action='store_true', help='replace an existing image that differs')
    parser.add_argument('--verify-only', action='store_true', help='only verify the existing image against the app')
    parser.add_argument('--expect-signed', action='store_true', help='the app must pass codesign --verify --deep --strict, at the source and in the image')
    parser.add_argument('--log', type=Path)
    args = parser.parse_args(argv)
    log = Log(TOOL, args.log)
    try:
        if args.verify_only:
            output = args.output_dir / dmg_name(args.version, args.arch)
            facts = verify(output, args.app, args.volume_name, log, True if args.expect_signed else None)
            if not check_sidecar(output):
                raise DmgError(f'{sidecar_path(output).name} is missing or does not match the image.')
        else:
            facts = build(args.app, args.version, args.arch, args.output_dir, args.volume_name,
                          execute=args.execute, force=args.force, log=log,
                          expect_signed=True if args.expect_signed else None)
    except (DmgError, OSError, ValueError) as error:
        log.event('result', 'failed', message=str(error))
        return 1
    print(json.dumps(facts, indent=2))
    return 0


if __name__ == '__main__':
    sys.exit(main())
