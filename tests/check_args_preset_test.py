"""Production GN preset tests: only intended performance/packaging keys differ from the
development file, and nothing security-relevant can be changed. Nothing is built."""
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('check_args_preset', ROOT / 'tools/check_args_preset.py')
preset = importlib.util.module_from_spec(spec)
spec.loader.exec_module(preset)
DEV = preset.DEVELOPMENT.read_text()
PROD = preset.PRODUCTION.read_text()


def problems(production=PROD, development=DEV):
    return preset.check(preset.parse(development), preset.parse(production))


class Preset(unittest.TestCase):
    def test_the_committed_files_pass_and_differ_only_as_intended(self):
        self.assertEqual(problems(), [])
        dev, prod = preset.parse(DEV), preset.parse(PROD)
        changed = {key for key in set(dev) | set(prod) if dev.get(key) != prod.get(key)}
        self.assertEqual(changed, {'is_component_build', 'is_official_build', 'chrome_pgo_phase', 'use_thin_lto',
                                   'dcheck_is_configurable', 'enable_expensive_dchecks'})
        self.assertEqual((dev['dcheck_is_configurable'], dev['enable_expensive_dchecks']), ('true', 'false'))
        self.assertNotIn('dcheck_is_configurable', prod)
        self.assertNotIn('enable_expensive_dchecks', prod)
        self.assertEqual((prod['is_official_build'], prod['is_component_build'], prod['chrome_pgo_phase'],
                          prod['use_thin_lto'], prod['symbol_level']), ('true', 'false', '2', 'true', '0'))
        self.assertEqual(preset.main([]), 0)

    def test_the_windows_file_is_the_development_file_without_the_mac_keys_and_with_the_cpu(self):
        text = preset.WINDOWS.read_text(encoding='utf-8')
        dev, windows = preset.parse(DEV), preset.parse(text)
        self.assertEqual(preset.check_windows(dev, windows), [])
        self.assertEqual(set(dev) - set(windows), {'use_system_xcode', 'mac_min_system_version'})
        self.assertEqual(set(windows) - set(dev), {'target_cpu'})
        for changed in (text + 'use_system_xcode = true\n', text + 'is_asan = true\n',
                        text.replace('target_cpu = "x64"', 'target_cpu = "arm64"'), text.replace('target_cpu = "x64"\n', ''),
                        text.replace('use_siso = false', 'use_siso = true'), text.replace('google_api_key = ""\n', '')):
            with self.subTest(changed=changed[-60:]):
                self.assertNotEqual(preset.check_windows(dev, preset.parse(changed)), [])
        with tempfile.TemporaryDirectory() as temp:
            wrong = Path(temp) / 'windows.gn'
            wrong.write_text(text + 'is_asan = true\n', encoding='utf-8')
            self.assertEqual(preset.main(['--windows', str(wrong)]), 1)

    def test_security_settings_cannot_be_weakened_or_added(self):
        for line in ('is_asan = true', 'dcheck_always_on = false', 'use_libcxx_hardening = false',
                     'enable_backup_ref_ptr_support = false', 'v8_enable_sandbox = false', 'is_cfi = false',
                     'use_partition_alloc = false', 'enable_nacl = true', 'exclude_unwind_tables = true',
                     'use_cfi_cast = false'):
            with self.subTest(line):
                found = problems(PROD + line + '\n')
                self.assertTrue(any('security-relevant' in p for p in found), found)
        found = problems(PROD.replace('google_api_key = ""', 'google_api_key = "AIza-something"'))
        self.assertTrue(any('google_api_key' in p and 'security-relevant' in p for p in found), found)
        with self.assertRaisesRegex(ValueError, 'set twice'):
            problems(PROD + 'is_official_build = false\n')

    def test_both_mac_presets_enable_avc_and_keep_crescent_unbranded(self):
        for text in (DEV, PROD):
            args = preset.parse(text)
            self.assertEqual(args['proprietary_codecs'], 'true')
            self.assertEqual(args['ffmpeg_branding'], '"Chrome"')
            self.assertEqual(args['is_chrome_branded'], 'false')

    def test_development_dcheck_settings_are_exact_and_stay_out_of_production(self):
        """Development DCHECKs log instead of crashing; a release has none, so production may not name them."""
        for line in ('dcheck_is_configurable = true', 'dcheck_is_configurable = false', 'enable_expensive_dchecks = false'):
            with self.subTest(line):
                found = problems(PROD + line + '\n')
                self.assertTrue(any('must be unset' in p for p in found), found)
        for old, new in (('dcheck_is_configurable = true', 'dcheck_is_configurable = false'),
                         ('enable_expensive_dchecks = false', 'enable_expensive_dchecks = true'),
                         ('dcheck_is_configurable = true\n', ''), ('enable_expensive_dchecks = false\n', '')):
            with self.subTest(old):
                found = problems(development=DEV.replace(old, new))
                self.assertTrue(any('development file' in p for p in found), found)

    def test_shared_settings_must_stay_identical(self):
        for old, new in (('mac_min_system_version = "15.4"', 'mac_min_system_version = "13.0"'),
                         ('disable_fieldtrial_testing_config = true', 'disable_fieldtrial_testing_config = false'),
                         ('enable_hangout_services_extension = false', 'enable_hangout_services_extension = true'),
                         ('is_chrome_branded = false\n', ''),
                         ('use_siso = false', 'use_siso = true')):
            with self.subTest(old):
                self.assertNotEqual(problems(PROD.replace(old, new)), [])

    def test_intended_values_are_exact(self):
        for old, new in (('chrome_pgo_phase = 2', 'chrome_pgo_phase = 1'), ('use_thin_lto = true', 'use_thin_lto = false'),
                         ('is_official_build = true', 'is_official_build = false'),
                         ('is_component_build = false', 'is_component_build = true'),
                         ('symbol_level = 0', 'symbol_level = 2'), ('is_debug = false', 'is_debug = true')):
            with self.subTest(old):
                self.assertNotEqual(problems(PROD.replace(old, new)), [])

    def test_only_plain_assignments_are_accepted(self):
        for text in ('if (is_mac) { x = 1 }\n', 'x += [ 1 ]\n', 'import("//a.gni")\n', 'a = 1\na = 2\n',
                     'a == 1\n', 'a = [ "x",\n'):
            with self.subTest(text), self.assertRaises(ValueError):
                preset.parse(text)
        self.assertEqual(preset.parse('a = [ "x y", # c\n  "z" ]\nb = "#not a comment"\n'),
                         {'a': '["x y","z"]', 'b': '"#not a comment"'})

    def test_the_build_script_does_not_apply_the_preset(self):
        """Applying it would need its own out folder and ~60 GB; it must be wired on purpose."""
        self.assertNotIn('production', (ROOT / 'tools/build-chromium.py').read_text())
        self.assertNotIn('production', (ROOT / 'tools/chromium_build_manifest.py').read_text())

    def test_pgo_profile_lookup(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            self.assertEqual(preset.pgo_profile(src), (None, False))
            (src / 'chrome/build').mkdir(parents=True)
            (src / 'chrome/build/mac-arm.pgo.txt').write_text('chrome-mac-arm-1.profdata\n')
            self.assertEqual(preset.pgo_profile(src), ('chrome-mac-arm-1.profdata', False))
            self.assertEqual(preset.main(['--chromium', str(src), '--require-pgo-profile']), 1)
            self.assertEqual(preset.main(['--chromium', str(src)]), 0)
            (src / 'chrome/build/pgo_profiles').mkdir()
            (src / 'chrome/build/pgo_profiles/chrome-mac-arm-1.profdata').write_bytes(b'')
            self.assertEqual(preset.main(['--chromium', str(src), '--require-pgo-profile']), 0)

    def test_x64_and_universal_need_the_profile_named_for_intel_too(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            (src / 'chrome/build/pgo_profiles').mkdir(parents=True)
            (src / 'chrome/build/mac-arm.pgo.txt').write_text('arm.profdata\n')
            (src / 'chrome/build/mac.pgo.txt').write_text('intel.profdata\n')
            (src / 'chrome/build/pgo_profiles/arm.profdata').write_bytes(b'')
            check = ['--chromium', str(src), '--require-pgo-profile']
            self.assertEqual(preset.main(check + ['--arch', 'arm64']), 0)
            self.assertEqual(preset.main(check + ['--arch', 'x64']), 1)        # the Intel profile is not fetched
            self.assertEqual(preset.main(check + ['--arch', 'universal']), 1)  # nor is it for a universal build
            (src / 'chrome/build/pgo_profiles/intel.profdata').write_bytes(b'')
            self.assertEqual(preset.main(check + ['--arch', 'x64']), 0)
            self.assertEqual(preset.main(check + ['--arch', 'universal']), 0)
            (src / 'chrome/build/mac.pgo.txt').unlink()
            self.assertEqual(preset.main(check + ['--arch', 'x64']), 1)        # no name for it at all

    def test_the_production_file_may_leave_out_the_smoke_targets_but_nothing_else_may_differ(self):
        without = '\n'.join(line for line in PROD.splitlines() if not line.startswith('root_extra_deps')) + '\n'
        self.assertNotIn('root_extra_deps', without)
        self.assertEqual(problems(without), [])
        self.assertEqual(problems(without.replace('use_thin_lto = true', 'use_thin_lto = true\nroot_extra_deps = []')), [])
        changed = PROD.replace('"//crescent:import_smoke", ', '')
        self.assertTrue(any('root_extra_deps' in p for p in problems(changed)))


if __name__ == '__main__':
    unittest.main()
