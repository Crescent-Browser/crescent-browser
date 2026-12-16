#!/usr/bin/env python3
"""Install a packaged QA app at the one fixed QA location with one bundle identity.

Every QA build uses bundle ID com.crescentbrowser.macos.qa (see package-macos-dev.py),
so macOS asks for per-app permissions such as notifications at most once. To keep
Launch Services from resolving an older copy with that same identity, this script:

  1. refuses to run while any Crescent QA copy is still running (quit them first);
  2. replaces ~/Applications/Crescent QA/Crescent QA.app with the new build
     (copied as signed), only if nothing has appeared there meanwhile (an exclusive rename);
  3. unregisters every other registered QA/dev copy (a bundle ID com.crescentbrowser.macos.<something>, or one
     still under the retired org.crescent.browser prefix) from Launch Services (registration only; files are
     not touched unless --retire is given). The production browser (com.crescentbrowser.macos) and any
     registration that does not say which app it is are never unregistered;
  4. with --retire, moves older per-build QA BUNDLES under ~/Applications/Crescent*/ to the Trash (reversible),
     each bundle by itself, and registers only the new copy.

What is at that path now is replaced for good, so it must be a Crescent QA app: a real folder with a real Contents folder
(no symbolic link at its top or in Contents), a Contents/Info.plist that names a bundle ID com.crescentbrowser.macos.qa or
com.crescentbrowser.macos.qa.<run>, and the executable that plist names. An ordinary file, a link, a folder of something
else, a release or other app, or a plist with no executable behind it is left alone and the script stops first. The check is
made twice: before anything is copied, and again on the occupant after it has been moved aside (it can change while the new
build is copied and verified): a mismatch puts it straight back, before Launch Services or older folders are touched.

The app is named Crescent QA.app so that it never shows as "Crescent Browser" (the release's name) in the Applications or Open
dialogs. An older QA copy at ~/Applications/Crescent QA/Crescent Browser.app is migrated: it must pass the same checks as the app
it replaces (a real QA bundle with its executable), and only after the new copy is installed is it moved to the Trash (reversible,
as --retire does) and unregistered from Launch Services. When it is not a QA bundle it is left where it is, with a note.

Before anything is changed, the new build is copied beside the installed one and that
copy is verified; only a copy that passed replaces the installed app. Only the Crescent
team's signature is installed (RKS6P2346W, docs/signing.md); another team's never is.

It refuses an ad-hoc signed build unless --allow-adhoc is given: the keychain knows an
ad-hoc app only by that one build's code hash, so after every new QA build macOS would ask
for the login password again before the browser could read its own key. Package QA builds
with the Crescent team's identity instead (tools/package-macos-dev.py --identity ...
--team-id ...; docs/signing.md): then only the first team-signed build asks, once.

--retire moves only whole QA bundles (the same test as for the app it replaces: a bundle ID com.crescentbrowser.macos.qa or
com.crescentbrowser.macos.qa.<run>, docs/identifiers.md, a real Contents folder and its executable), each by itself: never a
folder, never what else is in the folder (an owner's note, a release app, any other bundle), never a linked folder, and never the
app that was just installed (even when another name leads to it: a link, or on a case-insensitive volume another spelling of the
folder's name). A registration at the production browser's path is never unregistered, whatever the dump says it is. A `Crescent QA` folder or app that is a symbolic link is
refused before anything is copied, moved or retired (an app that is a link, likewise).

User data directories are never touched.
"""
import argparse
import ctypes
import errno
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile
import time

LSREGISTER = ('/System/Library/Frameworks/CoreServices.framework/Frameworks/'
              'LaunchServices.framework/Support/lsregister')
QA_ID = 'com.crescentbrowser.macos.qa'
RELEASE_TEAM = 'RKS6P2346W'  # docs/signing.md: every Crescent signing identity belongs to this team
# What codesign itself must find on a team-signed copy: a certificate Apple issued to the team, signing this app.
REQUIREMENT = f'anchor apple generic and certificate leaf[subject.OU] = "{RELEASE_TEAM}" and identifier "{QA_ID}"'

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools/release'))
import stable_signature  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument('source', type=Path, help='Packaged QA app from tools/package-macos-dev.py --qa')
parser.add_argument('--retire', action='store_true', help='Move older ~/Applications/Crescent*/ QA copies to the Trash')
parser.add_argument('--allow-adhoc', action='store_true',
                    help='Install an ad-hoc signed build anyway (macOS will ask for the login keychain password '
                         'the first time it opens the QA profile, and after every later ad-hoc build)')
args = parser.parse_args()

source = args.source.expanduser().resolve()
info = plistlib.loads((source / 'Contents/Info.plist').read_bytes())
if info.get('CFBundleIdentifier') != QA_ID:
    sys.exit(f'Expected bundle ID {QA_ID}; package with tools/package-macos-dev.py --qa.')
shown = subprocess.run(['codesign', '-dv', '--verbose=2', str(source)], capture_output=True, text=True)
signed_by = stable_signature.signer(shown.stdout + shown.stderr)
if signed_by['adhoc']:
    if not args.allow_adhoc:
        sys.exit('This QA build is signed ad hoc, so macOS would ask for the login keychain password again the '
                 'first time it opens the QA profile. Package it with the Crescent team identity '
                 '(tools/package-macos-dev.py --qa --identity "Developer ID Application: Minyu Gao (RKS6P2346W)" '
                 '--team-id RKS6P2346W; docs/signing.md), or pass --allow-adhoc to install it anyway.')
    print('note: installing an ad-hoc signed build (--allow-adhoc): expect the keychain password prompt.',
          file=sys.stderr)
elif signed_by['team'] != RELEASE_TEAM:
    sys.exit(f'This QA build is signed by {signed_by["authority"]!r} (team {signed_by["team"]}). Only a build signed by the '
             f'Crescent team {RELEASE_TEAM}, or an ad-hoc one with --allow-adhoc, is installed.')
else:
    requirement = subprocess.run(['codesign', '-d', '-r-', str(source)], capture_output=True, text=True)
    problems = stable_signature.requirement_problems(requirement.stdout + requirement.stderr, QA_ID,
                                                     RELEASE_TEAM, team_in_requirement=False,
                                                     certificate_name=signed_by['authority'])
    if problems:
        sys.exit('This QA build\'s signature would not keep the keychain\'s trust from build to build: '
                 + '; '.join(problems))
home_apps = Path.home() / 'Applications'
target = home_apps / 'Crescent QA' / 'Crescent QA.app'
# Where QA copies were installed before the QA app got its own name (it shared the release's name, "Crescent Browser").
legacy = target.parent / 'Crescent Browser.app'
# The install folder is a real folder: through a link, the new app would also be at another folder's path, and retiring "older
# copies" there would move the new app to the Trash (a `Crescent QA` linked to another folder did exactly that). An installed app
# that is itself a link is refused below, by the occupant check, before anything is copied.
if target.parent.is_symlink():
    sys.exit(f'{target.parent} is a symbolic link. The QA app is installed into a real folder, so that what is replaced and what '
             'is retired are never the same place under two names: remove the link (or install this build by hand). '
             'Nothing was changed.')

# Match the executable, not arguments: a fixture server may retain the browser
# path in its argv after the actual browser has quit normally.
processes = subprocess.run(['ps', '-ww', '-axo', 'pid=,comm='],
                           capture_output=True, text=True, check=True).stdout


def is_test_copy_executable(command):
    """True for the executable of a copy this install could collide with: the install path, the former QA name, or any app one level
    down in ~/Applications/Crescent*/ (`Crescent QA <date>.app`, `Crescent Dev.app`). The release (`/Applications/Crescent
    Browser.app`, or one in ~/Applications itself) is never one: it must not block a QA install."""
    suffix = '/Contents/MacOS/Crescent Browser'
    if not command.endswith(suffix):
        return False
    app = Path(command[:-len(suffix)])
    if app.suffix != '.app':
        return False
    folded = str(app).casefold()
    if folded in (str(target).casefold(), str(legacy).casefold()):
        return True
    return str(app.parent.parent).casefold() == str(home_apps).casefold() and app.parent.name.casefold().startswith('crescent')


running = '\n'.join(line.strip() for line in processes.splitlines()
                    if len(line.split(None, 1)) == 2 and is_test_copy_executable(line.split(None, 1)[1].strip()))
if running:
    sys.exit('Quit running Crescent copies first:\n' + running)



def occupant_problem(path):
    """Why what is at `path` is not a Crescent QA app this script may replace, or None (nothing there, or a QA bundle). A QA
    bundle is a real folder (no link at its top, none directly in it or in Contents) with a real Contents folder, a readable
    Contents/Info.plist whose bundle ID is com.crescentbrowser.macos.qa[.<run>], and the executable that plist names, a
    regular file in a real Contents/MacOS. The replaced app is deleted for good, so anything else (a file, a link, a folder
    of something else, a release or another app, a plist with nothing behind it) stays."""
    if path.is_symlink():
        return 'a symbolic link'
    if not path.exists():
        return None
    if not path.is_dir():
        return 'a file, not an app folder'
    contents = path / 'Contents'
    if contents.is_symlink() or not contents.is_dir():
        return 'a folder without a real Contents folder'
    for folder in (path, contents):
        try:
            links = sorted(entry.name for entry in folder.iterdir() if entry.is_symlink())
        except OSError:
            return 'a folder that cannot be read'
        if links:
            return f'a bundle with a symbolic link in {folder.relative_to(path.parent)} ({links[0]})'
    plist = contents / 'Info.plist'
    if not plist.is_file():
        return 'a folder without Contents/Info.plist'
    try:
        info = plistlib.loads(plist.read_bytes())
    except Exception:  # unreadable or not a property list
        return 'a folder whose Info.plist cannot be read'
    identifier = info.get('CFBundleIdentifier')
    if not isinstance(identifier, str) or not (identifier == QA_ID or identifier.startswith(QA_ID + '.')):
        return f'an app with bundle ID {identifier!r}'
    executable = info.get('CFBundleExecutable')
    if not isinstance(executable, str) or not executable or '/' in executable or executable in ('.', '..'):
        return 'a QA-looking plist that names no executable'
    macos = contents / 'MacOS'
    if macos.is_symlink() or not macos.is_dir() or macos.joinpath(executable).is_symlink() \
            or not macos.joinpath(executable).is_file():
        return f'a QA-looking plist without its executable Contents/MacOS/{executable}'
    return None


occupant = occupant_problem(target)
if occupant:
    sys.exit(f'{target} is {occupant}, not a Crescent QA app ({QA_ID}). This installer replaces only a QA copy, and what it '
             'replaces is deleted: move that aside yourself if it is meant to go. Nothing was changed.')

# An older copy under the former name is migrated only when it is a real QA bundle; anything else there is not ours to move.
legacy_note = None
if os.path.lexists(legacy):
    legacy_problem = occupant_problem(legacy)
    if legacy_problem:
        legacy_note = f'{legacy} is {legacy_problem}, not a Crescent QA app, so it was left where it is.'
        print('note: ' + legacy_note, file=sys.stderr)

# Copy the new build beside the installed one and verify that copy. Nothing else is changed until it has passed.
target.parent.mkdir(parents=True, exist_ok=True)
staging = Path(tempfile.mkdtemp(prefix='.installing-', dir=target.parent))
staged = staging / target.name
try:
    subprocess.run(['cp', '-cR', str(source), str(staged)], check=True)
    required = [] if signed_by['adhoc'] else ['-R=' + REQUIREMENT]
    subprocess.run(['codesign', '--verify', '--deep', '--strict', *required, str(staged)], check=True)
    if plistlib.loads((staged / 'Contents/Info.plist').read_bytes()).get('CFBundleIdentifier') != QA_ID:
        raise ValueError(f'the copy is not {QA_ID}')
except (subprocess.CalledProcessError, OSError, ValueError) as error:
    shutil.rmtree(staging, ignore_errors=True)
    sys.exit(f'The staged copy of the new build did not verify (or could not be made); nothing was changed: {error}')

# Move what is at the install path aside NOW, and look at what was moved (not at what was there when the first check ran: it can
# change while the copy is made and verified). Only a QA bundle goes on to be deleted; anything else is put straight back,
# before Launch Services or older QA folders have been touched.
replaced = staging / 'replaced.app'
moved = os.path.lexists(target)
if moved:
    target.rename(replaced)
    moved_problem = occupant_problem(replaced)
    if moved_problem:
        try:
            replaced.rename(target)
        except OSError as error:
            sys.exit(f'What was at {target} changed during the copy and is {moved_problem}, not a Crescent QA app; it could not '
                     f'be put back and stays at {replaced}: {error}')
        shutil.rmtree(staging, ignore_errors=True)
        sys.exit(f'What was at {target} changed during the copy and is {moved_problem}, not a Crescent QA app ({QA_ID}). It was '
                 'put back untouched. Nothing was changed.')

def rename_exclusive(source, destination):
    """Rename `source` to `destination` only if nothing is there. A plain rename would replace an empty folder that appeared at the
    destination after the checks; renamex_np with RENAME_EXCL (macOS) fails with EEXIST instead, and elsewhere an existence check
    stands in for it."""
    if sys.platform == 'darwin':
        try:
            libc = ctypes.CDLL(None, use_errno=True)
            renamex_np = libc.renamex_np
            renamex_np.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]
        except (OSError, AttributeError):
            renamex_np = None
        if renamex_np is not None:
            if renamex_np(os.fsencode(source), os.fsencode(destination), 0x4) != 0:  # RENAME_EXCL
                number = ctypes.get_errno() or errno.EIO
                raise OSError(number, os.strerror(number), str(destination))
            return
    if os.path.lexists(destination):
        raise FileExistsError(errno.EEXIST, os.strerror(errno.EEXIST), str(destination))
    os.rename(source, destination)


# Put the new build in place, only if nothing has appeared there since the checks. This comes before Launch Services or any older
# copy is touched, so a refusal changes nothing else.
try:
    rename_exclusive(staged, target)
except OSError as error:
    if moved and not os.path.lexists(target):
        replaced.rename(target)  # nothing took its place: put the old QA app back (if this fails too, it stays in staging)
        shutil.rmtree(staging, ignore_errors=True)
        raise
    sys.exit(f'Something appeared at {target} while the new build was being installed ({error}), and it was not replaced. '
             f'The previous QA app is kept at {replaced} and the new build at {staged}: nothing was deleted.')


def registered_copies(dump):
    """{path: bundle ID} of the registered Crescent Browser copies in an lsregister dump that say which app they are."""
    found = {}
    for block in dump.split('-' * 80):
        path = identifier = None
        for line in block.splitlines():
            line = line.strip()
            if line.startswith('path:') and path is None:
                path = line.split(':', 1)[1].strip().split(' (')[0]
            elif line.startswith('identifier:') and identifier is None:
                identifier = line.split(':', 1)[1].strip().split(' (')[0]
        # Outer bundles only: a helper inside a copy (a mounted release DMG, say) is not a copy of its own.
        if path and identifier and path.endswith('.app') and os.path.basename(path).startswith('Crescent') \
                and '.app/Contents/' not in path:
            found[path] = identifier
    return found


def same_place(first, second):
    """True when two paths are the same place, or one holds the other. It follows links, compares the folders themselves
    (`os.path.samefile`: on a case-insensitive volume `Crescent Qa` and `Crescent QA` are one folder under two spellings, which no
    comparison of the names shows) and, whatever the volume does, the names with their case folded (an existing path that
    differs only in case is never told apart from the install path: nothing is retired or unregistered on a doubt)."""
    resolved = [Path(os.path.realpath(path)) for path in (first, second)]
    folded = [str(path).casefold() for path in resolved]
    if folded[0] == folded[1] or folded[0].startswith(folded[1] + os.sep) or folded[1].startswith(folded[0] + os.sep):
        return True
    for outer, inner in ((first, resolved[1]), (second, resolved[0])):
        for ancestor in (inner, *inner.parents):
            try:
                if os.path.samefile(outer, ancestor):
                    return True
            except FileNotFoundError:
                continue  # one of them is not there (yet): a path that does not exist is not that place
            except OSError:
                return True  # cannot tell: treated as the same place
    return False


def is_stale_copy(identifier):
    """A QA or development copy (com.crescentbrowser.macos.<anything>), or one still registered under the retired prefix
    (`org.crescent.browser.<anything>`, DEC-IDS 2026-11-24; QA copies installed before the rename). The production browser, the
    bundle ID com.crescentbrowser.macos itself, and anything that does not say which app it is, is never unregistered."""
    return identifier.startswith(('com.crescentbrowser.macos.', 'org.crescent.browser.'))


dump = subprocess.run([LSREGISTER, '-dump'], capture_output=True, text=True).stdout
unregistered = []
# The production browser's paths (its usual place, and the home Applications folder's): a registration there is never unregistered,
# whatever identifier the dump says it has (a stale entry can carry another copy's identifier at the production browser's path).
production_paths = (Path('/Applications/Crescent Browser.app'), home_apps / 'Crescent Browser.app')
for path, identifier in sorted(registered_copies(dump).items()):
    if same_place(path, target) or any(same_place(path, production) for production in production_paths):
        continue
    if is_stale_copy(identifier):
        subprocess.run([LSREGISTER, '-u', path], capture_output=True)
        unregistered.append(path)

trash = Path.home() / '.Trash' / f'Crescent QA retired {time.strftime("%Y%m%d-%H%M%S")}'
migrated = None
# The old QA copy under the former name goes only now that the new copy is installed and verified (the staged copy passed
# codesign, and what is at the install path is a QA bundle). It is looked at again right before it moves, and moves by itself.
if legacy_note is None and os.path.lexists(legacy) and occupant_problem(target) is None \
        and occupant_problem(legacy) is None and not same_place(legacy, target):
    # Move first, then look at what was moved (it can change between the check and the move), and put it back on a doubt. The main
    # loop above already unregistered the old path when Launch Services knew it. A failure is reported; the new copy is registered
    # and the receipt written regardless.
    moved_to = trash / target.parent.name / legacy.name
    try:
        moved_to.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(legacy), str(moved_to))
        moved_problem = occupant_problem(moved_to)
        if moved_problem:
            shutil.move(str(moved_to), str(legacy))
            print(f'note: what was at {legacy} changed and is {moved_problem}, not a Crescent QA app; it was put back.',
                  file=sys.stderr)
        else:
            migrated = f'{target.parent.name}/{legacy.name}'
    except OSError as error:
        print(f'note: the old QA copy at {legacy} could not be moved to the Trash ({error}); it stays where it is or at '
              f'{moved_to}.', file=sys.stderr)

retired = []
if args.retire:
    # Only QA BUNDLES go to the Trash, each by itself: never a folder, never what else is in it (an owner's note, a release app, a
    # bundle that is not the QA identity or not a whole bundle).
    for folder in sorted(home_apps.glob('Crescent*')):
        if folder == target.parent or folder.is_symlink() or not folder.is_dir():
            continue
        for app in sorted(folder.glob('*.app')):
            if same_place(app, target):  # the new app, reached by another name: never retired
                continue
            if app.name.startswith('Crescent') and occupant_problem(app) is None and app.exists():
                (trash / folder.name).mkdir(parents=True, exist_ok=True)
                shutil.move(str(app), str(trash / folder.name / app.name))
                retired.append(f'{folder.name}/{app.name}')

shutil.rmtree(staging)  # the moved-aside QA app that was checked above (and the staging folder), nothing else
subprocess.run([LSREGISTER, '-f', str(target)], check=True)
receipt = {'app': str(target), 'bundleId': QA_ID, 'source': str(source),
           'signing': 'ad hoc' if signed_by['adhoc'] or not signed_by['team'] else signed_by['authority'],
           'teamId': None if signed_by['adhoc'] else signed_by['team'],
           'unregisteredCopies': len(unregistered), 'retiredBundles': retired, 'migratedOldCopy': migrated,
           'installedAt': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}
(root / 'build/qa-install.json').write_text(json.dumps(receipt, indent=2) + '\n')
print(json.dumps(receipt, indent=2))
