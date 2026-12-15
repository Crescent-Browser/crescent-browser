"""The layout recorder: it reads the shape of an app and keeps nothing else. Synthetic apps only."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
spec = importlib.util.spec_from_file_location('record_layout', ROOT / 'tools/release/record_layout.py')
record_layout = importlib.util.module_from_spec(spec)
spec.loader.exec_module(record_layout)


class RecordLayout(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-record-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_the_recorded_layout_round_trips(self):
        """An app built from the fixture records back to the fixture: the recorder finds what the fixture holds."""
        app = fixtures.build_app(self.root)
        self.assertEqual(record_layout.record(app), fixtures.LAYOUT)

    def test_a_dropped_helper_is_missing_from_the_record(self):
        app = fixtures.build_app(self.root)
        helper = next(p for p in app.rglob('*.app') if p.name == 'Crescent Browser Helper (GPU).app')
        for path in sorted(helper.rglob('*'), reverse=True):
            path.unlink() if path.is_file() or path.is_symlink() else path.rmdir()
        helper.rmdir()
        recorded = record_layout.record(app)
        self.assertEqual(len(recorded['bundles']), len(fixtures.LAYOUT['bundles']) - 1)
        self.assertFalse([p for p in recorded['plists'] if 'Helper (GPU).app' in p])

    def test_only_the_names_are_kept_from_an_info_plist(self):
        app = fixtures.build_app(self.root)
        recorded = record_layout.record(app)
        for info in recorded['plists'].values():
            self.assertLessEqual(set(info), {'CFBundleExecutable', 'CFBundleIdentifier'})

    def test_what_is_not_an_app_is_refused(self):
        with self.assertRaises(ValueError):
            record_layout.record(self.root)
        self.assertEqual(record_layout.main([str(self.root)]), 1)

    def test_write(self):
        app = fixtures.build_app(self.root)
        out = self.root / 'layout.json'
        self.assertEqual(record_layout.main([str(app), '--write', str(out)]), 0)
        self.assertEqual(json.loads(out.read_text()), fixtures.LAYOUT)


if __name__ == '__main__':
    unittest.main()
