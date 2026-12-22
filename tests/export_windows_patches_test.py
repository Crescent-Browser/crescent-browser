"""tools/export-windows-patches.py on a small repository: what it writes, and what it refuses to lose or pick up."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest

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


if __name__ == '__main__':
    unittest.main()
