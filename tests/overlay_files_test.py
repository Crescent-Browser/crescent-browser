"""The files staged into the Chromium checkout cover what the browser's GN targets name (real repository tree, no checkout needed)."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
from overlay_files import owned_files


class OverlayFilesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = owned_files(root)
        cls.gn = (root / 'chromium/crescent/BUILD.gn').read_text(encoding='utf-8')

    def test_every_source_the_gn_names_under_native_core_is_staged(self):
        named = set(re.findall(r'"(native/core/(?:sync|command|snapshot|config|cli|control|update)/[^"$]+)"', self.gn))
        named = {n for n in named if not (root / n).is_dir()}  # a folder named for a test define, such as CRESCENT_UPDATE_TEST_DIR
        self.assertGreater(len(named), 30)
        self.assertEqual([], sorted(n for n in named if n not in self.files))

    def test_every_library_source_in_sources_txt_is_staged(self):
        lines = (root / 'native/core/sync/sources.txt').read_text(encoding='utf-8').splitlines()
        names = [l.strip() for l in lines if l.strip() and not l.startswith('#')]
        self.assertGreater(len(names), 10)
        self.assertEqual([], [n for n in names if 'native/core/sync/' + n not in self.files])
        self.assertIn('native/core/sync/sources.txt', self.files)  # the GN build reads the list itself
        desktop = (root / 'native/core/sync/desktop_sources.txt').read_text(encoding='utf-8').splitlines()
        names = [l.strip() for l in desktop if l.strip() and not l.startswith('#')]
        self.assertGreater(len(names), 0)
        self.assertEqual([], [n for n in names if 'native/core/sync/' + n not in self.files])
        self.assertIn('native/core/sync/desktop_sources.txt', self.files)

    def test_build_files_and_the_dev_hub_stay_out(self):
        for name in self.files:
            self.assertNotIn(Path(name).name, ('CMakeLists.txt', 'dev_hub.cc', 'fake_phone.cc', 'README.md'), name)

    def test_every_sync_and_command_header_and_test_is_staged(self):
        for sub in ('sync', 'command', 'snapshot', 'cli', 'control', 'fs'):
            for path in (root / 'native/core' / sub).rglob('*'):
                if path.suffix in ('.h', '.cc', '.c') and path.name not in ('dev_hub.cc', 'fake_phone.cc'):
                    self.assertIn(f'native/core/{sub}/{path.relative_to(root / "native/core" / sub).as_posix()}', self.files)

    def test_update_core_and_its_fixtures_are_staged(self):
        for name in ('json_value.cc', 'manifest.cc', 'pinned_keys.h', 'test/logic_test.cc', 'test/releases.json', 'test/desktop-v0.1.1.update.json'):
            self.assertIn(f'native/core/update/{name}', self.files)

    def test_the_blocking_pack_core_is_staged(self):
        self.assertIn('native/core/blocking_pack/manifest.cc', self.files)

    def test_names_are_relative_and_clean(self):
        for name in self.files:
            self.assertFalse(Path(name).is_absolute(), name)
            self.assertNotIn('..', Path(name).parts, name)
            self.assertNotIn('\\', name)  # the staged manifest names files the same way on every system


class StagingLinkTests(unittest.TestCase):
    """stage-chromium.py over a stand-in repository with two files to stage, one of them in a folder."""
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-stage-test-', ignore_cleanup_errors=True)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        source = self.root / '.cache/chromium/src'
        self.target = source / 'crescent'
        self.outside = self.root / 'outside'
        for folder in (source, self.outside, self.root / 'tools'):
            folder.mkdir(parents=True)
        for args in (['init', '-q'], ['-c', 'user.name=Crescent Test', '-c', 'user.email=test@example.invalid',
                                      'commit', '-q', '--allow-empty', '-m', 'Synthetic']):
            subprocess.check_call(['git', '-C', str(source), *args])
        revision = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
        (self.root / 'tools/chromium-target.json').write_bytes(f'{{"revision": "{revision}"}}'.encode())
        (self.root / 'tools/overlay_files.py').write_bytes(
            b"def owned_files(root):\n    return {'a.txt': root / 'a.txt', 'sub/b.txt': root / 'b.txt'}\n")
        (self.root / 'tools/stage-chromium.py').write_bytes((root / 'tools/stage-chromium.py').read_bytes())
        for name in ('a.txt', 'b.txt'):
            (self.root / name).write_bytes(b'staged')

    def stage(self, *args):
        return subprocess.run([sys.executable, '-B', str(self.root / 'tools/stage-chromium.py'), *args],
                              capture_output=True, text=True)

    def assert_refused(self, *args):
        result = self.stage(*args)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('symbolic link or junction', result.stderr)

    def folder_link(self, target, path):
        if os.name == 'nt':
            import _winapi
            _winapi.CreateJunction(str(target), str(path))  # needs no rights, unlike a symbolic link
        else:
            os.symlink(target, path, target_is_directory=True)

    def test_a_staged_file_turned_into_a_link_is_not_written_through(self):
        self.assertEqual(self.stage().returncode, 0)
        (self.outside / 'a.txt').write_bytes(b'staged')  # identical, so the digest check passes
        (self.target / 'a.txt').unlink()
        try:
            os.symlink(self.outside / 'a.txt', self.target / 'a.txt')
        except OSError:
            self.skipTest('cannot make symbolic links here')
        (self.root / 'a.txt').write_bytes(b'changed')
        self.assert_refused()
        self.assertEqual((self.outside / 'a.txt').read_bytes(), b'staged')

    def test_a_linked_folder_inside_the_staging_tree_is_refused(self):
        self.assertEqual(self.stage().returncode, 0)
        (self.target / 'sub').rename(self.outside / 'sub')
        self.folder_link(self.outside / 'sub', self.target / 'sub')
        (self.root / 'b.txt').write_bytes(b'changed')
        self.assert_refused()
        self.assert_refused('--remove')
        self.assertEqual((self.outside / 'sub/b.txt').read_bytes(), b'staged')

    def test_a_linked_staging_folder_is_refused(self):
        self.folder_link(self.outside, self.target)
        self.assert_refused()
        self.assert_refused('--remove')
        self.assertEqual(list(self.outside.iterdir()), [])


if __name__ == '__main__':
    unittest.main()
