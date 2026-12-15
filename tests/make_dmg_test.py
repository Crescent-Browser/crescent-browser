"""Disk image tests on a small synthetic app (~0.5 MB); every image is deleted afterwards.

Needs macOS (hdiutil); elsewhere only the naming and hash-tree checks run."""
import importlib.util
import io
import os
import plistlib
import subprocess
import sys
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
spec = importlib.util.spec_from_file_location('make_dmg', ROOT / 'tools/release/make_dmg.py')
make_dmg = importlib.util.module_from_spec(spec)
spec.loader.exec_module(make_dmg)
from audit import Log  # noqa: E402

MAC = unittest.skipUnless(fixtures.is_macos() and fixtures.has_tools('hdiutil', 'codesign', 'clang', 'lipo'),
                          'needs macOS with hdiutil, codesign, clang and lipo')


def quiet():
    return Log('test', stream=io.StringIO())


def attached(image):
    """Whether hdiutil still has `image` attached."""
    info = subprocess.run(['hdiutil', 'info', '-plist'], capture_output=True)
    images = plistlib.loads(info.stdout).get('images', []) if info.returncode == 0 else []
    return any(os.path.realpath(i.get('image-path', '')) == os.path.realpath(image) for i in images)


class Naming(unittest.TestCase):
    def test_deterministic_names(self):
        self.assertEqual(make_dmg.dmg_name('0.1.0', 'arm64'), 'Crescent-0.1.0-arm64.dmg')
        self.assertEqual(make_dmg.dmg_name('12.0.3', 'universal'), 'Crescent-12.0.3-universal.dmg')
        for version, arch in (('0.1', 'arm64'), ('v0.1.0', 'arm64'), ('0.1.0', 'x86_64'), ('01.0.0', 'x64')):
            with self.subTest(version=version, arch=arch), self.assertRaises(make_dmg.DmgError):
                make_dmg.dmg_name(version, arch)
        for name in ('', 'a/b', 'x' * 65, ' lead', 'colon:'):
            with self.subTest(name=name), self.assertRaises(make_dmg.DmgError):
                make_dmg.check_volume_name(name)

    def test_hash_tree_sees_content_mode_and_links(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = fixtures.build_app(Path(tmp))
            tree = make_dmg.hash_tree(app)
            current = 'Contents/Frameworks/Crescent Browser Framework.framework/Versions/Current'
            self.assertEqual(tree[current], {'link': fixtures.LAYOUT['symlinks'][current]})  # the Chromium version of the layout
            target = app / 'Contents/MacOS/Crescent Browser'
            target.chmod(0o644)
            self.assertTrue(make_dmg.compare_trees(tree, make_dmg.hash_tree(app)))
            target.chmod(0o755)
            target.write_bytes(b'changed')
            self.assertIn('Contents/MacOS/Crescent Browser', make_dmg.compare_trees(tree, make_dmg.hash_tree(app))[0])

    def test_dry_run_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'out'
            facts = make_dmg.build(Path(tmp) / 'Missing.app', '0.1.0', 'arm64', out, log=quiet())
            self.assertFalse(facts['executed'])
            self.assertFalse(out.exists())


@MAC
class Image(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-dmg-test-')
        self.root = Path(self.temp.name)
        self.app = fixtures.build_app(self.root / 'src', real_code=True)
        subprocess.run(['codesign', '--force', '--deep', '--sign', '-', '--timestamp=none', str(self.app)],
                       check=True, capture_output=True)
        self.out = self.root / 'out'

    def tearDown(self):
        self.temp.cleanup()

    def build(self, **kwargs):
        return make_dmg.build(self.app, '0.1.0', 'arm64', self.out, 'Crescent Test', execute=True, log=quiet(),
                              **kwargs)

    def test_builds_verifies_and_writes_the_checksum(self):
        facts = self.build()
        dmg = self.out / 'Crescent-0.1.0-arm64.dmg'
        self.assertEqual(Path(facts['dmg']), dmg)
        self.assertFalse(facts['reused'])
        self.assertEqual(sorted(p.name for p in self.out.iterdir()),
                         ['Crescent-0.1.0-arm64.dmg', 'Crescent-0.1.0-arm64.dmg.sha256'])
        self.assertEqual(subprocess.run(['shasum', '-a', '256', '-c', dmg.name + '.sha256'], cwd=self.out,
                                        capture_output=True).returncode, 0)
        self.assertFalse(attached(dmg))
        image = subprocess.run(['hdiutil', 'imageinfo', '-plist', str(dmg)], capture_output=True)
        self.assertEqual(plistlib.loads(image.stdout)['Format'], 'UDZO')
        log = quiet()
        again = make_dmg.build(self.app, '0.1.0', 'arm64', self.out, 'Crescent Test', execute=True, log=log)
        self.assertTrue(again['reused'])
        self.assertEqual(again['sha256'], facts['sha256'])
        self.assertIn('up-to-date', [e['status'] for e in log.events])

    def test_a_different_app_is_refused_unless_forced_and_always_detached(self):
        first = self.build()
        dmg = Path(first['dmg'])
        (self.app / 'Contents/Resources').mkdir(exist_ok=True)
        (self.app / 'Contents/Resources/extra.txt').write_text('new')
        with self.assertRaisesRegex(make_dmg.DmgError, 'differs'):
            self.build()
        self.assertFalse(attached(dmg))
        self.assertEqual(make_dmg.digest(dmg), first['sha256'])
        forced = self.build(force=True)
        self.assertFalse(forced['reused'])
        make_dmg.verify(dmg, self.app, 'Crescent Test', quiet())
        with self.assertRaisesRegex(make_dmg.DmgError, 'Volume name'):
            make_dmg.verify(dmg, self.app, 'Other Name', quiet())
        self.assertFalse(attached(dmg))

    def test_wrong_architecture_is_refused(self):
        with self.assertRaisesRegex(make_dmg.DmgError, 'not x64'):
            make_dmg.build(self.app, '0.1.0', 'x64', self.out, execute=True, log=quiet())

    def test_command_line_verify_only(self):
        self.build()
        tool = ROOT / 'tools/release/make_dmg.py'
        args = [sys.executable, '-B', str(tool), str(self.app), '--version', '0.1.0', '--arch', 'arm64',
                '--output-dir', str(self.out), '--volume-name', 'Crescent Test', '--verify-only']
        self.assertEqual(subprocess.run(args, capture_output=True).returncode, 0)
        (self.out / 'Crescent-0.1.0-arm64.dmg.sha256').write_text('0' * 64 + '  Crescent-0.1.0-arm64.dmg\n')
        result = subprocess.run(args, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn('sha256', result.stdout)

    # --- what the volume may hold, and what a leaked mount means (review findings) ---

    def image_of(self, name, populate):
        """An image whose root `populate(staging)` fills; returns its path."""
        staging = self.root / ('staging-' + name)
        staging.mkdir()
        populate(staging)
        image = self.root / (name + '.dmg')
        subprocess.run(['hdiutil', 'create', '-volname', 'Crescent Test', '-srcfolder', str(staging), '-fs', 'HFS+',
                        '-format', 'UDZO', '-ov', '-quiet', str(image)], check=True, capture_output=True)
        return image

    def test_a_link_in_place_of_the_app_is_refused(self):
        def populate(staging):
            os.symlink(self.app, staging / self.app.name)  # compared with itself, if followed
            os.symlink('/Applications', staging / 'Applications')
        image = self.image_of('linked', populate)
        with self.assertRaisesRegex(make_dmg.DmgError, 'real folder'):
            make_dmg.verify(image, self.app, 'Crescent Test', quiet())
        self.assertFalse(attached(image))

    def test_extra_hidden_files_are_refused_but_the_systems_own_are_not(self):
        def populate(extra):
            def inner(staging):
                subprocess.run(['ditto', str(self.app), str(staging / self.app.name)], check=True)
                os.symlink('/Applications', staging / 'Applications')
                (staging / extra).write_text('x')
            return inner
        sneaky = self.image_of('hidden', populate('.payload'))
        with self.assertRaisesRegex(make_dmg.DmgError, 'only'):
            make_dmg.verify(sneaky, self.app, 'Crescent Test', quiet())
        visible = self.image_of('visible', populate('README.txt'))
        with self.assertRaisesRegex(make_dmg.DmgError, 'only'):
            make_dmg.verify(visible, self.app, 'Crescent Test', quiet())
        system = self.image_of('system', populate('.DS_Store'))
        make_dmg.verify(system, self.app, 'Crescent Test', quiet())  # a Finder's own file is fine
        for image in (sneaky, visible, system):
            self.assertFalse(attached(image))

    def test_an_app_that_does_not_verify_is_refused_when_a_signed_one_is_expected(self):
        unsigned = fixtures.build_app(self.root / 'unsigned', real_code=True)
        with self.assertRaisesRegex(make_dmg.DmgError, 'does not verify'):
            make_dmg.build(unsigned, '0.1.0', 'arm64', self.root / 'out2', 'Crescent Test', execute=True,
                           log=quiet(), expect_signed=True)
        self.assertEqual(list((self.root / 'out2').glob('*.dmg')), [])
        # Without the expectation the old behaviour stands (the in-image check is skipped).
        make_dmg.build(unsigned, '0.1.0', 'arm64', self.root / 'out3', 'Crescent Test', execute=True, log=quiet())

    def test_a_mount_that_will_not_detach_fails_the_run(self):
        facts = self.build()
        dmg = Path(facts['dmg'])
        bin_dir = self.root / 'bin'
        bin_dir.mkdir()
        shim = bin_dir / 'hdiutil'
        shim.write_text('#!/bin/sh\nif [ "$1" = detach ]; then echo "Resource busy" >&2; exit 16; fi\n'
                        'exec /usr/bin/hdiutil "$@"\n')
        shim.chmod(0o755)
        try:
            with mock.patch.dict(os.environ, {'PATH': str(bin_dir) + os.pathsep + os.environ['PATH']}):
                with self.assertRaisesRegex(make_dmg.DmgError, 'still mounted'):
                    make_dmg.verify(dmg, self.app, 'Crescent Test', quiet())
                with self.assertRaisesRegex(make_dmg.DmgError, 'does not match the app|still mounted'):
                    make_dmg.build(self.app, '0.1.0', 'arm64', self.out, 'Crescent Test', execute=True, log=quiet())
        finally:
            info = subprocess.run(['/usr/bin/hdiutil', 'info', '-plist'], capture_output=True)
            for image in plistlib.loads(info.stdout).get('images', []):
                if os.path.realpath(image.get('image-path', '')) == os.path.realpath(dmg):
                    for entity in image.get('system-entities', []):
                        if entity.get('mount-point'):
                            subprocess.run(['/usr/bin/hdiutil', 'detach', '-force', entity['mount-point']],
                                           capture_output=True)
        self.assertFalse(attached(dmg))


if __name__ == '__main__':
    unittest.main()
