"""Stage a verified release for owner publication; never overwrites an existing release.

Before it creates the draft it checks, in this order:
  1. that no other desktop draft is waiting (a desktop-v* draft, or a browser-v* one: the first release was made under that
     name and both families are the same product): ONE outstanding draft at a time. Two drafts could be published in
     either order, and the older one published after the newer would put a lower build number after a higher one; with one
     at a time the owner's order is simply "publish it or delete it, then dispatch the next release" (docs/releases.md);
  2. that each macOS and Windows build number is above every build already spoken for, the last published release's and any draft's
     (the second guard: a draft that this tool's listing could not see is not a reason to risk a duplicate).
The workflow runs this job one run at a time (release.yml, the `draft` job's concurrency group), so these checks and the creation
of the draft are not interleaved with another run's.
"""
import hashlib, json, os, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import previous_manifest  # noqa: E402
import tags  # noqa: E402
import update_manifest  # noqa: E402
from verify import inspect, verify_update_manifests, CONTRACT, UPDATED_PLATFORMS, UPDATE_KEYS, UPDATE_MANIFEST_SUFFIX  # noqa: E402


def check_one_draft(drafts):
    """Refuse while any desktop draft is outstanding, this tag's included. Two drafts could be published in either order, and
    publishing the older one after the newer would put a lower build number after a higher one for every Mac that took the
    newer (a build number is only ever checked against what is published). With one draft at a time the owner's order is
    simply: publish it or delete it, then dispatch the next release. Returns the empty list."""
    if drafts:
        raise ValueError(f'The draft release {", ".join(drafts)} is still waiting. Publish it, or delete it, before a new '
                         'draft is made: two drafts could be published out of order, and the older one would then put a '
                         'lower build number after a higher one.')
    return drafts


def check_build_numbers(directory, data, keys, fetch=previous_manifest.fetch):
    """Refuse a release whose macOS or Windows build is not above the highest build of any published release or draft of the same
    target. `fetch` is previous_manifest.fetch (a parameter for the tests). Returns [(target, build, reserved)]."""
    checked = []
    for target, item in data['targets'].items():
        if CONTRACT['targets'][target]['os'] not in UPDATED_PLATFORMS:
            continue
        manifest = update_manifest.parse_strict((directory / (item['file'] + UPDATE_MANIFEST_SUFFIX)).read_bytes())['manifest']
        build = int(manifest['build'])
        with tempfile.TemporaryDirectory(prefix='crescent-reserved-') as scratch:
            found = fetch(target, keys, scratch, drafts=True)
        if found is not None:
            tag, reserved, _ = found
            if build <= reserved:
                raise ValueError(f'Build {build} for {target} is not above {reserved}, which {tag} already holds (a published '
                                 'release or a draft): use a higher build number, or delete that draft.')
        checked.append((target, build, found[1] if found else None))
    return checked


UNSIGNED_WINDOWS = """**Windows: this installer is not signed.** Windows shows "Windows protected your PC" when you open it. Compare its SHA-256 with `SHA256SUMS.txt` below,
then choose More info and Run anyway. An installed Crescent since v0.1.7 updates itself; v0.1.6 needs this installer once, run over it. It cannot be made the default browser yet."""


def release_notes(version, commit, targets, unsigned_windows=False):
    """The draft's first text. It calls an installer signed only when it is."""
    windows = any(target.startswith('windows-') for target in targets)
    if unsigned_windows and not windows:
        raise SystemExit('windows_unsigned was asked for, but there is no Windows installer.')
    signed = [target for target in targets if not (unsigned_windows and target.startswith('windows-'))]
    lines = ['Crescent Browser ' + version]
    if signed:
        lines.append('Production-signed installers verified by the release workflow' + (': ' + ', '.join(sorted(signed)) if unsigned_windows else '') +
                     '. Review and approve release notes before publishing.')
    if unsigned_windows:
        lines.append(UNSIGNED_WINDOWS)
    return '\n\n'.join([*lines, 'Source commit: `' + commit + '`']) + '\n'


def main():
    directory = Path('release-input'); tag = os.environ['RELEASE_TAG']; commit = os.environ['SOURCE_COMMIT']
    if os.environ['GH_REPO'] != CONTRACT['repository']:
        raise SystemExit('Unexpected release repository.')
    data = inspect(directory, tag, commit)  # accepts only a desktop-v tag: a new release is never made under browser-v
    version = tags.new_version(tag)  # the release is titled by its vMAJOR.MINOR.PATCH, not by the product's tag prefix
    # Re-checked here: the updater fetches these manifests from the release.
    manifests = verify_update_manifests(directory, data)
    try:
        check_one_draft(previous_manifest.outstanding_drafts())
        check_build_numbers(directory, data, update_manifest.load_keys(UPDATE_KEYS))
    except (ValueError, OSError, RuntimeError) as error:
        raise SystemExit(str(error))
    paths = []
    for target, item in data['targets'].items():
        paths.append(directory / item['file'])
        if target.startswith('linux-'):
            paths.append(directory / (item['file'] + '.asc'))
    paths += manifests
    checksums = directory / 'SHA256SUMS.txt'
    checksums.write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n' for p in paths))
    manifest = directory / 'release.json'; manifest.write_text(json.dumps(data, indent=2) + '\n')
    notes = directory / 'release-notes.md'; notes.write_text(release_notes(version, commit, data['targets'], os.environ.get('WINDOWS_UNSIGNED') == 'true'), encoding='utf-8')
    subprocess.run(['gh', 'release', 'create', tag, *map(str, paths), str(checksums), str(manifest), '--repo', CONTRACT['repository'], '--verify-tag', '--draft', '--title', 'Crescent Browser ' + version, '--notes-file', str(notes)], check=True)
    keys = update_manifest.load_keys(UPDATE_KEYS)
    waiting = sorted({key for m in manifests for key in update_manifest.missing_signers(
        keys, {entry['keyId'] for entry in json.loads(m.read_text())['signatures']})})
    if waiting:
        print(f'::warning::Not ready to publish: {", ".join(waiting)} must sign the update manifests of this draft first '
              '(docs/signing.md, "The key that is not on GitHub"). Until then browsers refuse the update.')


if __name__ == '__main__':
    main()
