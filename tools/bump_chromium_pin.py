#!/usr/bin/env python3
"""Move Crescent's Chromium pin to another build of the same milestone, or on purpose to the next one.

  bump_chromium_pin.py --version 160.0.8171.0 --milestone 160 --channel Dev    show what would change (a dry run)
  bump_chromium_pin.py --latest                                                 the newest build of the pinned milestone
  bump_chromium_pin.py --latest --write                                         write tools/chromium-target.json (and the tarball pin)

The pin is tools/chromium-target.json: version, the commit of that version's tag, the milestone, the long-term track
(`stable` or `extended`) and the chromiumdash channel the build comes from (Canary, Dev, Beta, Stable, Extended). A build of
another milestone than the pinned one is refused unless `--milestone N` names it, so a routine refresh can never cross a
milestone by accident: chromiumdash's Stable feed lists the next milestone's early-stable builds weeks before its Stable
date. `--latest` asks chromiumdash for the pinned milestone on the pinned channel and cross-checks its commit against the
tag on the server. Only builds from the Stable and Extended channels have a lite source tarball; for others the tarball
pin is left alone with a note (`--no-tarball` says so explicitly).

Nothing is written without `--write`.
"""
import argparse
import datetime
import json
import os
from pathlib import Path
import re
import sys
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fetch_chromium_tarball  # noqa: E402
import rebase_chromium_patches  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'tools/chromium-target.json'
TARBALL = ROOT / 'tools/chromium-tarball.json'
CHANNELS = ('Canary', 'Dev', 'Beta', 'Stable', 'Extended')
TARBALL_CHANNELS = ('Stable', 'Extended')
TRACKS = ('stable', 'extended')
VERSION = re.compile(r'(\d+)\.(\d+)\.(\d+)\.(\d+)')
FEED = 'https://chromiumdash.appspot.com/fetch_releases?channel={channel}&platform=Mac&num={num}'
TARBALL_BASE = 'https://commondatastorage.googleapis.com/chromium-browser-official/'


class BumpError(Exception):
    pass


def version_key(version):
    match = VERSION.fullmatch(version)
    if not match:
        raise BumpError(f'Not a Chromium version: {version!r}')
    return tuple(int(part) for part in match.groups())


def milestone_of(version):
    return version_key(version)[0]


def latest_build(releases, milestone, channel):
    """The newest build of `milestone` in a chromiumdash feed (a list of release objects). None when it has none."""
    found = [r for r in releases if r.get('milestone') == milestone and r.get('channel', channel) == channel
             and VERSION.fullmatch(r.get('version', ''))]
    return max(found, key=lambda r: version_key(r['version'])) if found else None


def plan_target(pin, version, milestone, channel, track, resolve, today):
    """The new tools/chromium-target.json content for `version`, or raises BumpError."""
    new_milestone = milestone_of(version)
    pinned = pin.get('milestone') or milestone_of(pin['version'])
    if milestone is not None and milestone != new_milestone:
        raise BumpError(f'--milestone {milestone} does not match {version} (milestone {new_milestone}).')
    if new_milestone != pinned and milestone is None:
        raise BumpError(f'{version} is milestone {new_milestone}, the pin is milestone {pinned}: '
                        f'pass --milestone {new_milestone} to move on purpose.')
    channel = channel or pin.get('channel') or 'Stable'
    if channel not in CHANNELS:
        raise BumpError(f'Channel must be one of {", ".join(CHANNELS)}.')
    track = track or pin.get('track') or 'stable'
    if track not in TRACKS:
        raise BumpError(f'Track must be one of {", ".join(TRACKS)}.')
    revision = resolve(version)
    if not re.fullmatch(r'[0-9a-f]{40}', revision):
        raise BumpError(f'The tag {version} did not resolve to a 40-character commit: {revision!r}')
    new = dict(pin)
    new.update({
        'version': version, 'revision': revision, 'milestone': new_milestone, 'channel': channel, 'track': track,
        'releaseFeed': FEED.format(channel=channel, num=1),
        'verifiedOn': today,
        'status': f'pinned from the {channel} channel on {today}; checkout, hooks, build and gates not yet verified',
    })
    return new


def plan_tarball(version, fetch_text, head_size):
    """The new tools/chromium-tarball.json content, from Google's own .hashes file and the file's length."""
    name = f'chromium-{version}-lite.tar.xz'
    hashes = fetch_chromium_tarball.parse_hashes(fetch_text(TARBALL_BASE + name + '.hashes'), name)
    digest = hashes.get('sha256')
    if not digest or not re.fullmatch(r'[0-9a-f]{64}', digest):
        raise BumpError(f'No sha256 for {name} in its .hashes file.')
    size = head_size(TARBALL_BASE + name)
    return {
        'version': version, 'file': name, 'url': TARBALL_BASE + name, 'hashesUrl': TARBALL_BASE + name + '.hashes',
        'sha256': digest, 'size': size, 'topDirectory': f'chromium-{version}',
        'retrieved': datetime.date.today().isoformat(),
        'note': ('Hash and size are Google\'s own published values for this file (the .hashes file next to it, and the HTTP '
                 'length); they are the only source of this pin. Verify against the git checkout\'s tag with '
                 'tools/fetch_chromium_tarball.py --compare-tree.'),
    }


def http_text(url):
    with urllib.request.urlopen(url, timeout=60) as response:
        return response.read(1 << 20).decode('utf-8', 'replace')


def http_json(url):
    return json.loads(http_text(url))


def http_head_size(url):
    request = urllib.request.Request(url, method='HEAD')
    with urllib.request.urlopen(request, timeout=60) as response:
        length = response.headers.get('Content-Length')
    if not length or not length.isdigit():
        raise BumpError(f'{url} did not give its length.')
    return int(length)


def run(args, pin, tarball, fetch_json=http_json, fetch_text=http_text, head_size=http_head_size,
        resolve=rebase_chromium_patches.resolve_tag, today=None):
    """Returns (new target, new tarball or None, notes). Raises BumpError."""
    today = today or datetime.date.today().isoformat()
    notes = []
    channel = args.channel or pin.get('channel') or 'Stable'
    version = args.version
    if args.latest:
        if version:
            raise BumpError('Give --version or --latest, not both.')
        pinned = pin.get('milestone') or milestone_of(pin['version'])
        milestone = args.milestone or pinned
        releases = fetch_json(FEED.format(channel=channel, num=30))
        item = latest_build(releases, milestone, channel)
        if not item:
            raise BumpError(f'chromiumdash lists no milestone {milestone} build on the {channel} channel.')
        version = item['version']
        official = (item.get('hashes') or {}).get('chromium')
        actual = resolve(version)
        if official and official != actual:
            raise BumpError(f'chromiumdash says {version} is {official} but the tag on the server is {actual}.')
        notes.append(f'newest {channel} build of milestone {milestone}: {version}')
    if not version:
        raise BumpError('Give --version or --latest.')
    target = plan_target(pin, version, args.milestone, channel, args.track, resolve, today)
    new_tarball = None
    if args.no_tarball:
        notes.append('tarball pin left alone (--no-tarball)')
    elif channel in TARBALL_CHANNELS:
        new_tarball = plan_tarball(version, fetch_text, head_size)
    else:
        notes.append(f'no lite tarball for the {channel} channel: tarball pin left at {tarball.get("version")}')
    return target, new_tarball, notes


def write_all(files):
    """Write {path: text} so that the pin and the tarball pin change together. Every file is written beside its target
    first; only when all of those succeed are they moved into place, and if a move fails, the files already moved are put
    back, so either all of them change or none does."""
    temporary, backups, moved = {}, {}, []
    try:
        for path, text in files.items():
            temp = path.with_name(path.name + '.tmp')
            temporary[path] = temp  # registered before the write, so a partial file is cleaned up too
            temp.write_text(text)
            backups[path] = path.read_bytes() if path.exists() else None
        for path, temp in temporary.items():
            os.replace(temp, path)
            moved.append(path)
    except BaseException:
        for path in reversed(moved):
            try:
                if backups[path] is None:
                    path.unlink()
                else:
                    path.write_bytes(backups[path])
            except OSError:
                pass
        raise
    finally:
        for temp in temporary.values():
            if temp.exists():
                temp.unlink()


def main(argv=None, **injected):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--version')
    parser.add_argument('--latest', action='store_true')
    parser.add_argument('--milestone', type=int, help='the milestone this bump is allowed to move to')
    parser.add_argument('--channel', choices=CHANNELS)
    parser.add_argument('--track', choices=TRACKS)
    parser.add_argument('--no-tarball', action='store_true')
    parser.add_argument('--write', action='store_true')
    parser.add_argument('--target', type=Path, default=TARGET)
    parser.add_argument('--tarball', type=Path, default=TARBALL)
    args = parser.parse_args(argv)
    try:
        pin = json.loads(args.target.read_text())
        tarball = json.loads(args.tarball.read_text()) if args.tarball.exists() else {}
        target, new_tarball, notes = run(args, pin, tarball, **injected)
    except (BumpError, rebase_chromium_patches.RebaseError, OSError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    for key in sorted(set(pin) | set(target)):
        if pin.get(key) != target.get(key):
            print(f'  {key}: {pin.get(key)!r} -> {target.get(key)!r}')
    if new_tarball:
        print(f'  tarball: {tarball.get("version")!r} -> {new_tarball["version"]!r} ({new_tarball["size"]} bytes)')
    for note in notes:
        print('  note:', note)
    if args.write:
        files = {args.target: json.dumps(target, indent=2) + '\n'}
        if new_tarball:
            files[args.tarball] = json.dumps(new_tarball, indent=2) + '\n'
        try:
            write_all(files)
        except OSError as error:
            print(f'error: nothing was changed: {error}', file=sys.stderr)
            return 1
        print('Written. Next: tools/checkout-chromium.py --fetch, then the rebase tool\'s install step.')
    else:
        print('Dry run: nothing written (pass --write).')
    return 0


if __name__ == '__main__':
    sys.exit(main())
