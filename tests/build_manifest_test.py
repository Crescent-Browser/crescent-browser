"""Regression tests use synthetic source and artifacts, never browser Profiles."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from chromium_build_manifest import (MANIFEST, build_lock,
                                     capture_inputs, complete_build, verified_build,
                                     check_small_incremental_plan,
                                     incremental_plan_environment)


class BuildManifestTests(unittest.TestCase):
    def test_incremental_plan_environment_overrides_user_format(self):
        inherited = {'PATH': '/usr/bin', 'NINJA_STATUS': '[%f/%u] '}
        fixed = incremental_plan_environment(inherited)
        self.assertEqual('[%f/%t] ', fixed['NINJA_STATUS'])
        self.assertEqual('/usr/bin', fixed['PATH'])
        self.assertEqual('[%f/%u] ', inherited['NINJA_STATUS'])

    def test_real_ninja_rejects_large_plan_with_custom_status(self):
        ninja = Path(__file__).resolve().parents[1] / '.cache/chromium/src/third_party/ninja/ninja'
        if not ninja.is_file():
            self.skipTest('Pinned Ninja not installed')
        plan = self.root / 'ninja-fixture'
        plan.mkdir()
        (plan / 'build.ninja').write_text('rule fixture\n  command = unused-dry-run-command\n' +
            ''.join(f'build result{i}: fixture\n' for i in range(101)))
        output = subprocess.check_output([str(ninja), '-C', str(plan), '-n'], text=True,
            env=incremental_plan_environment({**os.environ, 'NINJA_STATUS': '[%f/%u] '}))
        with self.assertRaisesRegex(ValueError, 'exceeds 100'):
            check_small_incremental_plan(output)

    def test_small_incremental_plan_limit(self):
        self.assertEqual(0, check_small_incremental_plan('ninja: no work to do.'))
        self.assertEqual(100, check_small_incremental_plan('[1/100] CXX a.cc\n[100/100] LINK chrome\n'))
        with self.assertRaisesRegex(ValueError, 'exceeds 100'):
            check_small_incremental_plan('[1/101] CXX a.cc\n')
        with self.assertRaisesRegex(ValueError, 'Cannot verify'):
            check_small_incremental_plan('unknown generator output')
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-build-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / 'src'
        self.out = self.source / 'out/Crescent'
        self.out.mkdir(parents=True)
        self.git('init', '-q')
        (self.source / 'browser.cc').write_text('upstream\n')
        self.git('add', 'browser.cc')
        self.git('-c', 'user.name=Crescent Test', '-c', 'user.email=test@example.invalid',
                 'commit', '-qm', 'Synthetic source')
        (self.root / 'tools').mkdir()
        pin = {'revision': self.git('rev-parse', 'HEAD').strip()}
        self.write('tools/chromium-target.json', json.dumps(pin))
        self.write('tools/chromium-args.gn', 'is_component_build=true\n')
        (self.out / 'args.gn').write_text('is_component_build=true\n')
        (self.source / 'browser.cc').write_text('Crescent\n')
        self.write('chromium/patches/0001-test.patch', self.git('diff'))
        self.write('chromium/crescent/BUILD.gn', '# test adapter\n')
        self.write('src/crescent/BUILD.gn', '# test adapter\n')
        for name in ('model.h', 'model.cc', 'arc_import_impl.h', 'arc_import_result.h'):
            self.write('native/core/' + name, '// test\n')
            self.write('src/crescent/native/core/' + name, '// test\n')
        # The onboarding page's engine is owned in design/ and staged under onboarding/.
        self.write('design/prism-engine.js', '// test\n')
        self.write('src/crescent/onboarding/prism-engine.js', '// test\n')
        for name in ('field-guide.webp', 'tour-poster.jpg', 'travel-pin.webp', 'welcome-tour.mp4'):
            self.write(f'design/onboarding/{name}', 'fixture')
            self.write(f'src/crescent/onboarding/{name}', 'fixture')
        for theme in ('Pixel', 'Aurora'):
            asset = f'Icon{theme}Preview'
            self.write(f'ios/CrescentMobile/Resources/Assets.xcassets/{asset}.imageset/{asset}.png', theme)
            self.write(f'src/crescent/onboarding/{theme.lower()}.png', theme)
        self.write('src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser', 'binary')
        (self.out / 'component.dylib').write_text('library')
        self.inputs = capture_inputs(self.root, self.source, self.out)

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.source), *args], text=True)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def complete(self):
        return complete_build(self.root, self.source, self.out, self.inputs)

    def verify(self):
        return verified_build(self.root, self.source, self.out)

    def test_no_manifest_rejects_existing_app(self):
        with self.assertRaisesRegex(ValueError, 'No completed'):
            self.verify()

    def test_completed_build_passes(self):
        self.assertEqual(self.complete(), self.verify())

    def test_patch_change_rejects_stale_binary(self):
        self.complete()
        patch = self.root / 'chromium/patches/0001-test.patch'
        patch.write_text(patch.read_text() + '\n')
        with self.assertRaisesRegex(ValueError, 'Inputs changed'):
            self.verify()

    def test_pin_change_rejected(self):
        self.complete()
        self.write('tools/chromium-target.json', json.dumps({'revision': '0' * 40}))
        with self.assertRaisesRegex(ValueError, 'revision differs'):
            self.verify()

    def test_changed_binary_or_library_rejected(self):
        self.complete()
        for path in (self.out / 'component.dylib',
                     self.out / 'Crescent Browser.app/Contents/MacOS/Crescent Browser'):
            with self.subTest(path=path.name):
                original = path.read_bytes()
                path.write_text('different binary')
                with self.assertRaisesRegex(ValueError, 'App or component'):
                    self.verify()
                path.write_bytes(original)

    def test_changed_inputs_during_build_get_no_receipt(self):
        self.write('tools/chromium-args.gn', 'is_component_build=true\n# changed\n')
        (self.out / 'args.gn').write_text('is_component_build=true\n# changed\n')
        with self.assertRaisesRegex(ValueError, 'changed during compilation'):
            self.complete()
        self.assertFalse((self.out / MANIFEST).exists())

    def test_unapplied_patch_rejected(self):
        self.write('src/browser.cc', 'upstream\n')
        with self.assertRaisesRegex(ValueError, 'not fully applied'):
            capture_inputs(self.root, self.source, self.out)

    def test_changed_overlay_requires_staging_and_build(self):
        self.complete()
        self.write('chromium/crescent/BUILD.gn', '# changed\n')
        with self.assertRaisesRegex(ValueError, 'Staged Crescent sources differ'):
            self.verify()
        self.write('src/crescent/BUILD.gn', '# changed\n')
        with self.assertRaisesRegex(ValueError, 'Inputs changed'):
            self.verify()

    def test_other_target_cannot_certify_browser(self):
        manifest = self.complete()
        manifest['target'] = 'import_smoke'
        (self.out / MANIFEST).write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, 'Not a successful chrome'):
            self.verify()

    def test_build_and_package_cannot_overlap(self):
        with build_lock(self.out):
            with self.assertRaisesRegex(ValueError, 'Another Crescent'):
                with build_lock(self.out):
                    self.fail('Acquired an already held build lock')


if __name__ == '__main__':
    unittest.main()
