"""tools/export-windows-patches.py on a small repository: what it writes, and what it refuses to lose or pick up; and that
tools/export-chromium-patches.py leaves the Windows patches alone."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('export_windows_patches', ROOT / 'tools/export-windows-patches.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
ICON = tool.THEME + 'chromium/win/chromium.ico'


class ExportTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.source, self.patches = Path(temporary.name).resolve() / 'src', Path(temporary.name).resolve() / 'patches'
        self.source.mkdir()
        self.patches.mkdir()
        self.git('init', '-q')
        for name, value in (('user.name', 'test'), ('user.email', 'test@example.com'), ('core.autocrlf', 'false'), ('diff.noprefix', 'true')):
            self.git('config', name, value)
        self.write('a.txt', b'one\ntwo\nthree\n')
        self.write('b.txt', b'b\n')
        self.write(ICON, b'\0old')
        self.git('add', '-A')
        self.git('commit', '-qm', 'base')
        # The stack below the Windows patches: one line of a.txt.
        (self.patches / '0004-other.patch').write_bytes(
            b'diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -1,3 +1,3 @@\n-one\n+ONE\n two\n three\n')
        self.write('a.txt', b'ONE\ntwo\nthree\n')

    def git(self, *command):
        return subprocess.run(['git', *command], cwd=self.source, check=True, capture_output=True).stdout

    def write(self, name, data):
        path = self.source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def windows_edit(self):
        self.write('a.txt', b'ONE\ntwo\nTHREE\n')
        self.write('new_win.cc', b'// new\n')
        self.write(ICON, b'\0new')
        return tool.export(self.source, self.patches, add=['a.txt', 'new_win.cc', ICON])

    def test_writes_only_what_is_beyond_the_other_patches(self):
        self.assertEqual(self.windows_edit(), [tool.CODE, tool.ICONS])
        code = (self.patches / tool.CODE).read_text(encoding='utf-8')
        self.assertIn('+THREE', code)
        self.assertNotIn('+ONE', code)
        self.assertIn('+++ b/new_win.cc', code)
        self.assertIn('GIT binary patch', (self.patches / tool.ICONS).read_text(encoding='utf-8'))
        self.assertEqual(self.git('diff', '--cached', '--name-only'), b'')
        self.assertEqual(tool.export(self.source, self.patches), [])
        # The whole stack, from a clean tree, gives the checkout back.
        self.git('stash', '-qu')
        for patch in sorted(self.patches.glob('*.patch')):
            self.git('apply', str(patch))
        self.assertEqual((self.source / 'a.txt').read_bytes(), b'ONE\ntwo\nTHREE\n')
        self.assertEqual((self.source / ICON).read_bytes(), b'\0new')

    def test_an_unnamed_edit_is_refused(self):
        self.windows_edit()
        before = (self.patches / tool.CODE).read_bytes()
        self.write('b.txt', b'someone else\n')
        with self.assertRaisesRegex(ValueError, 'b.txt'):
            tool.export(self.source, self.patches)
        self.assertEqual((self.patches / tool.CODE).read_bytes(), before)

    def test_a_checkout_without_the_windows_patches_erases_nothing(self):
        self.windows_edit()
        before = (self.patches / tool.CODE).read_bytes()
        self.write('a.txt', b'ONE\ntwo\nthree\n')
        with self.assertRaisesRegex(ValueError, 'a.txt'):
            tool.export(self.source, self.patches)
        self.assertEqual((self.patches / tool.CODE).read_bytes(), before)
        self.assertEqual(tool.export(self.source, self.patches, drop=['a.txt']), [tool.CODE])
        self.assertNotIn('a.txt', (self.patches / tool.CODE).read_text(encoding='utf-8'))

    def test_staged_changes_are_refused(self):
        self.git('add', 'a.txt')
        with self.assertRaisesRegex(ValueError, 'staged'):
            tool.export(self.source, self.patches)

    def test_a_name_the_patch_tools_cannot_read_is_refused(self):
        self.write('caf\u00e9.cc', b'x\n')
        with self.assertRaisesRegex(ValueError, 'quoted path'):
            tool.export(self.source, self.patches, add=['caf\u00e9.cc'])
        self.assertFalse((self.patches / tool.CODE).exists())


class ChromiumExportTest(unittest.TestCase):
    """tools/export-chromium-patches.py with the Windows patches on the stack."""
    FIXED, MAIN = 'chrome/browser/fixed.cc', 'chrome/browser/both.cc'
    STRINGS = 'chrome/app/chromium_strings.grd'

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.source, self.patches = self.root / '.cache/chromium/src', self.root / 'chromium/patches'
        self.source.mkdir(parents=True)
        self.patches.mkdir(parents=True)
        (self.root / 'tools').mkdir()
        for name in ('export-chromium-patches.py', 'generate_product_strings.py', 'patch_stream.py'):
            shutil.copy(ROOT / 'tools' / name, self.root / 'tools' / name)
        self.git('init', '-q')
        for name, value in (('user.name', 'test'), ('user.email', 'test@example.com'), ('core.autocrlf', 'false')):
            self.git('config', name, value)
        self.lines = [b'line %d\n' % number for number in range(30)]
        for path in (self.FIXED, self.MAIN, 'content/engine.cc', 'win_only.cc', 'chrome/app/other.txt'):
            self.write(path, b''.join(self.lines))
        self.write(self.STRINGS, b'<message>Chromium</message>\n' + b''.join(self.lines[1:]))
        self.write(ICON, b'\0old')
        self.git('add', '-A')
        self.git('commit', '-qm', 'base')
        # The two fixed patches, then one edit of each area, then the Windows layer over some of the same files.
        self.edit(self.FIXED, 0, b'fixed\n')
        (self.patches / '0001-native-vertical-tabs-and-pin-shortcut.patch').write_bytes(self.git('diff'))
        self.edit('chrome/app/other.txt', 0, b'other\n')
        (self.patches / '0002-macos-crescent-brand-and-data-directory.patch').write_bytes(self.git('diff', '--', 'chrome/app/other.txt'))
        self.edit(self.FIXED, 10, b'crescent\n')
        self.edit(self.MAIN, 10, b'crescent\n')
        self.edit('content/engine.cc', 10, b'crescent\n')
        self.write('chrome/browser/new.cc', b'// new\n')
        self.export()
        self.areas = self.stack()
        self.edit(self.FIXED, 20, b'windows\n')
        self.edit(self.MAIN, 20, b'windows\n')
        self.edit('win_only.cc', 20, b'windows\n')
        self.write('new_win.cc', b'// windows\n')
        self.write(ICON, b'\0new')
        tool.export(self.source, self.patches, add=[self.FIXED, self.MAIN, 'win_only.cc', 'new_win.cc', ICON])

    git, write = ExportTest.git, ExportTest.write

    def edit(self, path, line, text):
        lines = (self.source / path).read_bytes().splitlines(keepends=True)
        lines[line] = text
        self.write(path, b''.join(lines))

    def stack(self):
        return {patch.name: patch.read_bytes() for patch in self.patches.glob('*.patch')}

    def export(self, *arguments, status=0):
        result = subprocess.run([sys.executable, '-B', 'tools/export-chromium-patches.py', *arguments], cwd=self.root,
                                capture_output=True, encoding='utf-8')
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def test_the_windows_patches_stay_and_their_edits_go_into_no_other_patch(self):
        before = self.stack()
        self.assertEqual(set(before) - set(self.areas), {tool.CODE, tool.ICONS})
        self.assertIn('Would update: nothing', self.export('--check'))
        self.export()
        self.assertEqual(self.stack(), before)
        self.assertEqual({name: text for name, text in before.items() if name in self.areas}, self.areas)
        self.assertEqual(self.git('diff', '--cached', '--name-only'), b'')

    def test_a_new_edit_goes_to_its_area_and_the_whole_stack_still_gives_the_checkout(self):
        before = self.stack()
        self.edit(self.MAIN, 2, b'more\n')
        self.edit('win_only.cc', 2, b'more\n')
        self.export()
        after = self.stack()
        self.assertEqual({name for name in after if after[name] != before.get(name)}, {'0004-pinned-stash-lifecycle.patch'})
        self.assertEqual(after['0004-pinned-stash-lifecycle.patch'].count(b'+more'), 2)
        names = (self.FIXED, self.MAIN, 'content/engine.cc', 'win_only.cc', 'new_win.cc', 'chrome/browser/new.cc', ICON)
        checkout = {name: (self.source / name).read_bytes() for name in names}
        self.git('stash', '-qu')
        for patch in sorted(self.patches.glob('*.patch')):
            self.git('apply', str(patch))
        self.assertEqual({name: (self.source / name).read_bytes() for name in names}, checkout)

    def test_a_checkout_the_windows_patches_do_not_come_off_changes_nothing(self):
        before = self.stack()
        self.edit(self.MAIN, 2, b'more\n')
        self.edit(self.MAIN, 20, b'line 20\n')
        self.assertIn('0090-windows.patch does not come off the checkout', self.export(status=1))
        self.assertEqual(self.stack(), before)
        self.export('--fold-windows', '--check')
        self.assertEqual(self.stack(), before)
        self.export('--fold-windows')  # asked for by name: their edits move to the area patches, and none is lost
        after = self.stack()
        self.assertEqual(set(before) - set(after), {tool.CODE, tool.ICONS})
        self.assertIn(b'+windows', after['0004-pinned-stash-lifecycle.patch'])
        self.assertIn(b'win_only.cc', after['0004-pinned-stash-lifecycle.patch'])
        self.assertIn(b'chromium.ico', after['0005-crescent-prism-brand-assets.patch'])

    def test_a_stack_that_does_not_come_off_the_files_is_not_written(self):
        # git's index takes the CRLF for LF, so the Windows patches come off there but not off the file itself.
        before = self.stack()
        (self.source / '.git/info/attributes').write_bytes(b'*.cc text eol=lf\n')
        self.edit(self.MAIN, 2, b'more\n')
        self.write(self.MAIN, (self.source / self.MAIN).read_bytes().replace(b'\n', b'\r\n'))
        for arguments in (('--check',), ()):
            self.assertIn('nothing was written', self.export(*arguments, status=1))
            self.assertEqual(self.stack(), before)

    def test_staged_changes_are_refused(self):
        before = self.stack()
        self.git('add', 'content/engine.cc')
        self.edit('content/engine.cc', 2, b'more\n')
        self.assertIn('unstage', self.export(status=1))
        self.assertEqual(self.stack(), before)

    def test_the_git_folder_is_left_alone(self):
        self.git('config', 'core.splitIndex', 'true')
        self.git('config', 'splitIndex.maxPercentChange', '0')
        self.git('update-index', '--split-index')
        os.utime(self.source / 'win_only.cc', (1, 1))  # a new time, the same text: git diff would note it in the index
        os.utime(self.source / 'chrome/app/other.txt', (1, 1))

        def folder():
            return {path: path.read_bytes() for path in (self.source / '.git').rglob('*') if path.is_file()}
        before = folder()
        self.assertIn('Would update: nothing', self.export('--check'))
        self.assertEqual(folder(), before)

    def test_a_patch_with_other_line_ends_is_written_again(self):
        before = self.stack()
        patch = self.patches / '0009-engine-media-and-network.patch'
        patch.write_bytes(patch.read_bytes().replace(b'\n', b'\r\n'))
        self.export()
        self.assertEqual(self.stack(), before)

    def test_objects_the_environment_names_are_found(self):
        away = self.root / 'objects'
        shutil.copytree(self.source / '.git/objects', away)
        for path in sorted((self.source / '.git/objects').rglob('*'), reverse=True):
            path.chmod(0o700)  # git writes objects read-only, which Windows does not delete
            path.rmdir() if path.is_dir() else path.unlink()
        with unittest.mock.patch.dict(os.environ, GIT_ALTERNATE_OBJECT_DIRECTORIES=str(away)):
            self.assertIn('Would update: nothing', self.export('--check'))

    @unittest.skipIf(os.name == 'nt', 'Windows has no executable bit')
    def test_an_executable_bit_on_a_file_the_fixed_patches_have_is_kept(self):
        (self.source / self.FIXED).chmod(0o755)
        self.export()
        self.assertIn(b'new mode 100755', self.stack()['0004-pinned-stash-lifecycle.patch'])

    @unittest.skipIf(os.name == 'nt', 'Windows has no executable bit')
    def test_an_executable_bit_on_a_product_string_file_is_kept(self):
        self.edit(self.STRINGS, 0, b'<message>Crescent</message>\n')
        self.edit(self.STRINGS, 10, b'crescent\n')
        (self.source / self.STRINGS).chmod(0o755)
        self.export()
        after = self.stack()
        self.assertNotIn(b'new mode', after['0003-crescent-product-strings.patch'])
        self.assertIn(b'new mode 100755', after['0004-pinned-stash-lifecycle.patch'])

    def test_patches_that_do_not_give_the_checkout_again_are_not_written(self):
        # A tool that loses an edit: the comparison with the checkout finds it.
        exporter = self.root / 'tools/export-chromium-patches.py'
        text = exporter.read_text(encoding='utf-8')
        lost = text.replace("return git('show', f'{tree}:{path}', env=scratch_env)", "return git('show', f'{tree}:{path}', env=scratch_env).replace('more', 'less')")
        self.assertNotEqual(lost, text)
        exporter.write_text(lost, encoding='utf-8')
        before = self.stack()
        self.edit(self.FIXED, 2, b'more\n')
        self.assertIn('do not give the checkout again', self.export(status=1))
        self.assertEqual(self.stack(), before)


if __name__ == '__main__':
    unittest.main()
