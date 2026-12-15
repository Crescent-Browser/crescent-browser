"""Check what a desktop release run builds, before any build starts.

The release workflow is dispatched from the tag itself ("Use workflow from: desktop-vX.Y.Z"), so every job of the run
checks out and builds the tag's commit. This step refuses anything else: another repository, a tag outside the desktop-v
family (ios-v*, android-v* and hub-v* are other products; browser-v* is the first release's old name and cannot start a
new release), a dispatch from a branch, a tag whose commit is not on main, an unknown platform list, a build number that
is not a positive integer. It runs in a checkout with full history.

Environment: GH_REPO, RELEASE_TAG, GITHUB_REF_TYPE, GITHUB_REF_NAME, GITHUB_SHA, PLATFORMS, BUILD_NUMBER, GITHUB_OUTPUT.
Outputs: commit, version (MAJOR.MINOR.PATCH), build, platforms (a JSON list) and macos, windows, linux (true or false).
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tags  # noqa: E402
from assemble import PLATFORM_TARGETS, AssembleError, parse_platforms  # noqa: E402

REPOSITORY = 'Crescent-Browser/crescent-browser'
MAX_BUILD = 2 ** 53 - 1


def git(*args):
    return subprocess.run(['git', *args], capture_output=True, text=True)


def check(env):
    tag = env.get('RELEASE_TAG', '')
    if env.get('GH_REPO') != REPOSITORY or not tags.new_version(tag):
        raise SystemExit('Check the release repository and the stable desktop tag (desktop-vMAJOR.MINOR.PATCH; '
                         'ios-v*, android-v* and hub-v* are other products).' + (
                             ' browser-v* is the old name of the first release: a new release is made under desktop-v*.'
                             if tags.legacy_version(tag) else ''))
    if env.get('GITHUB_REF_TYPE') != 'tag' or env.get('GITHUB_REF_NAME') != tag:
        raise SystemExit(f'Dispatch the release from the tag itself: choose {tag} under "Use workflow from", not a branch.')
    try:
        platforms = parse_platforms(env.get('PLATFORMS', ''))
    except AssembleError as error:
        raise SystemExit(str(error))
    build = env.get('BUILD_NUMBER', '').strip()
    if not re.fullmatch(r'[1-9][0-9]*', build) or int(build) > MAX_BUILD:
        raise SystemExit('The build number is a positive integer, higher than the last release\'s (update manifests '
                         'refuse a lower one).')
    resolved = git('rev-parse', '--verify', 'refs/tags/' + tag + '^{commit}')
    commit = resolved.stdout.strip()
    if resolved.returncode or not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise SystemExit(f'The tag {tag} does not resolve to a commit in this checkout.')
    if commit != env.get('GITHUB_SHA'):
        raise SystemExit('The run is not building the tag\'s commit.')
    if git('rev-parse', '--verify', 'refs/remotes/origin/main').returncode:
        raise SystemExit('The checkout has no origin/main to compare with (it needs full history).')
    if git('merge-base', '--is-ancestor', commit, 'refs/remotes/origin/main').returncode:
        raise SystemExit(f'The commit of {tag} is not on main. Release only reviewed, merged commits.')
    values = {'commit': commit, 'version': tags.new_bare_version(tag), 'build': build,
              'platforms': json.dumps(platforms)}
    values.update({name: 'true' if name in platforms else 'false' for name in PLATFORM_TARGETS})
    return values


def main():
    values = check(os.environ)
    lines = ''.join(f'{key}={value}\n' for key, value in values.items())
    if os.environ.get('GITHUB_OUTPUT'):
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as output:
            output.write(lines)
    print(lines, end='')


if __name__ == '__main__':
    main()
