"""Patch stack tests on a throwaway git repository; Chromium is not touched."""
import importlib.util, os, subprocess, tempfile, unittest
from pathlib import Path
from unittest import mock

spec = importlib.util.spec_from_file_location('patch_stream', Path(__file__).parents[1] / 'tools/patch_stream.py')
patch_stream = importlib.util.module_from_spec(spec); spec.loader.exec_module(patch_stream)

BASE = '\n'.join(f'line {i}' for i in range(1, 41)) + '\n'


def write(path, text):
    path.write_bytes(text.encode())  # LF on every system: Windows' text mode would write CRLF


def git(cwd, *args, check=True):
    return subprocess.run(['git', *args], cwd=cwd, capture_output=True, text=True, check=check).stdout


class Stack(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.src = self.root / 'src'
        self.src.mkdir()
        git(self.src, 'init', '-q')
        git(self.src, 'config', 'user.email', 'test@example.invalid')
        git(self.src, 'config', 'user.name', 'Test')
        git(self.src, 'config', 'core.autocrlf', 'false')  # Git for Windows' default would rewrite the fixture's line endings
        for name in ('a.txt', 'b.txt', 'c.txt'):
            write(self.src / name, BASE)
        git(self.src, 'add', '.')
        git(self.src, 'commit', '-q', '-m', 'base')
        self.patches = self.root / 'patches'
        self.patches.mkdir()

    def tearDown(self):
        self.temp.cleanup()

    def make(self, name, edits):
        """A patch file made by applying `edits` ({file: (line number, text)}) then resetting."""
        for file, (number, text) in edits.items():
            lines = (self.src / file).read_text().split('\n')
            lines[number - 1] = text
            write(self.src / file, '\n'.join(lines))
        write(self.patches / name, git(self.src, 'diff'))
        git(self.src, 'checkout', '-q', '--', '.')  # back to the base for the next patch

    def stack(self):
        return sorted(self.patches.glob('*.patch'))

    def apply_all(self, count=None):
        for patch in self.stack()[:count]:
            git(self.src, 'apply', str(patch))

    def test_a_clean_stack_is_pending_then_applied(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        self.make('0002.patch', {'b.txt': (5, 'two')})
        self.assertEqual(patch_stream.applied_prefix(self.src, self.stack()), 0)
        self.apply_all()
        self.assertEqual(patch_stream.applied_prefix(self.src, self.stack()), 2)

    def test_a_partly_applied_stack_counts_its_prefix_and_the_rest_applies(self):
        for index, file in enumerate(('a.txt', 'b.txt', 'c.txt'), 1):
            self.make(f'000{index}.patch', {file: (5, f'edit {index}')})
        self.apply_all(2)
        self.assertEqual(patch_stream.applied_prefix(self.src, self.stack()), 2)

    def test_a_stack_with_a_gap_is_refused(self):
        for index, file in enumerate(('a.txt', 'b.txt'), 1):
            self.make(f'000{index}.patch', {file: (5, f'edit {index}')})
        # The second applied without the first.
        git(self.src, 'apply', str(self.stack()[1]))
        self.assertIsNone(patch_stream.applied_prefix(self.src, self.stack()))

    def test_a_file_in_two_patches_is_caught_as_one_stream(self):
        self.make('0001.patch', {'a.txt': (5, 'first')})
        self.make('0002.patch', {'a.txt': (5, 'second')})  # the same lines of the same file: not a stack
        self.apply_all(1)
        # Each patch alone is fine on its own base, but together they don't stack.
        self.assertTrue(not patch_stream.check(self.src, self.stack()[1:])[0])
        git(self.src, 'checkout', '-q', '--', '.')
        self.assertTrue(not patch_stream.check(self.src, self.stack())[0])

    def test_a_stacked_patch_whose_context_reaches_the_earlier_one(self):
        self.make('0001.patch', {'a.txt': (10, 'early change')})
        # 0002 edits near 0001's line, so its context includes that line once 0001 is in.
        git(self.src, 'apply', '--index', str(self.stack()[0]))
        lines = (self.src / 'a.txt').read_text().split('\n')
        lines[11] = 'later change'
        write(self.src / 'a.txt', '\n'.join(lines))
        write(self.patches / '0002.patch', git(self.src, 'diff'))  # against 0001's result
        git(self.src, 'reset', '-q', '--hard')
        # On its own against the base, 0002 does not apply; as a stack it does.
        self.assertTrue(subprocess.run(['git', 'apply', '--check', str(self.stack()[1])], cwd=self.src,
                                       capture_output=True).returncode)
        self.assertEqual(patch_stream.applied_prefix(self.src, self.stack()), 0)
        self.assertEqual(patch_stream.apply(self.src, self.stack()), (True, ''))
        self.assertEqual(patch_stream.applied_prefix(self.src, self.stack()), 2)
        # And undoing takes the last first.
        self.assertTrue(patch_stream.check(self.src, self.stack(), reverse=True)[0])
        for patch in reversed(self.stack()):
            git(self.src, 'apply', '--reverse', str(patch))
        self.assertEqual((self.src / 'a.txt').read_text(), BASE)


    def test_unapply_undoes_a_stack_as_one_unit(self):
        self.make('0001.patch', {'a.txt': (10, 'early change')})
        git(self.src, 'apply', '--index', str(self.stack()[0]))
        lines = (self.src / 'a.txt').read_text().split('\n')
        lines[11] = 'later change'
        write(self.src / 'a.txt', '\n'.join(lines))
        write(self.patches / '0002.patch', git(self.src, 'diff'))
        git(self.src, 'reset', '-q', '--hard')
        self.make('0003.patch', {'b.txt': (3, 'third')})
        self.assertEqual(patch_stream.apply(self.src, self.stack()), (True, ''))
        self.assertNotEqual((self.src / 'a.txt').read_text(), BASE)
        self.assertEqual(patch_stream.unapply(self.src, self.stack()), (True, ''))
        for name in ('a.txt', 'b.txt', 'c.txt'):
            self.assertEqual((self.src / name).read_text(), BASE, name)
        self.assertEqual(git(self.src, 'status', '--porcelain'), '')

    def test_unapply_touches_nothing_unless_the_whole_stack_undoes(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        self.make('0002.patch', {'b.txt': (5, 'two')})
        self.apply_all(1)  # only the first is in the tree
        before = (self.src / 'a.txt').read_text()
        ok, message = patch_stream.unapply(self.src, self.stack())
        self.assertFalse(ok)
        self.assertIn('0002.patch', message)
        self.assertEqual((self.src / 'a.txt').read_text(), before)  # the first was not undone either

    def test_unapply_removes_files_the_stack_added(self):
        write(self.src / 'new.txt', 'added\n')
        git(self.src, 'add', '-N', 'new.txt')
        write(self.patches / '0001.patch', git(self.src, 'diff'))
        git(self.src, 'rm', '-q', '-f', '--cached', 'new.txt')
        (self.src / 'new.txt').unlink()
        self.assertEqual(patch_stream.apply(self.src, self.stack()), (True, ''))
        self.assertTrue((self.src / 'new.txt').is_file())
        self.assertEqual(patch_stream.unapply(self.src, self.stack()), (True, ''))
        self.assertFalse((self.src / 'new.txt').exists())

    def test_patched_files_reads_the_base_not_the_work_tree(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        write(self.src / 'a.txt', 'the work tree is in some other state\n')
        base = {name: BASE.encode() for name in ('a.txt', 'b.txt', 'c.txt')}
        final = patch_stream.patched_files(self.stack(), base.get)
        self.assertEqual(final['a.txt'].decode().split('\n')[4], 'one')
        self.assertEqual(list(final), ['a.txt'])

    def test_patched_files_adds_and_deletes(self):
        write(self.src / 'new.txt', 'added\n')
        git(self.src, 'add', '-N', 'new.txt')
        git(self.src, 'rm', '-q', '--cached', 'c.txt')
        (self.src / 'c.txt').unlink()
        write(self.patches / '0001.patch', git(self.src, 'diff', 'HEAD'))
        git(self.src, 'reset', '-q', '--hard')
        base = {name: BASE.encode() for name in ('a.txt', 'b.txt', 'c.txt')}
        final = patch_stream.patched_files(self.stack(), base.get)
        self.assertEqual(final['new.txt'], b'added\n')
        self.assertIsNone(final['c.txt'])

    def test_patched_files_refuses_a_patch_that_does_not_apply(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        base = {'a.txt': b'something else entirely\n'}
        with self.assertRaises(ValueError):
            patch_stream.patched_files(self.stack(), base.get)


    @unittest.skipUnless(os.name == 'nt', 'core.autocrlf is left alone elsewhere')
    def test_a_global_autocrlf_setting_does_not_reach_patched_files(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        git(self.src, 'config', '--unset', 'core.autocrlf')
        base = {'a.txt': BASE.encode()}
        settings = {'GIT_CONFIG_COUNT': '1', 'GIT_CONFIG_KEY_0': 'core.autocrlf', 'GIT_CONFIG_VALUE_0': 'true'}
        with mock.patch.dict(os.environ, settings):
            self.assertNotIn(b'\r', patch_stream.patched_files(self.stack(), base.get)['a.txt'])
            self.assertEqual(patch_stream.apply(self.src, self.stack()), (True, ''))
        self.assertNotIn(b'\r', (self.src / 'a.txt').read_bytes())

    def test_relative_patch_paths_work(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        base = {name: BASE.encode() for name in ('a.txt', 'b.txt', 'c.txt')}
        cwd = os.getcwd()
        try:
            os.chdir(self.root)
            relative = [Path('patches') / '0001.patch']
            self.assertEqual(patch_stream.patched_files(relative, base.get)['a.txt'].decode().split('\n')[4], 'one')
            self.assertTrue(patch_stream.check(self.src, relative)[0])
            self.assertEqual(patch_stream.apply(self.src, relative), (True, ''))
            self.assertEqual(patch_stream.unapply(self.src, relative), (True, ''))
        finally:
            os.chdir(cwd)


    def test_unsafe_paths_in_a_patch_are_refused_everywhere(self):
        windows = ('..\\secret.txt', 'C:/secret.txt') if os.name == 'nt' else ()  # ordinary file names elsewhere
        for name in ('../secret.txt', '/etc/passwd', 'a/../../x', 'a//b', './x', *windows):
            text = f'diff --git a/{name} b/{name}\n--- a/{name}\n+++ b/{name}\n@@ -1 +1 @@\n-x\n+y\n'
            write(self.patches / '0001.patch', text)
            with self.subTest(name=name):
                ok, message = patch_stream.check(self.src, self.stack())
                self.assertFalse(ok)
                self.assertIn('Unsafe path', message)
                with self.assertRaises(ValueError):
                    patch_stream.patched_files(self.stack(), lambda path: b'x\n')
                self.assertFalse(patch_stream.unapply(self.src, self.stack())[0])
        leaked = list(Path(tempfile.gettempdir()).glob('secret.txt'))
        self.assertEqual(leaked, [])

    def test_a_failure_halfway_puts_back_what_was_undone(self):
        self.make('0001.patch', {'a.txt': (5, 'one')})
        self.make('0002.patch', {'b.txt': (5, 'two')})
        self.make('0003.patch', {'c.txt': (5, 'three')})
        self.apply_all()
        stack = self.stack()
        real = patch_stream._git_apply

        def fail_on_the_first_patch(cwd, patch, reverse):
            if Path(patch).name == '0001.patch' and reverse and Path(cwd) == self.src:
                return subprocess.CompletedProcess([], 1, '', 'simulated failure')
            return real(cwd, patch, reverse)
        patch_stream._git_apply = fail_on_the_first_patch
        try:
            ok, message = patch_stream.unapply(self.src, stack)
        finally:
            patch_stream._git_apply = real
        self.assertFalse(ok)
        self.assertIn('0001.patch', message)
        self.assertNotIn('half-undone', message)
        for name, text in (('a.txt', 'one'), ('b.txt', 'two'), ('c.txt', 'three')):
            self.assertEqual((self.src / name).read_text().split('\n')[4], text, name)  # all three are back


    def test_a_quoted_path_in_a_diff_header_is_refused_not_dropped(self):
        text = 'diff --git "a/caf\\303\\251.txt" "b/caf\\303\\251.txt"\n--- "a/caf\\303\\251.txt"\n+++ "b/caf\\303\\251.txt"\n@@ -1 +1 @@\n-x\n+y\n'
        write(self.patches / '0001.patch', text)
        with self.assertRaises(ValueError):
            patch_stream.files_of(self.stack())
        ok, message = patch_stream.check(self.src, self.stack())
        self.assertFalse(ok)
        self.assertIn('quoted path', message)


if __name__ == '__main__':
    unittest.main()
