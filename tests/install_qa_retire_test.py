"""What `tools/install-qa-app.py --retire` may move to the Trash (only whole QA bundles, each by itself, never a folder or what is
beside them) and what it may unregister from Launch Services (stale QA and development copies, never the production browser).

Nothing real is touched: HOME is a temporary folder (checked before the script runs), the script runs from a copy in it,
and subprocess.run is a fake that imitates `cp` inside that folder and starts no process."""
import io
import os
import plistlib
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
QA = 'com.crescentbrowser.macos.qa'
TEAM = 'RKS6P2346W'


class Retire(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-qa-retire-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.home, self.tree = self.root / 'home', self.root / 'tree'
        self.apps = self.home / 'Applications'
        shutil.copytree(ROOT / 'tools/release', self.tree / 'tools/release', ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copy(ROOT / 'tools/install-qa-app.py', self.tree / 'tools/install-qa-app.py')
        (self.tree / 'build').mkdir()
        self.candidate = self.app(self.root / 'candidate/Crescent Browser.app', QA)

    def app(self, path, bundle_id, executable=True):
        (path / 'Contents').mkdir(parents=True)
        if bundle_id:
            (path / 'Contents/Info.plist').write_bytes(plistlib.dumps(
                {'CFBundleIdentifier': bundle_id, 'CFBundleExecutable': 'Crescent Browser'}))
        if executable:
            (path / 'Contents/MacOS').mkdir()
            (path / 'Contents/MacOS/Crescent Browser').write_bytes(b'#!/bin/sh\n')
            (path / 'Contents/MacOS/Crescent Browser').chmod(0o755)
        return path

    def install(self, *extra, dump='', during=None, ps=''):
        self.lsregister, self.commands = [], []

        def fake(command, *args, **kwargs):
            command = [str(part) for part in command]
            self.commands.append(command[0])
            out = err = ''
            if command[:2] == ['codesign', '-dv']:
                err = f'Authority=Developer ID Application: Test ({TEAM})\nTeamIdentifier={TEAM}\n'
            elif command[:3] == ['codesign', '-d', '-r-']:
                out = (f'designated => identifier "{QA}" and anchor apple generic and certificate leaf[subject.OU] = '
                       f'{TEAM}\n')
            elif command[0] == 'cp':
                shutil.copytree(command[-2], command[-1], symlinks=True)
            elif command[0].endswith('/lsregister'):
                self.lsregister.append(command[1:])
                out = dump if command[1] == '-dump' else ''
                if command[1] == '-dump' and during:
                    during()  # what happens on disk after the install and before the older copies are looked at
            elif command[0] == 'ps':
                out = ps
            elif command[:2] != ['codesign', '--verify']:
                raise AssertionError(f'unexpected command {command}')
            return subprocess.CompletedProcess(command, 0, out, err)

        patches = [mock.patch.dict(os.environ, {'HOME': str(self.home), 'USERPROFILE': str(self.home)}),
                   mock.patch.object(subprocess, 'run', fake),
                   mock.patch.object(subprocess, 'Popen', side_effect=AssertionError('no process may start')),
                   mock.patch.object(sys, 'argv', ['install-qa-app.py', str(self.candidate), *extra]),
                   mock.patch.object(sys, 'path', list(sys.path)), mock.patch.object(sys, 'dont_write_bytecode', True),
                   mock.patch('sys.stdout', new_callable=io.StringIO)]
        for patcher in patches:
            patcher.start()
        try:
            self.assertEqual(Path.home(), self.home)
            runpy.run_path(str(self.tree / 'tools/install-qa-app.py'), run_name='__main__')
        finally:
            for patcher in reversed(patches):
                patcher.stop()

    def retired(self):
        """The bundles in the Trash, as `<folder>/<bundle>`."""
        return sorted(f'{folder.name}/{path.name}' for trash in (self.home / '.Trash').glob('Crescent QA retired *')
                      for folder in trash.iterdir() for path in folder.iterdir())

    def folders(self):
        return sorted(path.name for path in self.apps.iterdir())

    def test_nothing_that_is_not_a_whole_qa_bundle_is_ever_moved(self):
        (self.apps / 'Crescent Notes').mkdir(parents=True)
        (self.apps / 'Crescent Notes/plan.txt').write_text('the owner\'s own file')
        (self.apps / 'Crescent Empty').mkdir()
        for folder, bundle_id in (('Crescent Release', 'com.crescentbrowser.macos'),
                                  ('Crescent Development', 'com.crescentbrowser.macos.dev'),
                                  ('Crescent Lookalike', QA + 'evil'), ('Crescent Other', 'org.example.crescent'),
                                  ('Crescent Prefix', 'x.' + QA), ('Crescent Unknown', None)):
            self.app(self.apps / folder / 'Crescent Browser.app', bundle_id)
        self.app(self.apps / 'Crescent Plist Only/Crescent Browser.app', QA, executable=False)  # a QA plist with nothing behind it
        (self.apps / 'Crescent Broken/Crescent Browser.app/Contents').mkdir(parents=True)
        (self.apps / 'Crescent Broken/Crescent Browser.app/Contents/Info.plist').write_text('not a plist')
        before = self.folders()
        self.install('--retire')
        self.assertEqual(self.folders(), sorted(before + ['Crescent QA']))
        self.assertEqual(self.retired(), [])
        self.assertFalse((self.home / '.Trash').exists())

    def test_only_the_qa_bundle_moves_and_the_folder_and_what_is_beside_it_stay(self):
        folder = self.apps / 'Crescent QA old'
        self.app(folder / 'Crescent Browser.app', QA)
        self.app(folder / 'Crescent Release.app', 'com.crescentbrowser.macos')  # the owner's real browser
        self.app(folder / 'Another Tool.app', QA)                                  # a QA id, but not a Crescent bundle's name
        (folder / 'notes.txt').write_text('the owner\'s note, beside an old QA app')
        (folder / 'receipt.json').write_text('{}')
        self.install('--retire')
        self.assertEqual(self.retired(), ['Crescent QA old/Crescent Browser.app'])
        self.assertEqual(sorted(path.name for path in folder.iterdir()),
                         ['Another Tool.app', 'Crescent Release.app', 'notes.txt', 'receipt.json'])
        self.assertEqual((folder / 'notes.txt').read_text(), 'the owner\'s note, beside an old QA app')
        self.assertEqual(self.folders(), ['Crescent QA', 'Crescent QA old'])  # no folder was moved or removed

    def test_qa_bundles_move_each_by_itself_in_every_folder(self):
        self.app(self.apps / 'Crescent QA old/Crescent Browser.app', QA)
        self.app(self.apps / 'Crescent QA run/Crescent Browser.app', QA + '.next20')
        self.app(self.apps / 'Crescent QA two/Crescent Browser.app', QA)
        self.app(self.apps / 'Crescent QA two/Crescent Browser 2.app', QA + '.next20.again')
        (self.apps / 'Crescent QA old/receipt.json').write_text('{}')
        self.install('--retire')
        self.assertEqual(self.retired(), ['Crescent QA old/Crescent Browser.app', 'Crescent QA run/Crescent Browser.app',
                                          'Crescent QA two/Crescent Browser 2.app', 'Crescent QA two/Crescent Browser.app'])
        self.assertEqual(self.folders(), ['Crescent QA', 'Crescent QA old', 'Crescent QA run', 'Crescent QA two'])
        self.assertEqual((self.apps / 'Crescent QA old/receipt.json').read_text(), '{}')

    def test_a_linked_folder_or_bundle_is_left_alone(self):
        self.app(self.root / 'elsewhere/Crescent Browser.app', QA)
        self.apps.mkdir(parents=True)
        (self.apps / 'Crescent Link').symlink_to(self.root / 'elsewhere')
        (self.apps / 'Crescent Linked Bundle').mkdir()
        (self.apps / 'Crescent Linked Bundle/Crescent Browser.app').symlink_to(self.root / 'elsewhere/Crescent Browser.app')
        self.install('--retire')
        self.assertEqual(self.retired(), [])
        self.assertTrue((self.apps / 'Crescent Link').is_symlink())
        self.assertTrue((self.apps / 'Crescent Linked Bundle/Crescent Browser.app').is_symlink())
        self.assertTrue((self.root / 'elsewhere/Crescent Browser.app').is_dir())

    def test_nothing_is_moved_without_retire(self):
        self.app(self.apps / 'Crescent QA old/Crescent Browser.app', QA)
        self.install()
        self.assertEqual(self.folders(), ['Crescent QA', 'Crescent QA old'])
        self.assertEqual(self.retired(), [])

    DUMP = ('-' * 80 + '\n').join([
        f'path:   {{home}}/Applications/Crescent QA old/Crescent Browser.app (0x1)\nidentifier:   {QA} (0x2)\n',
        'path:   {home}/Applications/Crescent QA run/Crescent Browser.app (0x1)\nidentifier:   ' + QA + '.next20\n',
        'path:   {home}/Applications/Crescent Dev/Crescent Browser.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev\n',
        'path:   {home}/Applications/Crescent Old Prefix/Crescent Browser.app (0x1)\nidentifier:   org.crescent.browser.qa\n',
        'path:   /Applications/Crescent Browser.app (0x1)\nidentifier:   com.crescentbrowser.macos (0x2)\n',
        'path:   {home}/Applications/Crescent Old Release/Crescent Browser.app (0x1)\nidentifier:   org.crescent.browser\n',
        'path:   {home}/Applications/Crescent Unsaid/Crescent Browser.app (0x1)\nbundle id: com.crescentbrowser.macos.qa\n',
        'path:   {home}/Applications/Crescent Other/Crescent Browser.app (0x1)\nidentifier:   org.example.crescent\n',
        'path:   {home}/Applications/Crescent QA/Crescent QA.app (0x1)\nidentifier:   ' + QA + '\n',
    ])

    def test_only_stale_qa_and_development_registrations_are_unregistered_never_the_production_browser(self):
        dump = self.DUMP.replace('{home}', str(self.home))
        self.install(dump=dump)
        unregistered = sorted(Path(command[1]).parent.name for command in self.lsregister if command[0] == '-u')
        self.assertEqual(unregistered, ['Crescent Dev', 'Crescent Old Prefix', 'Crescent QA old', 'Crescent QA run'])
        refused = ('/Applications/Crescent Browser.app', 'Crescent Old Release', 'Crescent Unsaid', 'Crescent Other')
        for command in self.lsregister:
            if command[0] == '-u':
                self.assertFalse(any(name in command[1] for name in refused), command)
        self.assertEqual(self.lsregister[-1], ['-f', str(self.apps / 'Crescent QA/Crescent QA.app')])  # and the new copy only

    def refused(self, *extra):
        with self.assertRaises(SystemExit) as raised:
            self.install(*extra)
        return str(raised.exception)

    def test_a_qa_folder_that_is_a_link_to_another_folder_is_refused_and_nothing_is_moved(self):
        # `Crescent QA` -> `Crescent Other`: the new app would be installed into Other, and retiring "older copies" there
        # would have moved it to the Trash.
        other = self.apps / 'Crescent Other'
        self.app(other / 'Crescent Browser.app', QA)
        (self.apps / 'Crescent QA').symlink_to(other)
        for extra in (('--retire',), ()):
            with self.subTest(extra=extra):
                self.assertIn('is a symbolic link', self.refused(*extra))
                self.assertEqual(self.lsregister, [], 'Launch Services was touched')
                self.assertNotIn('cp', self.commands, 'the new build was copied before the link was looked at')
                self.assertFalse((self.home / '.Trash').exists())
                self.assertEqual(sorted(path.name for path in other.iterdir()), ['Crescent Browser.app'])  # no staging folder, no new app
                self.assertEqual(self.folders(), ['Crescent Other', 'Crescent QA'])
                self.assertEqual(plistlib.loads((other / 'Crescent Browser.app/Contents/Info.plist').read_bytes())['CFBundleIdentifier'], QA)

    def test_an_installed_app_that_is_a_link_is_refused_before_anything_is_copied(self):
        self.app(self.root / 'elsewhere/Crescent Browser.app', QA)
        (self.apps / 'Crescent QA').mkdir(parents=True)
        (self.apps / 'Crescent QA/Crescent QA.app').symlink_to(self.root / 'elsewhere/Crescent Browser.app')
        self.assertIn('is a symbolic link', self.refused('--retire'))
        self.assertEqual(self.lsregister, [])
        self.assertNotIn('cp', self.commands, 'the new build was copied before the link was looked at')
        self.assertEqual(sorted(path.name for path in (self.apps / 'Crescent QA').iterdir()), ['Crescent QA.app'])
        self.assertTrue((self.root / 'elsewhere/Crescent Browser.app/Contents/Info.plist').is_file())

    def test_a_retirement_candidate_that_is_the_new_app_under_another_name_is_not_retired(self):
        # The link appears after the checks (the folder is moved and a link left in its place): the older-copy scan then finds the
        # new app under the folder's new name, and must not take it for an older copy.
        def swap():
            moved = self.apps / 'Crescent Moved'
            (self.apps / 'Crescent QA').rename(moved)
            (self.apps / 'Crescent QA').symlink_to(moved)

        self.app(self.apps / 'Crescent QA old/Crescent Browser.app', QA)  # a real older copy, which does go
        self.install('--retire', during=swap)
        self.assertEqual(self.retired(), ['Crescent QA old/Crescent Browser.app'])
        self.assertTrue((self.apps / 'Crescent Moved/Crescent QA.app/Contents/Info.plist').is_file(), 'the new app was retired')


    def test_a_folder_that_differs_only_in_case_is_never_the_older_copy_of_the_new_app(self):
        # On a case-insensitive volume (the macOS default) `Crescent Qa` IS `Crescent QA`: the install goes into it, and the scan then
        # lists it under its own spelling. On a case-sensitive one it is another folder with a name that differs only in case, and is
        # left alone as well (nothing is retired on a doubt). Once with the volume's own answer to "is it the same folder?", once
        # with that answer taken away, so that the comparison of the names alone has to hold.
        for label, same_file in (('the volume says', os.path.samefile), ('the names alone', lambda *paths: False)):
            with self.subTest(label):
                shutil.rmtree(self.home, ignore_errors=True)
                self.app(self.apps / 'Crescent Qa/Crescent Browser.app', QA)
                with mock.patch.object(os.path, 'samefile', same_file):
                    self.install('--retire')
                # The only thing that may move is the old `Crescent Browser.app` copy in that folder, under either spelling: on a
                # case-insensitive volume it is the install folder's own old copy (migrated); on a case-sensitive one (Linux CI) it is an
                # older QA copy that --retire moves. The new app is never moved.
                retired = self.retired()
                self.assertLessEqual(len(retired), 1)
                self.assertTrue(all(path.casefold() == 'crescent qa/crescent browser.app' for path in retired), retired)
                installed = [path for path in self.apps.iterdir() if path.name.casefold() == 'crescent qa']
                self.assertTrue(installed and all((path / 'Crescent QA.app/Contents/Info.plist').is_file() for path in installed))

    def test_a_folder_the_volume_says_is_the_install_folder_is_never_retired(self):
        # Another spelling of the same folder that no comparison of names shows (a firmlink, a Unicode spelling): only the volume
        # knows. `os.path.samefile` stands in for it here: `Crescent Alias` is the install folder.
        self.app(self.apps / 'Crescent Alias/Crescent QA.app', QA)
        real = os.path.samefile

        def volume(first, second):
            names = {Path(os.fspath(first)).name, Path(os.fspath(second)).name}
            parents = {Path(os.fspath(first)).parent.name, Path(os.fspath(second)).parent.name}
            if names == {'Crescent QA.app'} and parents == {'Crescent Alias', 'Crescent QA'}:
                return True
            if {Path(os.fspath(first)).name, Path(os.fspath(second)).name} == {'Crescent Alias', 'Crescent QA'}:
                return True
            return real(first, second)

        with mock.patch.object(os.path, 'samefile', volume):
            self.install('--retire')
        self.assertEqual(self.retired(), [])
        self.assertTrue((self.apps / 'Crescent Alias/Crescent QA.app/Contents/Info.plist').is_file())

    def test_a_case_variant_of_the_install_path_in_the_dump_is_not_unregistered(self):
        dump = ('-' * 80 + '\n').join([
            f'path:   {self.apps}/CRESCENT QA/Crescent QA.app (0x1)\nidentifier:   {QA}\n',
            f'path:   {self.apps}/Crescent QA/Crescent QA.app (0x1)\nidentifier:   {QA}.old\n'])
        self.install(dump=dump)
        self.assertEqual([command for command in self.lsregister if command[0] == '-u'], [])

    def test_no_registration_at_the_production_browsers_path_is_unregistered_whatever_it_says_it_is(self):
        # A stale `.dev` entry at a path where the production browser is (or may be installed) is the production browser's path.
        self.app(self.apps / 'Crescent Browser.app', 'com.crescentbrowser.macos')
        dump = ('-' * 80 + '\n').join([
            f'path:   /Applications/Crescent Browser.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev\n',
            f'path:   /APPLICATIONS/Crescent Browser.app (0x1)\nidentifier:   {QA}\n',
            f'path:   {self.apps}/Crescent Browser.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev\n',
            f'path:   {self.apps}/Crescent Stale/Crescent Browser.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev\n'])
        self.install(dump=dump)
        unregistered = [command[1] for command in self.lsregister if command[0] == '-u']
        self.assertEqual(unregistered, [f'{self.apps}/Crescent Stale/Crescent Browser.app'])  # and only the stale copy

    # The QA app used to be installed as `Crescent QA/Crescent Browser.app`, the release's visible name.
    def trashed(self):
        return sorted(str(path.relative_to(self.home / '.Trash')) for path in (self.home / '.Trash').rglob('*.app'))

    def test_an_old_qa_copy_under_the_former_name_moves_to_the_trash_and_is_unregistered_after_the_new_one_is_installed(self):
        old = self.app(self.apps / 'Crescent QA/Crescent Browser.app', QA + '.next20')
        dump = f'path:   {old} (0x1)\nidentifier:   {QA}.next20\n'
        self.install(dump=dump)
        self.assertFalse(old.exists())
        self.assertTrue((self.apps / 'Crescent QA/Crescent QA.app/Contents/Info.plist').is_file())
        self.assertEqual(len(self.trashed()), 1)
        self.assertTrue(self.trashed()[0].endswith('Crescent QA/Crescent Browser.app'))
        self.assertIn(['-u', str(old)], self.lsregister)
        self.assertEqual(self.lsregister[-1], ['-f', str(self.apps / 'Crescent QA/Crescent QA.app')])
        self.assertEqual(self.retired(), ['Crescent QA/Crescent Browser.app'])  # same Trash layout as --retire

    def test_an_old_copy_that_is_not_a_qa_bundle_stays_where_it_is(self):
        for label, bundle_id in (('release', 'com.crescentbrowser.macos'), ('dev', 'com.crescentbrowser.macos.dev'),
                                 ('lookalike', QA + 'evil'), ('none', None)):
            with self.subTest(label):
                shutil.rmtree(self.home, ignore_errors=True)
                old = self.app(self.apps / 'Crescent QA/Crescent Browser.app', bundle_id)
                self.install()
                self.assertTrue(old.is_dir())
                self.assertFalse((self.home / '.Trash').exists())
                self.assertTrue((self.apps / 'Crescent QA/Crescent QA.app/Contents/Info.plist').is_file())
        shutil.rmtree(self.home, ignore_errors=True)
        elsewhere = self.app(self.root / 'elsewhere/Crescent Browser.app', QA)
        (self.apps / 'Crescent QA').mkdir(parents=True)
        (self.apps / 'Crescent QA/Crescent Browser.app').symlink_to(elsewhere)
        self.install()
        self.assertTrue((self.apps / 'Crescent QA/Crescent Browser.app').is_symlink())
        self.assertTrue(elsewhere.is_dir())

    def test_the_old_copy_stays_when_the_new_one_is_refused(self):
        old = self.app(self.apps / 'Crescent QA/Crescent Browser.app', QA)
        self.app(self.apps / 'Crescent QA/Crescent QA.app', 'com.crescentbrowser.macos')  # a release in the new app's place
        self.assertIn('not a Crescent QA app', self.refused())
        self.assertTrue(old.is_dir())
        self.assertFalse((self.home / '.Trash').exists())

    def test_a_helper_inside_another_copy_is_not_a_copy_and_is_never_unregistered(self):
        # A release copy elsewhere (a mounted DMG) has helper apps with their own bundle IDs, and their paths end in `.app` too.
        release = '/Volumes/Crescent/Crescent Browser.app'
        helper = release + '/Contents/Frameworks/Crescent Framework.framework/Helpers/Crescent Browser Helper.app'
        dump = ('-' * 80 + '\n').join([
            f'path:   {helper} (0x1)\nidentifier:   com.crescentbrowser.macos.helper\n',
            f'path:   {release}/Contents/Frameworks/Crescent Helper.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev.helper\n',
            f'path:   {self.apps}/Crescent Stale/Crescent Dev.app (0x1)\nidentifier:   com.crescentbrowser.macos.dev\n'])
        self.install(dump=dump)
        unregistered = [command[1] for command in self.lsregister if command[0] == '-u']
        self.assertEqual(unregistered, [f'{self.apps}/Crescent Stale/Crescent Dev.app'])

    def test_a_swap_of_the_old_copy_between_the_check_and_the_move_puts_it_back(self):
        old = self.app(self.apps / 'Crescent QA/Crescent Browser.app', QA)
        real = shutil.move

        def swapping(source, destination, *args, **kwargs):
            if Path(source) == old:  # the occupant becomes a release app just before it is moved
                shutil.rmtree(old)
                self.app(old, 'com.crescentbrowser.macos')
            return real(source, destination, *args, **kwargs)

        with mock.patch.object(shutil, 'move', swapping):
            self.install()
        self.assertEqual(plistlib.loads((old / 'Contents/Info.plist').read_bytes())['CFBundleIdentifier'],
                         'com.crescentbrowser.macos')
        self.assertEqual(self.trashed(), [])
        self.assertTrue((self.apps / 'Crescent QA/Crescent QA.app/Contents/Info.plist').is_file())
        self.assertEqual(self.lsregister[-1], ['-f', str(self.apps / 'Crescent QA/Crescent QA.app')])

    def test_a_failed_migration_is_reported_and_the_new_copy_is_still_registered_and_receipted(self):
        old = self.app(self.apps / 'Crescent QA/Crescent Browser.app', QA)
        real = shutil.move

        def failing(source, destination, *args, **kwargs):
            if Path(source) == old:
                raise PermissionError('the Trash is not writable')
            return real(source, destination, *args, **kwargs)

        with mock.patch.object(shutil, 'move', failing), mock.patch('sys.stderr', new_callable=io.StringIO) as err:
            self.install()
        self.assertIn('could not be moved to the Trash', err.getvalue())
        self.assertTrue(old.is_dir())
        self.assertEqual(self.lsregister[-1], ['-f', str(self.apps / 'Crescent QA/Crescent QA.app')])
        receipt = __import__('json').loads((self.tree / 'build/qa-install.json').read_text())
        self.assertIsNone(receipt['migratedOldCopy'])

    def test_migration_and_retire_work_together(self):
        self.app(self.apps / 'Crescent QA/Crescent Browser.app', QA)
        self.app(self.apps / 'Crescent QA old/Crescent Browser.app', QA)
        self.install('--retire')
        self.assertEqual(self.retired(), ['Crescent QA old/Crescent Browser.app', 'Crescent QA/Crescent Browser.app'])
        self.assertEqual(sorted(path.name for path in (self.apps / 'Crescent QA').iterdir()), ['Crescent QA.app'])
        self.assertEqual(self.lsregister[-1], ['-f', str(self.apps / 'Crescent QA/Crescent QA.app')])

    def test_only_test_copies_block_an_install_never_the_release(self):
        home = str(self.apps)
        release_ps = ('11 /Applications/Crescent Browser.app/Contents/MacOS/Crescent Browser\n'
                      f'12 {home}/Crescent Browser.app/Contents/MacOS/Crescent Browser\n'
                      '13 /Volumes/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser\n'
                      f'14 {home}/Crescent QA/Crescent Browser.app/Contents/Frameworks/Helper')
        self.install(ps=release_ps)  # none of these is a test copy: the install goes ahead
        for name in ('Crescent QA/Crescent QA.app', 'Crescent QA/Crescent Browser.app', 'Crescent QA 0612/Crescent QA 0612.app',
                     'Crescent Dev/Crescent Dev.app'):
            with self.subTest(name):
                with self.assertRaises(SystemExit) as raised:
                    self.install(ps=f'21 {home}/{name}/Contents/MacOS/Crescent Browser\n')
                self.assertIn('Quit running Crescent copies first', str(raised.exception))
                self.assertIn(name, str(raised.exception))


if __name__ == '__main__':
    unittest.main()
