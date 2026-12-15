"""The QA installer (tools/install-qa-app.py): which signature it accepts, and that the installed app is replaced only
once a copy of the new one has verified.

Nothing real is touched: HOME is a temporary folder (checked before the script runs), the script runs from a copy in it,
and subprocess.run is a fake, so Launch Services, the process list and the Trash of this machine are never used. The
macOS class lets the real `codesign` and `cp` work on throwaway ad hoc apps inside that folder."""
import ctypes
import errno
import io
import os
import plistlib
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
sys.path.insert(0, str(ROOT / 'tools'))
import ci_build  # noqa: E402

QA = 'com.crescentbrowser.macos.qa'
TEAM = 'RKS6P2346W'
OTHER = 'ZZZZZZZZZZ'
PINNED = f'-R=anchor apple generic and certificate leaf[subject.OU] = "{TEAM}" and identifier "{QA}"'
REAL_RUN = subprocess.run


class Installer(unittest.TestCase):
    real_codesign = False

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-qa-install-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.home, self.tree = self.root / 'home', self.root / 'tree'
        shutil.copytree(ROOT / 'tools/release', self.tree / 'tools/release', ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copy(ROOT / 'tools/install-qa-app.py', self.tree / 'tools/install-qa-app.py')
        (self.tree / 'build').mkdir()
        self.folder = self.home / 'Applications/Crescent QA'
        self.target = self.folder / 'Crescent Browser.app'
        self.candidate = self.app(self.root / 'candidate/Crescent Browser.app', 'candidate')
        self.app(self.target, 'installed')

    def app(self, path, marker, bundle_id=QA, executable=True):
        (path / 'Contents/Resources').mkdir(parents=True)
        (path / 'Contents/Info.plist').write_bytes(plistlib.dumps(
            {'CFBundleIdentifier': bundle_id, 'CFBundleExecutable': 'Crescent Browser'}))
        (path / 'Contents/Resources/marker').write_text(marker)
        if executable:
            (path / 'Contents/MacOS').mkdir()
            (path / 'Contents/MacOS/Crescent Browser').write_bytes(b'#!/bin/sh\n')
            (path / 'Contents/MacOS/Crescent Browser').chmod(0o755)
        return path

    def installed(self):
        marker = self.target / 'Contents/Resources/marker'
        return marker.read_text() if marker.exists() else None

    def install(self, *extra, team=TEAM, adhoc=False, verify=0, copy=0, dump='', on_verify=None):
        """Run the script on the candidate. Returns (exit status or message, the commands it ran)."""
        calls = []

        def fake(command, *args, **kwargs):
            command = [str(part) for part in command]
            calls.append(command)
            code, out, err = 0, '', ''
            if command[0] in ('codesign', 'cp') and self.real_codesign:
                for part in command[1:]:
                    if part.startswith('/'):
                        self.assertIn(self.root, [self.root, *Path(part).parents], command)
                return REAL_RUN(command, *args, **kwargs)
            if command[:2] == ['codesign', '-dv']:
                if adhoc:
                    err = f'Identifier={QA}\nSignature=adhoc\nTeamIdentifier=not set\n'
                elif team:
                    err = f'Identifier={QA}\nAuthority=Developer ID Application: Someone ({team})\nTeamIdentifier={team}\n'
                else:
                    err = f'Identifier={QA}\nAuthority=Self Signed\nTeamIdentifier=not set\n'
            elif command[:3] == ['codesign', '-d', '-r-']:
                out = (f'designated => identifier "{QA}" and anchor apple generic and certificate leaf[subject.OU] = '
                       f'{team}\n')
            elif command[:2] == ['codesign', '--verify']:
                code = verify
                if on_verify:
                    on_verify(command)
            elif command[0] == 'cp':
                code = copy
                if not code:
                    shutil.copytree(command[-2], command[-1], symlinks=True)
            elif command[0] == 'ps':
                pass
            elif command[0].endswith('/lsregister'):
                out = dump if command[1] == '-dump' else ''
            else:
                raise AssertionError(f'unexpected command {command}')
            if code and kwargs.get('check'):
                raise subprocess.CalledProcessError(code, command, out, err)
            return subprocess.CompletedProcess(command, code, out, err)

        argv = ['install-qa-app.py', str(self.candidate), *extra]
        patches = [mock.patch.dict(os.environ, {'HOME': str(self.home), 'USERPROFILE': str(self.home)}),
                   mock.patch.object(subprocess, 'run', fake), mock.patch.object(sys, 'argv', argv),
                   mock.patch.object(sys, 'path', list(sys.path)), mock.patch.object(sys, 'dont_write_bytecode', True),
                   mock.patch('sys.stdout', new_callable=io.StringIO), mock.patch('sys.stderr', new_callable=io.StringIO)]
        if not self.real_codesign:
            patches.append(mock.patch.object(subprocess, 'Popen', side_effect=AssertionError('no process may start')))
        for patcher in patches:
            patcher.start()
        try:
            self.assertEqual(Path.home(), self.home)
            runpy.run_path(str(self.tree / 'tools/install-qa-app.py'), run_name='__main__')
            return 0, calls
        except SystemExit as error:
            return error.code, calls
        finally:
            for patcher in reversed(patches):
                patcher.stop()

    def assertUntouched(self, code, calls):
        self.assertNotIn(code, (0, None))
        self.assertEqual(self.installed(), 'installed')
        self.assertEqual([p.name for p in self.folder.iterdir()], ['Crescent Browser.app'])  # no staged copy is left
        changes = [c for c in calls if c[0].endswith('/lsregister') and c[1] != '-dump']
        self.assertEqual(changes, [])


class Signer(Installer):
    def test_the_pinned_team_is_the_release_team(self):
        script = (ROOT / 'tools/install-qa-app.py').read_text()
        self.assertEqual(re.findall(r"^RELEASE_TEAM = '(\w+)'", script, re.M), [TEAM])
        self.assertIn(f'({TEAM})', ci_build.IDENTITY)

    def test_another_teams_signature_is_refused(self):
        for extra in ((), ('--allow-adhoc',)):
            with self.subTest(extra=extra):
                code, calls = self.install(*extra, team=OTHER)
                self.assertUntouched(code, calls)
                self.assertIn(TEAM, str(code))
                self.assertIn(OTHER, str(code))
                self.assertFalse([c for c in calls if c[0] == 'cp'])

    def test_a_signature_without_a_team_is_not_an_ad_hoc_one(self):
        for extra in ((), ('--allow-adhoc',)):
            with self.subTest(extra=extra):
                code, calls = self.install(*extra, team=None)
                self.assertUntouched(code, calls)

    def test_ad_hoc_needs_the_flag(self):
        code, calls = self.install(adhoc=True)
        self.assertUntouched(code, calls)
        self.assertIn('--allow-adhoc', str(code))
        code, calls = self.install('--allow-adhoc', adhoc=True)
        self.assertEqual((code, self.installed()), (0, 'candidate'))
        verified = [c for c in calls if c[:2] == ['codesign', '--verify']]
        self.assertEqual(len(verified), 1)
        self.assertFalse([part for part in verified[0] if part.startswith('-R')])  # nothing to require of ad hoc


class Replacement(Installer):
    def test_a_staged_copy_is_verified_for_the_team_before_anything_changes(self):
        seen = []

        def on_verify(command):
            staged = Path(command[-1])
            seen.append((self.installed(), staged, (staged / 'Contents/Resources/marker').read_text(), command))

        code, calls = self.install(on_verify=on_verify)
        self.assertEqual(code, 0)
        self.assertEqual(len(seen), 1)
        installed, staged, marker, command = seen[0]
        self.assertEqual((installed, marker), ('installed', 'candidate'))
        self.assertNotEqual(staged, self.target)
        self.assertIn(PINNED, command)
        self.assertIn('--deep', command)
        self.assertIn('--strict', command)
        self.assertEqual(self.installed(), 'candidate')
        self.assertEqual([p.name for p in self.folder.iterdir()], ['Crescent Browser.app'])
        self.assertEqual(calls[-1][1:], ['-f', str(self.target)])

    def test_a_copy_that_fails_leaves_the_installed_app(self):
        other = self.home / 'Applications/Crescent QA old'
        self.app(other / 'Crescent Browser.app', 'older')
        dump = f'path: {other}/Crescent Browser.app (0x1)\nidentifier: {QA}\n'
        for failure in ({'verify': 1}, {'verify': 3}, {'copy': 1}):
            with self.subTest(failure=failure):
                code, calls = self.install('--retire', dump=dump, **failure)
                self.assertUntouched(code, calls)
                self.assertTrue(other.is_dir())
                self.assertFalse((self.home / '.Trash').exists())

    def test_a_copy_of_another_app_is_refused(self):
        def on_verify(command):  # the source changed after its bundle ID was read
            (Path(command[-1]) / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': 'x.other'}))
        code, calls = self.install(on_verify=on_verify)
        self.assertUntouched(code, calls)

    def exclusive_rename_patch(self, before=None, fail=None):
        """Patch the rename that puts the new build in place (renamex_np on macOS, a check and os.rename elsewhere): `before(destination)`
        runs first (something appears there), and `fail` (an OSError) makes it fail."""
        if sys.platform == 'darwin':
            real = ctypes.CDLL(None, use_errno=True).renamex_np
            real.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]

            def renamex_np(source, destination, flags):
                if Path(os.fsdecode(destination)) == self.target and Path(os.fsdecode(source)).name == 'Crescent Browser.app' \
                        and (Path(os.fsdecode(source)) / 'Contents/Resources/marker').read_text() == 'candidate':
                    if before:
                        before(Path(os.fsdecode(destination)))
                    if fail:
                        ctypes.set_errno(fail.errno or errno.EIO)
                        return -1
                return real(source, destination, flags)

            return mock.patch.object(ctypes, 'CDLL', lambda *a, **k: types.SimpleNamespace(renamex_np=renamex_np))
        rename = os.rename

        def failing(source, destination):
            if Path(destination) == self.target and (Path(source) / 'Contents/Resources/marker').read_text() == 'candidate':
                if before:
                    before(Path(destination))
                if fail:
                    raise fail
            return rename(source, destination)

        return mock.patch.object(os, 'rename', failing)

    def test_a_failed_swap_puts_the_installed_app_back(self):
        with self.exclusive_rename_patch(fail=OSError(errno.ENOSPC, 'no room')), self.assertRaises(OSError):
            self.install()
        self.assertEqual(self.installed(), 'installed')
        self.assertEqual([q.name for q in self.folder.iterdir()], ['Crescent Browser.app'])  # no staging folder is left

    @unittest.skipUnless(sys.platform == 'darwin', 'only renamex_np with RENAME_EXCL can refuse a folder that appears after the '
                         'check; the existence check that stands in for it elsewhere cannot')
    def test_an_empty_folder_that_appears_at_the_install_path_is_not_replaced(self):
        # Created after both checks, just before the new build is put in place: a plain rename would have replaced it.
        def appears(destination):
            destination.mkdir()

        with self.exclusive_rename_patch(before=appears):
            code, calls = self.install('--retire')
        self.assertNotIn(code, (0, None))
        self.assertIn('Something appeared at', str(code))
        self.assertIn('nothing was deleted', str(code))
        self.assertTrue(self.target.is_dir() and list(self.target.iterdir()) == [])  # theirs, untouched and still empty
        (staging,) = [q for q in self.folder.iterdir() if q.name.startswith('.installing-')]
        self.assertEqual((staging / 'replaced.app/Contents/Resources/marker').read_text(), 'installed')  # the old QA app, kept
        self.assertEqual((staging / 'Crescent Browser.app/Contents/Resources/marker').read_text(), 'candidate')
        self.assertEqual([c for c in calls if c[0].endswith('/lsregister') and c[1] != '-dump'], [])  # LS untouched
        self.assertFalse((self.home / '.Trash').exists())

    @staticmethod
    def remove(path):
        """Whatever is at `path`: a file, a link or a folder."""
        if path.is_symlink() or path.is_file():
            path.unlink()
        elif path.exists():
            shutil.rmtree(path)

    def occupy(self, make):
        """Replace the installed QA app by whatever `make(path)` puts at its place."""
        shutil.rmtree(self.target)
        make(self.target)

    def assertOccupantKept(self, code, calls, kept):
        self.assertNotIn(code, (0, None))
        self.assertIn('Nothing was changed', str(code))
        self.assertTrue(os.path.lexists(self.target), 'what was at the install path is gone')
        kept()
        self.assertEqual([p.name for p in self.folder.iterdir()], ['Crescent Browser.app'])  # no staged copy is left
        self.assertEqual([c for c in calls if c[0].endswith('/lsregister') and c[1] != '-dump'], [])
        self.assertFalse([c for c in calls if c[0] == 'cp'], 'the new build was copied beside it first')

    def test_an_ordinary_file_at_the_install_path_is_not_deleted(self):
        self.occupy(lambda path: path.write_text('my notes, not an app'))
        code, calls = self.install()
        self.assertOccupantKept(code, calls, lambda: self.assertEqual(self.target.read_text(), 'my notes, not an app'))
        self.assertIn('a file, not an app folder', str(code))

    def test_a_folder_that_is_not_a_qa_app_is_not_deleted(self):
        def other_apps(path):
            (path / 'Contents').mkdir(parents=True)
            (path / 'Contents/precious.txt').write_text('keep')
        cases = {
            'a folder without an Info.plist': (other_apps, 'without Contents/Info.plist'),
            'a folder with an unreadable Info.plist': (lambda p: (other_apps(p), (p / 'Contents/Info.plist').write_text('x')),
                                                      'cannot be read'),
            'a release app': (lambda p: self.app(p, 'release', 'com.crescentbrowser.macos'), "bundle ID 'com.crescentbrowser.macos'"),
            'another app': (lambda p: self.app(p, 'other', 'x.other'), "bundle ID 'x.other'"),
            'a lookalike bundle ID': (lambda p: self.app(p, 'lookalike', QA + '2'), f"bundle ID '{QA}2'"),
            'a development app': (lambda p: self.app(p, 'dev', 'com.crescentbrowser.macos.dev'), 'macos.dev'),
        }
        for label, (make, fragment) in cases.items():
            with self.subTest(label):
                shutil.rmtree(self.target, ignore_errors=True)
                make(self.target)
                before = sorted(str(p.relative_to(self.target)) for p in self.target.rglob('*'))
                code, calls = self.install()
                self.assertOccupantKept(code, calls, lambda: self.assertEqual(
                    sorted(str(p.relative_to(self.target)) for p in self.target.rglob('*')), before))
                self.assertIn(fragment, str(code))

    def test_a_qa_looking_plist_is_not_enough(self):
        # (a plist alone, or a Contents folder that is a link, or links inside the bundle's top levels, or an executable
        # that is not a real file)
        real = self.app(self.root / 'real/Crescent Browser.app', 'real')

        def without_executable(path):
            self.app(path, 'x', executable=False)

        def contents_link(path):
            path.mkdir()
            (path / 'Contents').symlink_to(real / 'Contents')

        def macos_link(path):
            self.app(path, 'x', executable=False)
            (path / 'Contents/MacOS').symlink_to(real / 'Contents/MacOS')

        def executable_link(path):
            self.app(path, 'x', executable=False)
            (path / 'Contents/MacOS').mkdir()
            (path / 'Contents/MacOS/Crescent Browser').symlink_to(real / 'Contents/MacOS/Crescent Browser')

        def executable_missing_name(path):
            self.app(path, 'x')
            (path / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': QA}))

        def executable_traversal(path):
            self.app(path, 'x')
            (path / 'Contents/Info.plist').write_bytes(plistlib.dumps(
                {'CFBundleIdentifier': QA, 'CFBundleExecutable': '../Resources/marker'}))

        def top_level_link(path):
            self.app(path, 'x')
            (path / 'elsewhere').symlink_to(self.root)

        def contents_level_link(path):
            self.app(path, 'x')
            (path / 'Contents/Frameworks').symlink_to(self.root)

        def plist_link(path):
            self.app(path, 'x')
            (path / 'Contents/Info.plist').unlink()
            (path / 'Contents/Info.plist').symlink_to(real / 'Contents/Info.plist')

        cases = {'no executable behind the plist': without_executable, 'Contents is a link': contents_link,
                 'MacOS is a link': macos_link, 'the executable is a link': executable_link,
                 'the plist names no executable': executable_missing_name,
                 'the plist names a path': executable_traversal, 'a link at the top of the bundle': top_level_link,
                 'a link in Contents': contents_level_link, 'Info.plist is a link': plist_link}
        for label, make in cases.items():
            with self.subTest(label):
                self.remove(self.target)
                make(self.target)
                before = sorted(str(q.relative_to(self.target)) for q in self.target.rglob('*'))
                code, calls = self.install()
                self.assertOccupantKept(code, calls, lambda: self.assertEqual(
                    sorted(str(q.relative_to(self.target)) for q in self.target.rglob('*')), before))
        self.assertEqual((real / 'Contents/Resources/marker').read_text(), 'real')  # the linked-to bundle is untouched

    def test_what_is_at_the_install_path_is_checked_again_after_the_copy_and_put_back_if_it_changed(self):
        # The occupant was a QA app when the first check ran and was swapped for something else during the copy and its
        # verification (the fake `codesign --verify` is where the time passes).
        other_home = self.home / 'Applications/Crescent QA old'
        self.app(other_home / 'Crescent Browser.app', 'older')
        dump = f'path: {other_home}/Crescent Browser.app (0x1)\nidentifier: {QA}\n'

        def swapped_for_a_file(command):
            self.remove(self.target)
            self.target.write_text('a file the owner put here meanwhile')

        def swapped_for_the_release_app(command):
            self.remove(self.target)
            self.app(self.target, 'the owner\'s real browser', 'com.crescentbrowser.macos')

        def swapped_for_a_link(command):
            self.remove(self.target)
            self.target.symlink_to(self.root)

        def swapped_for_a_plist_only_folder(command):
            self.remove(self.target)
            self.app(self.target, 'plist only', executable=False)

        for label, swap, kept in (
                ('a file', swapped_for_a_file, lambda: self.assertEqual(self.target.read_text(), 'a file the owner put here meanwhile')),
                ('the release app', swapped_for_the_release_app,
                 lambda: self.assertEqual((self.target / 'Contents/Resources/marker').read_text(), 'the owner\'s real browser')),
                ('a link', swapped_for_a_link, lambda: self.assertEqual(os.readlink(self.target), str(self.root))),
                ('a plist-only folder', swapped_for_a_plist_only_folder,
                 lambda: self.assertEqual((self.target / 'Contents/Resources/marker').read_text(), 'plist only'))):
            with self.subTest(label):
                self.remove(self.target)
                self.app(self.target, 'installed')
                code, calls = self.install('--retire', dump=dump, on_verify=swap)
                self.assertNotIn(code, (0, None))
                self.assertIn('changed during the copy', str(code))
                self.assertIn('put back untouched', str(code))
                kept()  # what was swapped in is exactly where it was, and intact
                self.assertEqual([q.name for q in self.folder.iterdir()], ['Crescent Browser.app'])  # no staged copy is left
                self.assertEqual([c for c in calls if c[0].endswith('/lsregister') and c[1] != '-dump'], [])  # LS untouched
                self.assertTrue((other_home / 'Crescent Browser.app').is_dir())  # --retire did not move the older folder
                self.assertFalse((self.home / '.Trash').exists())

    def test_an_occupant_swapped_for_another_real_qa_app_is_replaced_as_usual(self):
        def swapped(command):
            shutil.rmtree(self.target)
            self.app(self.target, 'another QA build', QA + '.20261201-b')

        code, _ = self.install(on_verify=swapped)
        self.assertEqual((code, self.installed()), (0, 'candidate'))

    def test_the_moved_aside_occupant_is_what_is_deleted_and_nothing_else(self):
        keep = self.home / 'Applications/Crescent QA/notes.txt'
        keep.write_text('beside the app, not in it')
        code, _ = self.install()
        self.assertEqual((code, self.installed()), (0, 'candidate'))
        self.assertEqual(keep.read_text(), 'beside the app, not in it')

    def test_a_symbolic_link_at_the_install_path_is_left_alone(self):
        elsewhere = self.app(self.root / 'elsewhere/Crescent Browser.app', 'elsewhere')
        self.occupy(lambda path: path.symlink_to(elsewhere))
        code, calls = self.install()
        self.assertOccupantKept(code, calls, lambda: self.assertTrue(self.target.is_symlink()))
        self.assertEqual((elsewhere / 'Contents/Resources/marker').read_text(), 'elsewhere')
        self.target.unlink()
        self.target.symlink_to(self.root / 'nowhere')  # a link to nothing is not nothing
        code, calls = self.install()
        self.assertOccupantKept(code, calls, lambda: self.assertTrue(os.path.islink(self.target)))

    def test_an_older_qa_build_of_any_run_is_replaced(self):
        for identifier in (QA, QA + '.20261101-a'):
            with self.subTest(identifier=identifier):
                shutil.rmtree(self.target, ignore_errors=True)
                self.app(self.target, 'installed', identifier)
                code, _ = self.install()
                self.assertEqual((code, self.installed()), (0, 'candidate'))

    def test_a_first_install(self):
        shutil.rmtree(self.folder)
        code, _ = self.install()
        self.assertEqual((code, self.installed()), (0, 'candidate'))
        self.assertEqual([p.name for p in self.folder.iterdir()], ['Crescent Browser.app'])


@unittest.skipUnless(fixtures.is_macos() and fixtures.has_tools('codesign', 'clang'),
                     'needs macOS with codesign and clang (ad hoc signing a throwaway app)')
class RealCodesign(Installer):
    real_codesign = True

    def setUp(self):
        super().setUp()
        fixtures.write(self.candidate / 'Contents/MacOS/Crescent Browser', fixtures.code('exe'))
        (self.candidate / 'Contents/MacOS/Crescent Browser').chmod(0o755)
        REAL_RUN(['codesign', '--force', '--sign', '-', '--timestamp=none', str(self.candidate)], check=True,
                 capture_output=True)

    def test_the_team_requirement_is_valid_and_an_ad_hoc_app_does_not_meet_it(self):
        met = REAL_RUN(['codesign', '--verify', '--deep', '--strict', PINNED, str(self.candidate)], capture_output=True,
                       text=True)
        self.assertEqual(met.returncode, 3, met.stderr)  # 3: the requirement is not satisfied (1 or 2: it could not run)

    def test_an_ad_hoc_build_installs_only_with_the_flag(self):
        code, calls = self.install()
        self.assertUntouched(code, calls)
        code, _ = self.install('--allow-adhoc')
        self.assertEqual((code, self.installed()), (0, 'candidate'))

    def test_a_build_changed_after_signing_leaves_the_installed_app(self):
        (self.candidate / 'Contents/Resources/marker').write_text('changed after signing')
        code, calls = self.install('--allow-adhoc')
        self.assertUntouched(code, calls)
        self.assertIn('did not verify', str(code))


del Installer  # the shared harness holds no tests of its own

if __name__ == '__main__':
    unittest.main()
