"""The files staged into the Chromium checkout cover what the browser's GN targets name (real repository tree, no checkout needed)."""
from pathlib import Path
import re
import sys
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
from overlay_files import owned_files


class OverlayFilesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = owned_files(root)
        cls.gn = (root / 'chromium/crescent/BUILD.gn').read_text()

    def test_every_source_the_gn_names_under_native_core_is_staged(self):
        named = set(re.findall(r'"(native/core/(?:sync|command|snapshot|config|update)/[^"$]+)"', self.gn))
        named = {n for n in named if not (root / n).is_dir()}  # a folder named for a test define, such as CRESCENT_UPDATE_TEST_DIR
        self.assertGreater(len(named), 30)
        self.assertEqual([], sorted(n for n in named if n not in self.files))

    def test_every_library_source_in_sources_txt_is_staged(self):
        lines = (root / 'native/core/sync/sources.txt').read_text().splitlines()
        names = [l.strip() for l in lines if l.strip() and not l.startswith('#')]
        self.assertGreater(len(names), 10)
        self.assertEqual([], [n for n in names if 'native/core/sync/' + n not in self.files])
        self.assertIn('native/core/sync/sources.txt', self.files)  # the GN build reads the list itself
        desktop = (root / 'native/core/sync/desktop_sources.txt').read_text().splitlines()
        names = [l.strip() for l in desktop if l.strip() and not l.startswith('#')]
        self.assertGreater(len(names), 0)
        self.assertEqual([], [n for n in names if 'native/core/sync/' + n not in self.files])
        self.assertIn('native/core/sync/desktop_sources.txt', self.files)

    def test_build_files_and_the_dev_hub_stay_out(self):
        for name in self.files:
            self.assertNotIn(Path(name).name, ('CMakeLists.txt', 'dev_hub.cc', 'fake_phone.cc', 'README.md'), name)

    def test_every_sync_and_command_header_and_test_is_staged(self):
        for sub in ('sync', 'command', 'snapshot'):
            for path in (root / 'native/core' / sub).rglob('*'):
                if path.suffix in ('.h', '.cc', '.c') and path.name not in ('dev_hub.cc', 'fake_phone.cc'):
                    self.assertIn(f'native/core/{sub}/{path.relative_to(root / "native/core" / sub)}', self.files)

    def test_update_core_and_its_fixtures_are_staged(self):
        for name in ('json_value.cc', 'manifest.cc', 'pinned_keys.h', 'test/logic_test.cc', 'test/releases.json', 'test/desktop-v0.1.1.update.json'):
            self.assertIn(f'native/core/update/{name}', self.files)

    def test_the_blocking_pack_core_is_staged(self):
        self.assertIn('native/core/blocking_pack/manifest.cc', self.files)

    def test_names_are_relative_and_clean(self):
        for name in self.files:
            self.assertFalse(Path(name).is_absolute(), name)
            self.assertNotIn('..', Path(name).parts, name)


if __name__ == '__main__':
    unittest.main()
