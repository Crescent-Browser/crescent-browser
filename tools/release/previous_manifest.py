#!/usr/bin/env python3
"""Fetch the last published release's update manifest, so a new release's build number is held above it.

  previous_manifest.py --target macos-arm64 --output FILE [--first-release] [--keys release/update-signing-keys.json]

It lists the repository's releases with `gh` (the release run gives it GH_TOKEN; drafts do not count, pre-releases do),
reads each desktop release's update manifest for the target (a `desktop-vMAJOR.MINOR.PATCH` release, and the first release,
`browser-v0.1.0`, which was published under the old `browser-vMAJOR.MINOR.PATCH` name and is still the history: HISTORY
reads both families, while a NEW release is made only under desktop-v*), checks that every one of them verifies
against a pinned key and signs this target for the release it is published under (its channel, platform, architecture,
version and installer URL: an asset that only has the right name is not enough), and writes the one with the highest
build to FILE. An expired one counts: its build is still installed somewhere. verify.py and build_release.py then take
FILE as --previous-manifest. publish.py asks for the same with the drafts too (a draft's build number is spoken for).

When no published release has such a manifest it fails, unless --first-release says this is the target's first release;
then it writes nothing. --first-release is refused once there is one, so it cannot skip the comparison. A listing or a
download that fails, or a manifest that does not verify or is not this target's for its release, fails too, and so does a
release that carries an installer for the target but no manifest (its build number would be missing from the scan). Given
`--build N`, N must be above the last release's build (the release workflow asks before it opens any secret).

One release carries a Windows installer and no manifest for it, because Crescent for Windows did not update itself yet:
BEFORE_MANIFESTS names it with its build number, which still counts as the floor. There is no file to write for it.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tags  # noqa: E402
import update_manifest  # noqa: E402
import verify as release_verify  # noqa: E402


# {target: {tag: build number}} of the releases made before the target had update manifests. Never to be added to: a later release
# without its manifest is an error (see manifests()).
BEFORE_MANIFESTS = {'windows-x64': {'desktop-v0.1.6': 7}}


def gh(*args):
    result = subprocess.run(['gh', *args], capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f'gh {" ".join(args[:2])} failed: {result.stderr.strip()[-300:]}')
    return result.stdout


def releases():
    """Every release of the repository `gh` lists (drafts too, when the token may see them)."""
    repository = release_verify.CONTRACT['repository']
    pages = json.loads(gh('api', '--paginate', '--slurp', f'repos/{repository}/releases?per_page=100'))
    return [release for page in pages for release in page]


def manifests(target, drafts=False):
    """(tag, file name, asset id or None, is a draft) of `target`'s update manifest in each desktop release that has one:
    the published ones, and with `drafts` the drafts too. A release that carries ANY asset for the target (its installer, its
    checksum, a renamed manifest: every file named `Crescent-Browser-<version>-<target>...`) but not its update manifest is an
    error, never an omission: the manifest is where that release's build number is, so a release whose manifest was renamed
    or removed would otherwise drop out of the scan and let the floor fall to an older release's."""
    extension = release_verify.CONTRACT['targets'][target]['extension']
    found = []
    for release in releases():
        version = tags.history_version(release['tag_name'])  # desktop-v* and the old browser-v*: earlier releases count
        if not version or (release['draft'] and not drafts):
            continue
        prefix = f'Crescent-Browser-{version}-{target}'
        name = f'{prefix}{extension}{release_verify.UPDATE_MANIFEST_SUFFIX}'
        names = [asset['name'] for asset in release['assets']]
        carried = [asset_name for asset_name in names if asset_name.startswith(prefix)]
        if carried and name not in names and release['tag_name'] not in BEFORE_MANIFESTS.get(target, {}):
            raise ValueError(f'{release["tag_name"]} carries {", ".join(sorted(carried))} for {target} but not {name}: its build '
                             'number cannot be read, and leaving it out would let the floor fall below it. Every later release stays '
                             'refused until that manifest is back: the only remedy is to restore the missing manifest asset to this '
                             'release, from the verified backup of the release\'s assets (publishing a new release with a higher '
                             'build does not help: this check runs first and fails the same way). Do not delete the release or any '
                             'of its assets: a deleted release lowers the rollback floor, and nothing on GitHub shows that once it '
                             'is gone.')
        for asset in release['assets']:
            if asset['name'] == name:
                found.append((release['tag_name'], name, asset.get('id'), bool(release['draft'])))
    return found


def outstanding_drafts():
    """The tags of the desktop releases (desktop-v*, and the old browser-v*) that are still drafts."""
    return sorted(release['tag_name'] for release in releases() if release['draft'] and tags.history_version(release['tag_name']))


def published_manifests(target):
    """(tag, file name) of `target`'s update manifest in each published desktop release that has one."""
    return [(tag, name) for tag, name, _, _ in manifests(target)]


def download(tag, name, asset_id, draft, directory):
    """The manifest asset as a file. A draft has no tag page to download from: its asset is read by id."""
    path = Path(directory) / (tag + release_verify.UPDATE_MANIFEST_SUFFIX)
    repository = release_verify.CONTRACT['repository']
    if draft:
        if not isinstance(asset_id, int):
            raise ValueError(f'{tag}: the draft lists {name} without an asset id.')
        path.write_text(gh('api', '-H', 'Accept: application/octet-stream', f'repos/{repository}/releases/assets/{asset_id}'))
    else:
        gh('release', 'download', tag, '--repo', repository, '--pattern', name, '--output', str(path))
    return path


def fetch(target, keys, directory, drafts=False):
    """(tag, build, path) of the manifest with the highest build, or None when no release has one. Every manifest found
    must verify (a pinned key) AND be, in what it signs, this target's for the release it is published under: its product,
    channel, platform, architecture, version and installer URL. An asset that only has the right name (another
    architecture's manifest, a beta's, an older release's under a newer tag) stops the run, instead of lowering the floor
    below the build that release really had. With `drafts` a draft counts too: its number is spoken for. The path is None
    when the highest is a release from before the target had manifests (BEFORE_MANIFESTS)."""
    candidates = [(build, tag, None) for tag, build in BEFORE_MANIFESTS.get(target, {}).items()]
    for tag, name, asset_id, draft in manifests(target, drafts):
        path = download(tag, name, asset_id, draft, directory)
        try:
            build = release_verify.previous_build(path, keys, release_verify.previous_expectation(target, tag))
        except ValueError as error:
            raise ValueError(f'{tag}: {name}: {error}')
        candidates.append((build, tag, path))
    if not candidates:
        return None
    build, tag, path = max(candidates, key=lambda one: one[:2])
    return tag, build, path


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--target', required=True, choices=sorted(
        name for name, spec in release_verify.CONTRACT['targets'].items() if spec['os'] in release_verify.UPDATED_PLATFORMS))
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--keys', type=Path, default=release_verify.UPDATE_KEYS)
    parser.add_argument('--first-release', action='store_true', help='no published release has a manifest for this target yet')
    parser.add_argument('--build', type=int, help='the build number about to be released: it must be above the last release\'s, '
                        'which is checked here so that a stale number stops the run before any secret is used')
    args = parser.parse_args(argv)
    try:
        keys = update_manifest.load_keys(args.keys)
        with tempfile.TemporaryDirectory(prefix='crescent-previous-') as directory:
            found = fetch(args.target, keys, directory)
            if found is None:
                if not args.first_release:
                    raise ValueError(f'No published release has an update manifest for {args.target}. If this is its first '
                                     'release, say so: --first-release (the release workflow\'s first_release input).')
                if args.build is not None and args.build < 1:
                    raise ValueError('The build number is a positive integer.')
                print(f'No published release has an update manifest for {args.target}: this is the first.')
                return 0
            tag, build, path = found
            if args.first_release:
                raise ValueError(f'This is not the first release for {args.target}: {tag} (build {build}) is published. '
                                 'Run without --first-release (the first_release input off).')
            if args.build is not None and args.build <= build:
                raise ValueError(f'The build number {args.build} is not above the last release\'s: {tag} is build {build}. '
                                 'Dispatch the release again with a higher build.')
            if path is None:
                print(f'The last release is {tag}, build {build}, from before {args.target} had update manifests: there is no file.')
                return 0
            shutil.copyfile(path, args.output)
            print(f'The last release is {tag}, build {build}: {args.output}')
    except (ValueError, OSError, KeyError, TypeError, RuntimeError) as error:
        print(f'::error::{error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
