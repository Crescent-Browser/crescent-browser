"""Tests for tools/release/ci_build.py: the parts of a staged release build that run without a runner or a Chromium checkout.

They cover the args each platform builds with, the release identity, source times, the stage archive (times kept to the
nanosecond, links kept, a different build refused, nothing left to build after a restore), stopping Ninja at the time
budget, choosing Xcode and keeping it across stages, the signing identity check and what the product holds. The
machine-changing commands are checked to refuse outside GitHub Actions.
"""
import argparse
import io
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
sys.path.insert(0, str(ROOT / 'tools'))
import ci_build  # noqa: E402
import check_args_preset  # noqa: E402

PRESET = (ROOT / 'tools/chromium-args.production.gn').read_text(encoding='utf-8')


def can_link():
    """Windows lets only some users make symbolic links (Developer Mode or an elevated prompt)."""
    with tempfile.TemporaryDirectory() as temp:
        try:
            os.symlink('target', Path(temp) / 'link')
        except OSError:
            return False
    return True


LINKS = can_link()


class ReleaseArgs(unittest.TestCase):
    def values(self, platform, release=False):
        return check_args_preset.parse(ci_build.release_args(platform, release))

    def test_every_platform_keeps_the_production_settings(self):
        production = check_args_preset.parse(PRESET)
        for platform in ci_build.PLATFORMS:
            with self.subTest(platform=platform):
                values = self.values(platform)
                for key in ('is_official_build', 'is_component_build', 'use_thin_lto', 'chrome_pgo_phase', 'is_debug',
                            'disable_fieldtrial_testing_config', 'google_api_key', 'enable_hangout_services_extension'):
                    self.assertEqual(values[key], production[key], key)
                self.assertEqual(values['is_official_build'], 'true')
                self.assertEqual(values['is_component_build'], 'false')
                self.assertNotIn('root_extra_deps', values)  # the import smoke tests are not shipped

    def test_cpu_and_mac_only_keys(self):
        mac = self.values('macos')
        self.assertEqual(mac['target_cpu'], '"arm64"')
        self.assertEqual(mac['use_system_xcode'], 'true')
        self.assertEqual(mac['mac_min_system_version'], '"15.4"')
        for platform in ('windows', 'linux'):
            values = self.values(platform)
            self.assertEqual(values['target_cpu'], '"x64"')
            for key in ci_build.MAC_ONLY_ARGS:
                self.assertNotIn(key, values)

    def test_only_the_listed_differences_from_the_preset(self):
        production = check_args_preset.parse(PRESET)
        for platform in ci_build.PLATFORMS:
            values = self.values(platform)
            dropped = {'root_extra_deps'} | (set() if platform == 'macos' else set(ci_build.MAC_ONLY_ARGS))
            self.assertEqual(set(production) - set(values), dropped)
            self.assertEqual(set(values) - set(production), {'target_cpu'})

    def test_a_preset_that_picks_the_cpu_is_refused(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.release_args('linux', preset_text=PRESET + 'target_cpu = "arm64"\n')

    def test_windows_builds_with_the_installed_toolchain(self):
        self.assertEqual(ci_build.build_env('windows')['DEPOT_TOOLS_WIN_TOOLCHAIN'], '0')

    def test_release_and_test_builds_have_different_settings_files(self):
        self.assertNotEqual(ci_build.release_args('macos', True), ci_build.release_args('macos', False))

    def test_unknown_platform(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.release_args('android')


class Branding(unittest.TestCase):
    TEXT = 'PRODUCT_FULLNAME=Crescent Browser\nMAC_BUNDLE_ID=com.crescentbrowser.macos.dev\nMAC_CREATOR_CODE=Crsc\n'

    def test_release_gets_the_production_identity(self):
        text = ci_build.branding_text(self.TEXT, release=True)
        self.assertIn('\nMAC_BUNDLE_ID=com.crescentbrowser.macos\n', text)
        self.assertEqual(text.replace('com.crescentbrowser.macos\n', 'com.crescentbrowser.macos.dev\n'), self.TEXT)

    def test_test_build_keeps_the_development_identity(self):
        self.assertEqual(ci_build.branding_text(self.TEXT, release=False), self.TEXT)

    def test_unexpected_branding_is_refused(self):
        for text in ('MAC_BUNDLE_ID=org.chromium.Chromium\n', 'PRODUCT_FULLNAME=x\n', self.TEXT + self.TEXT):
            with self.subTest(text=text), self.assertRaises(ci_build.BuildError):
                ci_build.branding_text(text, release=True)

    def test_the_patch_still_sets_the_development_identity(self):
        patch_text = (ROOT / 'chromium/patches/0002-macos-crescent-brand-and-data-directory.patch').read_text()
        self.assertIn('+MAC_BUNDLE_ID=' + ci_build.DEVELOPMENT_ID + '\n', patch_text)


class WindowsReleaseIdentity(unittest.TestCase):
    """Patch 0020 gives every Windows build the development names; only a release gets the release's, which are permanent."""
    PATCH = (ROOT / 'chromium/patches/0020-windows.patch').read_text(encoding='utf-8')
    MODES = 'chrome/install_static/chromium_install_modes.h'

    def patched(self, name):
        """The lines of `name` after patch 0020, as far as the patch shows them."""
        section = self.PATCH.split(f'+++ b/{name}\n', 1)[1].split('\ndiff --git ', 1)[0]
        lines = ''.join(line[1:] + '\n' for line in section.splitlines() if line[:1] in ('+', ' '))
        return lines + ('        .supports_system_level = true,\n' if '.supports_system_level' not in lines and name == self.MODES else '')

    def test_every_name_of_the_patch_is_a_release_name_afterwards(self):
        for name in ci_build.WINDOWS_RELEASE_IDENTITY:
            with self.subTest(file=name):
                text = ci_build.windows_identity_text(name, self.patched(name))
                self.assertNotRegex(text, r'Crescent Dev|CrescDev|crescent-dev|CrescentBrowser\.Dev')
        modes = ci_build.windows_identity_text(self.MODES, self.patched(self.MODES))
        self.assertIn('kProductPathName[] = L"Crescent";', modes)
        self.assertIn('.supports_system_level = false,', modes)
        self.assertRegex(modes, r'supports_set_as_default_browser =\s+false')  # the program is still called chrome.exe

    def test_no_development_name_of_the_patch_is_left_out(self):
        for name in re.findall(r'(?m)^\+\+\+ b/(.+)$', self.PATCH):
            if name not in ci_build.WINDOWS_RELEASE_IDENTITY:
                with self.subTest(file=name):
                    added = '\n'.join(line for line in self.patched(name).splitlines())
                    self.assertNotRegex(added, r'L?"Crescent Dev|CrescDev|"crescent-dev"|CrescentBrowser\.Dev')

    def test_prog_ids_stay_within_the_limit(self):
        for pair in ci_build.WINDOWS_RELEASE_IDENTITY[self.MODES]:
            if 'HTM"' in pair[1] or 'PDF"' in pair[1]:
                self.assertLessEqual(len(pair[1].strip('L"')), 11)

    def test_a_name_that_moved_stops_the_release(self):
        text = self.patched(self.MODES)
        for changed in (text.replace('L"CrescDevHTM"', 'L"Other"'), text + text):
            with self.subTest(), self.assertRaisesRegex(ci_build.BuildError, 'patch 0020'):
                ci_build.windows_identity_text(self.MODES, changed)

    def prepare(self, source, release, version, build=8):
        for name in ci_build.WINDOWS_RELEASE_IDENTITY:
            (source / name).parent.mkdir(parents=True, exist_ok=True)
            (source / name).write_bytes(self.patched(name).encode())
        with patch.object(ci_build, 'SOURCE', source), patch.object(ci_build, 'require_runner'), \
                patch.object(ci_build, 'build_env', return_value={}), patch.object(ci_build, 'run'), \
                patch.object(ci_build, 'ensure_windows_sdk'), patch.object(ci_build, 'missing_pgo_profiles', return_value=[]), \
                patch.object(ci_build, 'normalize_times', return_value=0), patch('sys.stdout', new_callable=io.StringIO):
            ci_build.command_prepare(argparse.Namespace(platform='windows', release=release, version=version, update_build=build))
        return source / ci_build.OUT_NAME / ci_build.WINDOWS_VERSION_FILE

    def test_prepare_names_a_release_and_writes_its_version_once(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'src'
            file = self.prepare(source, True, '0.2.1')
            self.assertEqual(file.read_bytes(), b'0.2.1')
            self.assertIn('L"CrescentHTM"', (source / self.MODES).read_text())
            number = file.with_name(ci_build.WINDOWS_BUILD_FILE)
            self.assertEqual(number.read_bytes(), b'8')
            packed = self.patched('chrome/installer/mini_installer/chrome.release')
            for name in (ci_build.WINDOWS_VERSION_FILE, ci_build.WINDOWS_BUILD_FILE):  # beside chrome.dll, in every build that has them
                self.assertIn(f'\n{name}: %(VersionDir)s\\\n', packed)
            os.utime(file, (1, 1))
            self.prepare(source, True, '0.2.1')  # a later stage: the file keeps its time, or the installer would be packed again
            self.assertEqual(file.stat().st_mtime, 1)
            with self.assertRaisesRegex(ci_build.BuildError, 'another version'):
                self.prepare(source, True, '0.2.2')
            with self.assertRaisesRegex(ci_build.BuildError, 'another version'):
                self.prepare(source, True, '0.2.1', build=9)

    def test_a_test_build_keeps_the_development_names_and_has_no_version(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'src'
            file = self.prepare(source, False, '', build=None)
            self.assertFalse(file.exists() or file.with_name(ci_build.WINDOWS_BUILD_FILE).exists())
            self.assertIn('L"CrescDevHTM"', (source / self.MODES).read_text())

    def test_a_release_without_a_version_is_refused(self):
        with tempfile.TemporaryDirectory() as temp, self.assertRaises(ci_build.BuildError):
            self.prepare(Path(temp) / 'src', True, '')
        for build in (None, 0):
            with tempfile.TemporaryDirectory() as temp, self.assertRaisesRegex(ci_build.BuildError, '--update-build'):
                self.prepare(Path(temp) / 'src', True, '0.2.1', build=build)

    def test_the_stage_hands_the_version_to_prepare_and_the_browser_reads_it_beside_its_library(self):
        action = (ROOT / '.github/actions/chromium-stage/action.yml').read_text(encoding='utf-8')
        step = action[:action.index('ci_build.py prepare')].rsplit('- name:', 1)[1]
        self.assertIn('VERSION: ${{ inputs.version }}', step)
        self.assertIn('flags+=(--version "$VERSION")', step)
        command = action.split('ci_build.py prepare', 1)[0].rsplit('run: |', 1)[1]
        self.assertIn('[[ "$RELEASE" == true && -n "$BUILD" ]] && flags+=(--update-build "$BUILD")', command)
        reader = (ROOT / 'chromium/crescent/config_service.cc').read_text(encoding='utf-8')
        self.assertIn('#if BUILDFLAG(IS_WIN)\n  constexpr int kFolder = base::DIR_MODULE;\n', reader)


class WindowsSdk(unittest.TestCase):
    """GitHub's image lacks the SDK the pinned Chromium names; the build installs Microsoft's, by its digest."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / 'build').mkdir()
        self.toolchain('10.0.28000.0')

    def toolchain(self, version):
        (self.root / 'build/vs_toolchain.py').write_text(f"TOOLCHAIN_HASH = 'x'\nSDK_VERSION = '{version}'\n")

    def install(self, *_, **__):
        for name in ci_build.WINDOWS_SDK_FILES:
            file = self.root / 'kits' / name.format(version=ci_build.WINDOWS_SDK['version'])
            file.parent.mkdir(parents=True, exist_ok=True)
            file.touch()
        return SimpleNamespace(returncode=3010)

    def ensure(self, run, digest=ci_build.WINDOWS_SDK['sha256']):
        with patch.object(ci_build.urllib.request, 'urlretrieve') as fetch, patch.object(ci_build, 'file_digest', return_value=digest), \
                patch.object(ci_build.subprocess, 'run', side_effect=run) as started, patch('sys.stdout', new_callable=io.StringIO):
            try:
                ci_build.ensure_windows_sdk(self.root, self.root / 'kits')
            finally:
                self.fetched, self.started = fetch.call_count, started.call_count

    def test_it_is_installed_once(self):
        self.ensure(self.install)
        self.assertEqual((self.fetched, self.started), (1, 1))
        self.ensure(self.install)
        self.assertEqual((self.fetched, self.started), (0, 0))

    def test_another_file_is_not_run(self):
        with self.assertRaisesRegex(ci_build.BuildError, 'not the pinned one'):
            self.ensure(self.install, digest='0' * 64)
        self.assertEqual(self.started, 0)

    def test_an_installation_that_left_files_out_is_an_error(self):
        with self.assertRaisesRegex(ci_build.BuildError, 'missing: Include'):
            self.ensure(lambda *_, **__: SimpleNamespace(returncode=0))

    def test_a_new_chromium_that_asks_for_another_sdk_is_said(self):
        self.toolchain('10.0.30000.0')
        with self.assertRaisesRegex(ci_build.BuildError, 'update WINDOWS_SDK'):
            self.ensure(self.install)
        self.assertEqual(self.fetched, 0)


class DataDirectory(unittest.TestCase):
    """The app keeps its data in ~/Library/Application Support/<CrProductDirName>, read from the outer app's Info.plist.
    Only a release uses `Crescent`; patch 0002 sets `Crescent Dev` for development builds and a CI-built test app has its own."""
    PATCH = (ROOT / 'chromium/patches/0002-macos-crescent-brand-and-data-directory.patch').read_text()

    def patched_plist(self):
        """chrome/app/app-Info.plist with the lines patch 0002 adds to it, among other keys."""
        section = self.PATCH.split('+++ b/chrome/app/app-Info.plist\n', 1)[1].split('\n--- ', 1)[0]
        added = ''.join(line[1:] + '\n' for line in section.splitlines() if line.startswith('+'))
        self.assertIn('CrProductDirName', added)
        return ('<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0">\n<dict>\n' + added +
                '\t<key>CFBundleExecutable</key>\n\t<string>${EXECUTABLE_NAME}</string>\n</dict>\n</plist>\n')

    def prepared(self, release):
        """The source Info.plist after `prepare`, with the steps that need a checkout or a runner mocked."""
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'src'
            plist = source / 'chrome/app/app-Info.plist'
            (source / ci_build.BRANDING).parent.mkdir(parents=True)
            (source / ci_build.BRANDING).write_text(Branding.TEXT)
            plist.write_text(self.patched_plist())
            with patch.object(ci_build, 'SOURCE', source), patch.object(ci_build, 'require_runner'), \
                    patch.object(ci_build, 'build_env', return_value={}), patch.object(ci_build, 'run'), \
                    patch.object(ci_build, 'missing_pgo_profiles', return_value=[]), \
                    patch.object(ci_build, 'normalize_times', return_value=0), \
                    patch('sys.stdout', new_callable=io.StringIO):
                ci_build.command_prepare(argparse.Namespace(platform='macos', release=release))
            return plistlib.loads(plist.read_bytes())

    def test_a_ci_test_build_does_not_share_the_data_directory(self):
        directory = self.prepared(release=False)['CrProductDirName']
        self.assertEqual(directory, 'Crescent CI Test')

    def test_a_release_build_keeps_the_data_directory(self):
        self.assertEqual(self.prepared(release=True)['CrProductDirName'], 'Crescent')

    def test_a_tree_patched_by_the_older_patch_still_prepares(self):
        old = self.PATCH.replace('+\t<string>Crescent Dev</string>\n', '+\t<string>Crescent</string>\n')
        self.assertNotEqual(old, self.PATCH)
        with patch.object(DataDirectory, 'PATCH', old):
            self.assertEqual(self.prepared(release=True)['CrProductDirName'], 'Crescent')
            self.assertEqual(self.prepared(release=False)['CrProductDirName'], 'Crescent CI Test')

    def test_an_unknown_data_directory_is_refused(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.app_plist_text('<key>CrProductDirName</key><string>Elsewhere</string>', release=True)

    def test_locally_packaged_apps_keep_their_own(self):
        # Local builds never run ci_build.py (it refuses outside GitHub Actions): they get what the patch says, and the
        # packaging helper names the test copy and its data folder, never the release's.
        self.assertIn('+\t<key>CrProductDirName</key>\n+\t<string>Crescent Dev</string>\n', self.PATCH)
        packaging = (ROOT / 'tools/package-macos-dev.py').read_text()
        self.assertIn("shown_name = 'Crescent Dev'", packaging)
        self.assertIn("data_directory = 'Crescent Dev'", packaging)
        self.assertEqual(packaging.count("shown_name = data_directory = 'Crescent QA'"), 1)
        self.assertIn("metadata['CFBundleDisplayName'] = shown_name", packaging)
        self.assertIn("output.name.casefold() == 'crescent browser.app'", packaging)
        self.assertNotIn('CI Test', packaging)


class PgoProfiles(unittest.TestCase):
    def test_both_profiles_are_required(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp)
            (source / 'chrome/build/pgo_profiles').mkdir(parents=True)
            (source / 'chrome/build/mac-arm.pgo.txt').write_text('chrome-mac-arm-1.profdata\n')
            self.assertEqual(ci_build.missing_pgo_profiles('macos', source),
                             ['chrome/build/pgo_profiles/chrome-mac-arm-1.profdata', ci_build.V8_PGO_DIRECTORY + '/x64.profile'])
            (source / 'chrome/build/pgo_profiles/chrome-mac-arm-1.profdata').write_bytes(b'p')
            (source / ci_build.V8_PGO_DIRECTORY).mkdir(parents=True)
            (source / ci_build.V8_PGO_DIRECTORY / 'x64.profile').write_bytes(b'v')
            self.assertEqual(ci_build.missing_pgo_profiles('macos', source), [])
            (source / 'chrome/build/win64.pgo.txt').write_text('chrome-win64-1.profdata\n')
            (source / 'chrome/build/pgo_profiles/chrome-win64-1.profdata').write_bytes(b'p')
            # A Windows host builds V8 with the right-to-left profile; the x64 one alone does not do.
            self.assertEqual(ci_build.missing_pgo_profiles('windows', source), [ci_build.V8_PGO_DIRECTORY + '/x64-rl.profile'])

    def test_each_platform_names_a_profile_the_pinned_chromium_has(self):
        checkout = ROOT / '.cache/chromium/src/chrome/build'
        if not checkout.is_dir():
            self.skipTest('no Chromium checkout')
        build_gn = (ROOT / '.cache/chromium/src/v8/BUILD.gn').read_text()
        self.assertIn('"tools/builtins-pgo/profiles/x64" + pgo_profile_suffix + ".profile"', build_gn)
        self.assertIn('host_os == "win"', build_gn)
        for name, spec in ci_build.PLATFORMS.items():
            self.assertTrue((checkout / (spec['pgo'] + '.pgo.txt')).is_file(), name)
            self.assertEqual(spec['v8_pgo'], 'x64-rl.profile' if name == 'windows' else 'x64.profile')
            self.assertTrue(ci_build.BROWSER_PROFILE.fullmatch((checkout / (spec['pgo'] + '.pgo.txt')).read_text().strip()))

    def checkout(self, temp, platform='macos', named=None, content=b'browser profile'):
        """A checkout with `platform`'s pointer file and both profiles; the profile's name carries the SHA-1 of the
        expected contents, as Chromium's do."""
        source = Path(temp) / 'src'
        spec = ci_build.PLATFORMS[platform]
        expected = ci_build.hashlib.sha1(b'browser profile').hexdigest()
        name = named or f'chrome-{spec["pgo"]}-main-1795000000-{expected}-{"e" * 40}.profdata'
        (source / 'chrome/build/pgo_profiles').mkdir(parents=True, exist_ok=True)
        (source / 'chrome/build' / (spec['pgo'] + '.pgo.txt')).write_text(name + '\n')
        (source / 'chrome/build/pgo_profiles' / name).write_bytes(content)
        (source / ci_build.V8_PGO_DIRECTORY).mkdir(parents=True, exist_ok=True)
        (source / ci_build.V8_PGO_DIRECTORY / spec['v8_pgo']).write_bytes(b'builtins profile')
        return source, name

    def test_the_pinned_chromiums_profile_names_carry_their_digest(self):
        for name, digest in (
                ('chrome-mac-arm-main-1795024778-315295bd4fde03e660f8a31981d3ec4dc7fe34fc-30cf1819acc619bc96be4a6e636b8693e9a5b035', '315295bd4fde03e660f8a31981d3ec4dc7fe34fc'),
                ('chrome-win64-main-1795003090-2c45f3fcb7e7f5cc4fa0c98299cb50bfa37d2e5e-983dc89a5141684dcbe3e9fd3ff9f71801e58abf', '2c45f3fcb7e7f5cc4fa0c98299cb50bfa37d2e5e'),
                ('chrome-linux-main-1795024778-fc23d33ae96221fb3b7935da692d949d0b9678ea-30cf1819acc619bc96be4a6e636b8693e9a5b035', 'fc23d33ae96221fb3b7935da692d949d0b9678ea')):
            self.assertEqual(ci_build.BROWSER_PROFILE.fullmatch(name + '.profdata')[1], digest)

    def test_profiles_are_checked_by_digest(self):
        for platform in ci_build.PLATFORMS:
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as temp:
                source, name = self.checkout(temp, platform)
                v8 = f'{ci_build.V8_PGO_DIRECTORY}/{ci_build.PLATFORMS[platform]["v8_pgo"]}'
                self.assertEqual(ci_build.pgo_digests(platform, source), {
                    'chrome/build/pgo_profiles/' + name: ci_build.hashlib.sha256(b'browser profile').hexdigest(),
                    v8: ci_build.hashlib.sha256(b'builtins profile').hexdigest()})
                for content in (b'browser profilX', b'browser prof', b''):
                    self.checkout(temp, platform, content=content)
                    with self.assertRaisesRegex(ci_build.BuildError, 'SHA-1'):
                        ci_build.pgo_digests(platform, source)
                (source / v8).unlink()
                with self.assertRaisesRegex(ci_build.BuildError, 'missing'):
                    ci_build.pgo_digests(platform, source)

    def test_a_profile_name_without_a_digest_is_refused(self):
        for named in ('chrome-mac-arm-1.profdata', 'chrome-mac-arm-main-1-' + 'a' * 39 + '-' + 'b' * 40 + '.profdata'):
            with self.subTest(named=named), tempfile.TemporaryDirectory() as temp:
                source, _ = self.checkout(temp, named=named)
                with self.assertRaisesRegex(ci_build.BuildError, 'cannot be checked'):
                    ci_build.pgo_digests('macos', source)

    def test_checkout_checks_what_the_hooks_downloaded(self):
        revision = ci_build.load_pin()['revision']
        for content, refused in ((b'browser profile', False), (b'something else', True)):
            with self.subTest(refused=refused), tempfile.TemporaryDirectory() as temp:
                source, _ = self.checkout(temp, content=content)
                with patch.object(ci_build, 'SOURCE', source), patch.object(ci_build, 'CACHE', Path(temp)), \
                        patch.object(ci_build, 'CHECKOUT', Path(temp) / 'checkout'), \
                        patch.object(ci_build, 'require_runner'), patch.object(ci_build, 'build_env', return_value={}), \
                        patch.object(ci_build, 'ensure_depot_tools'), patch.object(ci_build, 'run') as ran, \
                        patch.object(ci_build, 'output', return_value=revision), \
                        patch.object(ci_build.host, 'system', return_value='Darwin'), \
                        patch('sys.stdout', new_callable=io.StringIO):
                    if refused:
                        with self.assertRaisesRegex(ci_build.BuildError, 'SHA-1'):
                            ci_build.command_checkout(ci_build.argparse.Namespace(platform='macos'))
                    else:
                        ci_build.command_checkout(ci_build.argparse.Namespace(platform='macos'))
                self.assertEqual(ran.call_args_list[-1].args[0][1], 'runhooks')  # checked after the hooks fetched them

    def test_a_later_stage_needs_the_same_profiles(self):
        with tempfile.TemporaryDirectory() as temp:
            source, _ = self.checkout(temp)
            out, archive = Path(temp) / 'out', Path(temp) / 'state.tar'
            out.mkdir()
            (out / 'build.ninja').write_text('rule cc\n')
            args = ci_build.argparse.Namespace(platform='macos', release=False)
            with patch.object(ci_build, 'SOURCE', source), patch.object(ci_build, 'output', return_value='c' * 40):
                ci_build.pack_state(out, archive, ci_build.current_manifest(args, 1))
                (source / ci_build.V8_PGO_DIRECTORY / 'x64.profile').write_bytes(b'regenerated since the last stage')
                with self.assertRaisesRegex(ci_build.BuildError, 'pgoSha256 differ'):
                    ci_build.unpack_state(archive, Path(temp) / 'fresh', ci_build.current_manifest(args, 1))


class SourceTimes(unittest.TestCase):
    def test_files_and_links_get_the_fixed_time_except_out_and_git(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'a/b').mkdir(parents=True)
            (root / 'a/b/file.cc').write_text('x')
            (root / 'top.gn').write_text('y')
            (root / '.git').mkdir()
            (root / '.git/HEAD').write_text('z')
            (root / 'out/Release').mkdir(parents=True)
            (root / 'out/Release/obj.o').write_text('o')
            if LINKS:
                os.symlink('top.gn', root / 'link.gn')
            count = ci_build.normalize_times(root, exclude=[root / 'out'])
            self.assertEqual(count, 3 if LINKS and os.utime in os.supports_follow_symlinks else 2)
            for name in ('a/b/file.cc', 'top.gn'):
                self.assertEqual(os.stat(root / name).st_mtime, ci_build.SOURCE_TIME)
            self.assertNotEqual(os.stat(root / '.git/HEAD').st_mtime, ci_build.SOURCE_TIME)
            self.assertNotEqual(os.stat(root / 'out/Release/obj.o').st_mtime, ci_build.SOURCE_TIME)


# The Xcode the stage builds with (free-disk selects it): the one the archive's SDK links may lead into.
DEVELOPER = Path('/Applications/Xcode.app/Contents/Developer')
PLATFORM_LINK = str(DEVELOPER / 'Platforms/MacOSX.platform')


class StateArchive(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.out = self.root / 'src/out/Release'
        (self.out / 'obj/base').mkdir(parents=True)
        (self.out / 'Crescent Browser.app/Contents/Frameworks/F.framework/Versions/1').mkdir(parents=True)
        self.files = {'build.ninja': b'rule cc\n', '.ninja_log': b'# ninja log v6\n', 'obj/base/a.o': b'\0' * 1000,
                      'args.gn': b'is_official_build = true\n'}
        self.times = {}
        for i, (name, data) in enumerate(self.files.items()):
            path = self.out / name
            path.write_bytes(data)
            ns = 1_732_000_000_123_456_789 + i * 1_000_001_000
            os.utime(path, ns=(ns, ns))
            self.times[name] = path.stat().st_mtime_ns  # what this file system kept: NTFS counts in 100 ns
        if LINKS:
            os.symlink('1', self.out / 'Crescent Browser.app/Contents/Frameworks/F.framework/Versions/Current')
            os.symlink('../../../../args.gn', self.out / 'Crescent Browser.app/Contents/Frameworks/F.framework/link-to-file')
        (self.out / 'empty').mkdir()
        self.manifest = ci_build.state_manifest('linux', 2, False, 'args', 'r' * 40, 'c' * 40)
        self.file = self.root / 'state/chromium-state.tar'

    def tearDown(self):
        self.temp.cleanup()

    def restored(self):
        return self.root / 'fresh/src/out/Release'

    # Python 3.12, and the security releases before it, can filter what an archive extracts; without that nothing is.
    FILTERS = unittest.skipUnless(hasattr(tarfile, 'tar_filter'), 'this Python has no archive filters: nothing is restored')

    def climbing_archive(self):
        """A stage archive for this build with an entry that climbs out of the folder it is restored into."""
        self.file.parent.mkdir(parents=True)
        with tarfile.open(self.file, 'w', format=tarfile.PAX_FORMAT) as tar:
            for name, data in ((ci_build.STATE_MANIFEST, json.dumps(self.manifest, sort_keys=True).encode()),
                               ('out/ok', b'ok'), ('out/../../escaped', b'outside')):
                info = tarfile.TarInfo(name)
                info.size, info.pax_headers = len(data), {'mtime': '1000.000000000'}
                tar.addfile(info, io.BytesIO(data))

    def test_a_python_that_cannot_filter_an_archive_restores_nothing(self):
        self.climbing_archive()
        unfiltered = SimpleNamespace(**{name: getattr(tarfile, name) for name in dir(tarfile)
                                        if name not in ('tar_filter', 'data_filter')})
        with patch.object(ci_build, 'tarfile', unfiltered), \
                self.assertRaisesRegex(ci_build.BuildError, 'cannot filter'):
            ci_build.unpack_state(self.file, self.restored(), self.manifest)
        self.assertEqual(list(self.root.rglob('escaped')), [])
        self.assertFalse(self.restored().exists())

    @FILTERS
    def test_the_filter_refuses_an_entry_that_climbs_out(self):
        self.climbing_archive()
        with self.assertRaises(tarfile.TarError):
            ci_build.unpack_state(self.file, self.restored(), self.manifest)
        self.assertEqual(list(self.root.rglob('escaped')), [])

    @FILTERS
    def test_round_trip_keeps_contents_times_and_links(self):
        count = ci_build.pack_state(self.out, self.file, self.manifest, consume=True)
        self.assertEqual(count, len(self.files) + LINKS)  # and the link to a file; a link to a folder is a folder entry
        self.assertFalse((self.out / 'obj/base/a.o').exists())  # consumed: packing needs no extra disk
        self.assertEqual(ci_build.read_state_manifest(self.file), self.manifest)
        ci_build.unpack_state(self.file, self.restored(), self.manifest)
        for name, data in self.files.items():
            path = self.restored() / name
            self.assertEqual(path.read_bytes(), data)
            self.assertEqual(path.stat().st_mtime_ns, self.times[name], name)
        current = self.restored() / 'Crescent Browser.app/Contents/Frameworks/F.framework/Versions/Current'
        if LINKS:
            self.assertTrue(current.is_symlink())
            self.assertEqual(os.readlink(current), '1')
        self.assertTrue((self.restored() / 'empty').is_dir())

    @FILTERS
    @unittest.skipUnless(os.name != 'nt' and (os.environ.get('NINJA') or shutil.which('ninja')), 'no Ninja here')
    def test_a_restored_build_has_nothing_left_to_do(self):
        ninja = os.environ.get('NINJA') or shutil.which('ninja')
        header = self.root / 'header.h'
        header.write_text('x')
        os.utime(header, (ci_build.SOURCE_TIME, ci_build.SOURCE_TIME))
        out = self.root / 'build/out/Release'
        out.mkdir(parents=True)
        # Compile edges whose headers Ninja records (deps = gcc), as nearly every compile in Chromium does. A shell command
        # stands in for the compiler.
        lines = ['rule cc', f'  command = touch $out && echo "$out: {header}" > $out.d', '  deps = gcc', '  depfile = $out.d']
        lines += [f'build obj/f{i}.o: cc {header}' for i in range(60)]
        (out / 'build.ninja').write_text('\n'.join(lines) + '\n')
        os.utime(out / 'build.ninja', (ci_build.SOURCE_TIME, ci_build.SOURCE_TIME))
        subprocess.run([ninja, '-C', str(out)], check=True, capture_output=True)
        ci_build.pack_state(out, self.file, self.manifest)
        shutil.rmtree(out)
        ci_build.unpack_state(self.file, out, self.manifest)
        dry = subprocess.run([ninja, '-C', str(out), '-n'], check=True, capture_output=True, text=True).stdout
        self.assertIn('no work to do', dry)

    def test_a_different_build_is_refused(self):
        ci_build.pack_state(self.out, self.file, self.manifest)
        for key, value in (('platform', 'macos'), ('stage', 3), ('release', True), ('argsSha256', 'x'),
                           ('sourceCommit', 'd' * 40), ('chromiumRevision', 's' * 40)):
            with self.subTest(key=key), self.assertRaises(ci_build.BuildError):
                ci_build.unpack_state(self.file, self.restored(), dict(self.manifest, **{key: value}))
        self.assertFalse(self.restored().exists())

    def test_restores_only_into_an_empty_folder(self):
        ci_build.pack_state(self.out, self.file, self.manifest)
        self.restored().mkdir(parents=True)
        (self.restored() / 'stale.o').write_text('x')
        with self.assertRaises(ci_build.BuildError):
            ci_build.unpack_state(self.file, self.restored(), self.manifest)

    @FILTERS
    @unittest.skipUnless(LINKS, 'cannot make symbolic links here')
    def test_the_sdk_links_are_kept_and_other_escaping_links_refused(self):
        (self.out / 'sdk/xcode_links').mkdir(parents=True)
        os.symlink(PLATFORM_LINK, self.out / 'sdk/xcode_links/MacOSX.platform')
        ci_build.pack_state(self.out, self.file, self.manifest)
        ci_build.unpack_state(self.file, self.restored(), self.manifest, DEVELOPER)
        self.assertTrue((self.restored() / 'sdk/xcode_links/MacOSX.platform').is_symlink())
        bad = [('obj/evil', '/etc/passwd'), ('sdk/xcode_links/Other', '/Users/someone'), ('obj/up', '../../../src/chrome'),
               ('sdk/xcode_links/Up', '/Applications/../etc'), ('obj/win', 'C:/Windows/System32/evil.dll'),
               ('obj/win2', 'C:\\Windows\\System32\\evil.dll'), ('obj/win3', '..\\..\\..\\..\\Windows\\Temp\\x'),
               ('obj/win4', '\\\\server\\share\\x'), ('sdk/xcode_links/Drive', 'c:/Applications/x')]
        for name, target in bad:
            with self.subTest(name=name):
                member = tarfile.TarInfo('out/' + name)
                member.type, member.linkname = tarfile.SYMTYPE, target
                with self.assertRaises(ci_build.BuildError):
                    ci_build.check_link(member, DEVELOPER)
        inside = tarfile.TarInfo('out/obj/a/link')
        inside.type, inside.linkname = tarfile.SYMTYPE, '..\\b\\c.o'
        ci_build.check_link(inside)  # a relative Windows link that stays inside out/
        # The whole restore refuses such an archive, not only the check.
        member = tarfile.TarInfo('out/obj/evil')
        member.type, member.linkname = tarfile.SYMTYPE, 'C:/Windows/System32/evil.dll'
        data = json.dumps(self.manifest, sort_keys=True).encode()
        with tarfile.open(self.file, 'w') as tar:
            info = tarfile.TarInfo(ci_build.STATE_MANIFEST)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
            tar.addfile(member)
        with self.assertRaises(ci_build.BuildError):
            ci_build.unpack_state(self.file, self.root / 'other/out/Release', self.manifest)
        hard = tarfile.TarInfo('out/obj/hard')
        hard.type, hard.linkname = tarfile.LNKTYPE, 'src/chrome/browser.cc'
        with self.assertRaises(ci_build.BuildError):
            ci_build.check_link(hard)

    def sdk_archive(self, links):
        """A stage archive for this build holding symbolic links `links` {name under out/: target}, packed as a stage packs one."""
        out = self.root / 'sdk-links/Release'
        (out / 'sdk/xcode_links').mkdir(parents=True)
        for name, target in links.items():
            link = out / name
            link.parent.mkdir(parents=True, exist_ok=True)
            os.symlink(target, link)
        ci_build.pack_state(out, self.file, self.manifest)

    SDK_NAMES = {'MacOSX.platform': 'Platforms/MacOSX.platform',
                 'MacOSX27.2.sdk': 'Platforms/MacOSX.platform/Developer/SDKs/MacOSX27.2.sdk',
                 'MacOSX.sdk': 'Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk',
                 'XcodeDefault.xctoolchain': 'Toolchains/XcodeDefault.xctoolchain'}

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_the_three_links_gn_makes_into_the_selected_xcode_are_restored(self):
        self.sdk_archive({f'sdk/xcode_links/{name}': f'{DEVELOPER}/{place}' for name, place in self.SDK_NAMES.items()})
        ci_build.unpack_state(self.file, self.restored(), self.manifest, DEVELOPER)
        for name, place in self.SDK_NAMES.items():
            self.assertEqual(os.readlink(self.restored() / 'sdk/xcode_links' / name), f'{DEVELOPER}/{place}')

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_an_absolute_link_that_is_not_one_of_those_is_refused_by_the_check_and_by_the_walk(self):
        other = Path('/Applications/Xcode-26.app/Contents/Developer')
        refused = {
            'another folder under /Applications': ('sdk/xcode_links/MacOSX.platform', '/Applications/Safari.app/Contents'),
            'a file under /Applications': ('sdk/xcode_links/MacOSX.platform', '/Applications/Utilities/Terminal.app'),
            'the Xcode folder itself': ('sdk/xcode_links/MacOSX.platform', str(DEVELOPER)),
            'another Xcode': ('sdk/xcode_links/MacOSX.platform', f'{other}/Platforms/MacOSX.platform'),
            'the selected Xcode, another place': ('sdk/xcode_links/MacOSX.platform', f'{DEVELOPER}/Platforms/iPhoneOS.platform'),
            'the selected Xcode, a way out': ('sdk/xcode_links/MacOSX.platform', f'{DEVELOPER}/Platforms/../../../../etc'),
            'the selected Xcode, a tool': ('sdk/xcode_links/MacOSX.platform', f'{DEVELOPER}/usr/bin/xcodebuild'),
            'a name GN does not make': ('sdk/xcode_links/Other', f'{DEVELOPER}/Platforms/MacOSX.platform'),
            'a name with a path in it': ('sdk/xcode_links/MacOSX27.2.sdk.evil', f'{DEVELOPER}/Platforms/MacOSX.platform'),
            'a name paired with another name\'s place': ('sdk/xcode_links/MacOSX.platform', f'{DEVELOPER}/Toolchains/XcodeDefault.xctoolchain'),
            'the SDK of another platform': ('sdk/xcode_links/MacOSX.sdk', f'{DEVELOPER}/Platforms/iPhoneOS.platform/Developer/SDKs/iPhoneOS.sdk'),
            'a link made elsewhere': ('obj/MacOSX.platform', PLATFORM_LINK),
            'a link one folder up': ('sdk/MacOSX.platform', PLATFORM_LINK),
            'a link one folder down': ('sdk/xcode_links/more/MacOSX.platform', PLATFORM_LINK),
        }
        for label, (name, target) in refused.items():
            with self.subTest(label):
                member = tarfile.TarInfo('out/' + name)
                member.type, member.linkname = tarfile.SYMTYPE, target
                with self.assertRaisesRegex(ci_build.BuildError, 'absolute path'):
                    ci_build.check_link(member, DEVELOPER)
                # The walk of the restored folder judges the same, apart from the archive's own text.
                root = self.root / 'walk' / label.replace(' ', '-').replace("'", '')
                (root / 'sdk/xcode_links/more').mkdir(parents=True)
                (root / 'obj').mkdir()
                os.symlink(target, root / name)
                with self.assertRaisesRegex(ci_build.BuildError, 'outside the output folder'):
                    ci_build.check_restored_links(root, DEVELOPER)
        # and the one right link passes both
        member = tarfile.TarInfo('out/sdk/xcode_links/MacOSX.platform')
        member.type, member.linkname = tarfile.SYMTYPE, PLATFORM_LINK
        ci_build.check_link(member, DEVELOPER)
        root = self.root / 'walk/right'
        (root / 'sdk/xcode_links').mkdir(parents=True)
        os.symlink(PLATFORM_LINK, root / 'sdk/xcode_links/MacOSX.platform')
        ci_build.check_restored_links(root, DEVELOPER)

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_the_whole_restore_refuses_a_link_into_another_xcode_or_with_no_xcode_selected(self):
        self.sdk_archive({'sdk/xcode_links/MacOSX.platform': PLATFORM_LINK})
        for label, developer in (('another Xcode', Path('/Applications/Xcode-26.app/Contents/Developer')),
                                 ('no Xcode selected (another platform)', None)):
            with self.subTest(label):
                out = self.root / 'to' / label.split()[0]
                with self.assertRaisesRegex(ci_build.BuildError, 'absolute path'):
                    ci_build.unpack_state(self.file, out, self.manifest, developer)
                self.assertFalse(os.path.lexists(out))
        ci_build.unpack_state(self.file, self.root / 'to/right', self.manifest, DEVELOPER)

    def test_the_stage_command_restores_with_the_xcode_free_disk_selected(self):
        calls = []
        args = SimpleNamespace(platform='macos', file='archive.tar', stage=1)
        with patch.object(ci_build, 'require_runner'), patch.object(ci_build, 'current_manifest', return_value={'m': 1}), \
                patch.object(ci_build, 'select_xcode', return_value=DEVELOPER), \
                patch.object(ci_build, 'unpack_state', side_effect=lambda *a: calls.append(a) or 3), \
                patch.object(ci_build, 'free_gib', return_value=1.0), patch.object(ci_build, 'log'), \
                patch.object(ci_build.Path, 'unlink'):
            ci_build.command_unpack_state(args)
            args.platform = 'linux'
            ci_build.command_unpack_state(args)
        self.assertEqual([call[-1] for call in calls], [DEVELOPER, None])

    def archive(self, entries):
        """A stage archive for this build holding `entries` in order: (name under out/, kind[, link target])."""
        self.file.parent.mkdir(parents=True, exist_ok=True)
        data = json.dumps(self.manifest, sort_keys=True).encode()
        kinds = {'dir': tarfile.DIRTYPE, 'file': tarfile.REGTYPE, 'link': tarfile.SYMTYPE, 'hard': tarfile.LNKTYPE}
        with tarfile.open(self.file, 'w', format=tarfile.PAX_FORMAT) as tar:
            info = tarfile.TarInfo(ci_build.STATE_MANIFEST)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
            for name, kind, *target in entries:
                member = tarfile.TarInfo(name)
                member.type, member.pax_headers = kinds[kind], {'mtime': '1000.000000000'}
                member.mode = 0o755 if kind == 'dir' else 0o644
                if kind == 'file':
                    member.size = 4
                    tar.addfile(member, io.BytesIO(b'data'))
                else:
                    member.linkname = target[0] if target else ''
                    tar.addfile(member)

    def assert_restore_refused(self, out=None):
        """The restore fails and leaves neither an output folder nor a half-restored one."""
        out = out or self.restored()
        with self.assertRaises(ci_build.BuildError) as refused:
            ci_build.unpack_state(self.file, out, self.manifest, DEVELOPER)
        self.assertFalse(os.path.lexists(out), 'the output folder was restored')
        self.assertFalse(os.path.lexists(out.parent / ('.' + out.name + '.restoring')), 'the half-restored folder stayed')
        return str(refused.exception)

    # Links that each look harmless as text: one on the way points higher up than its name suggests, so a later `..`
    # starts from there. The folder is packed as a stage packs it.
    CHAINS = {
        'a link to the folder itself': {'b': '.', 'a': 'b/b/b/../../../escaped'},
        'a link made after the one that uses it': {'obj/z': '..', 'obj/a': 'z/../escaped'},
        'a chain of three': {'obj/one': 'two', 'obj/two': '..', 'obj/base/three': '../one/../../escaped'},
        'a way through an SDK link': {'sdk/xcode_links/MacOSX.platform': PLATFORM_LINK,
                                      'obj/y': '../sdk/xcode_links/MacOSX.platform/../../..'},
    }

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_a_chain_of_links_cannot_leave_the_output_folder(self):
        for number, (case, links) in enumerate(self.CHAINS.items()):
            with self.subTest(case):
                out = self.root / f'chain{number}/Release'
                (out / 'obj/base').mkdir(parents=True)
                (out / 'sdk/xcode_links').mkdir(parents=True)
                for name, target in links.items():
                    os.symlink(target, out / name)
                    member = tarfile.TarInfo('out/' + name)
                    member.type, member.linkname = tarfile.SYMTYPE, target
                    ci_build.check_link(member, DEVELOPER)  # each link passes the check of its own text
                self.file = self.root / f'chain{number}.tar'
                ci_build.pack_state(out, self.file, self.manifest)
                self.assertIn('outside the output folder', self.assert_restore_refused(self.root / f'to{number}/out/Release'))

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_a_hard_link_cannot_reach_a_file_outside_through_a_link(self):
        out = self.restored()
        out.parent.mkdir(parents=True)
        victim = out.parent.parent / 'victim'  # beside the folder `out/` of the build, as the source tree is
        victim.write_bytes(b'not part of the build')
        self.archive([('out/d1', 'dir'), ('out/d1/d2', 'dir'), ('out/d1/d2/d3', 'dir'),
                      ('out/d1/d2/d3/c', 'link', '../../..'),
                      ('out/h', 'hard', 'out/d1/d2/d3/c/../../../victim')])
        self.assert_restore_refused()
        self.assertEqual(victim.stat().st_nlink, 1, 'the restore made a second name for a file outside the build')

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_a_hard_link_cannot_move_a_link_somewhere_it_points_outside(self):
        # From deep/dir, `../..` is the output folder; the same link under another name, at the top, is two above it.
        self.archive([('out/deep', 'dir'), ('out/deep/dir', 'dir'), ('out/deep/dir/up', 'link', '../..'),
                      ('out/up', 'hard', 'out/deep/dir/up')])
        self.assert_restore_refused()

    @FILTERS
    def test_the_output_folder_itself_cannot_be_a_link(self):
        self.archive([('out', 'link', 'out/sub')])
        self.assert_restore_refused()

    @FILTERS
    def test_nothing_is_restored_below_a_link(self):
        for number, entries in enumerate(([('out/obj', 'dir'), ('out/c', 'link', 'obj'), ('out/c/file', 'file')],
                                          [('out/c/file', 'file'), ('out/c', 'link', 'obj')],
                                          [('out/c', 'link', 'obj'), ('out/c/d', 'link', 'e')])):
            with self.subTest(number):
                self.file = self.root / f'below{number}.tar'
                self.archive(entries)
                self.assert_restore_refused(self.root / f'below{number}/out/Release')

    @FILTERS
    def test_a_name_that_steps_sideways_is_refused(self):
        for number, name in enumerate(('out/obj/../beside', 'out/../beside', 'out/./x', 'out//x')):
            with self.subTest(name):
                self.file = self.root / f'name{number}.tar'
                self.archive([('out/obj', 'dir'), (name, 'file')])
                self.assert_restore_refused(self.root / f'name{number}/out/Release')

    @FILTERS
    @unittest.skipIf(os.name == 'nt', 'makes symbolic links')
    def test_the_links_a_build_makes_are_still_restored(self):
        framework = self.out / 'F.framework'
        (framework / 'Versions/160.0/Resources').mkdir(parents=True)
        (framework / 'Versions/160.0/F').write_bytes(b'library')
        os.symlink('160.0', framework / 'Versions/Current')
        os.symlink('Versions/Current/Resources', framework / 'Resources')   # through another link
        os.symlink('Versions/Current/F', framework / 'F')
        os.symlink('..', framework / 'Versions/160.0/Resources/up')         # up, staying inside
        os.symlink('not-built-yet/gen', self.out / 'obj/dangling')
        (self.out / 'sdk/xcode_links').mkdir(parents=True)
        os.symlink(PLATFORM_LINK, self.out / 'sdk/xcode_links/MacOSX.platform')
        os.link(self.out / 'obj/base/a.o', self.out / 'obj/base/copy.o')    # as Chromium's copy steps do
        os.link(framework / 'Versions/160.0/F', self.out / 'F-hard')
        ci_build.pack_state(self.out, self.file, self.manifest)
        with tarfile.open(self.file) as tar:
            self.assertEqual(sum(member.islnk() for member in tar.getmembers()), 2)
        ci_build.unpack_state(self.file, self.restored(), self.manifest, DEVELOPER)
        restored = self.restored()
        self.assertEqual((restored / 'F.framework/F').read_bytes(), b'library')
        self.assertTrue((restored / 'F.framework/Resources').is_dir())
        self.assertEqual(os.readlink(restored / 'obj/dangling'), 'not-built-yet/gen')
        self.assertTrue((restored / 'sdk/xcode_links/MacOSX.platform').is_symlink())
        self.assertTrue(os.path.samefile(restored / 'obj/base/a.o', restored / 'obj/base/copy.o'))
        self.assertTrue(os.path.samefile(restored / 'F.framework/Versions/160.0/F', restored / 'F-hard'))
        for name in ('obj/base/a.o', 'obj/base/copy.o'):
            self.assertEqual((restored / name).stat().st_mtime_ns, self.times['obj/base/a.o'], name)

    def test_archive_without_manifest_or_with_outside_entries_is_refused(self):
        self.file.parent.mkdir(parents=True)
        with tarfile.open(self.file, 'w') as tar:
            tar.add(self.out / 'build.ninja', arcname='out/build.ninja')
        with self.assertRaises(ci_build.BuildError):
            ci_build.unpack_state(self.file, self.restored(), self.manifest)
        data = json.dumps(self.manifest, sort_keys=True).encode()
        with tarfile.open(self.file, 'w') as tar:
            info = tarfile.TarInfo(ci_build.STATE_MANIFEST)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
            tar.add(self.out / 'build.ninja', arcname='src/chrome/evil.cc')
        with self.assertRaises(ci_build.BuildError):
            ci_build.unpack_state(self.file, self.restored(), self.manifest)


@unittest.skipIf(os.name == 'nt', 'POSIX signals')
class RunUntil(unittest.TestCase):
    def ninja(self, code):
        return [sys.executable, '-c', code]

    def test_finished(self):
        self.assertEqual(ci_build.run_until(self.ninja('pass'), time.time() + 60, poll=0.05), 'done')

    def test_stopped_at_the_budget(self):
        code = ('import signal, sys, time\n'
                'signal.signal(signal.SIGINT, lambda *a: sys.exit(2))\n'
                'time.sleep(30)')
        started = time.time()
        self.assertEqual(ci_build.run_until(self.ninja(code), time.time() + 0.3, poll=0.05, grace=10), 'interrupted')
        self.assertLess(time.time() - started, 10)

    def test_killed_when_it_will_not_stop_and_nothing_is_handed_on(self):
        code = ('import signal, time\n'
                'signal.signal(signal.SIGINT, signal.SIG_IGN)\n'
                'time.sleep(30)')
        started = time.time()
        with self.assertRaisesRegex(ci_build.BuildError, 'killed'):
            ci_build.run_until(self.ninja(code), time.time() + 0.2, poll=0.05, grace=0.5)
        self.assertLess(time.time() - started, 10)

    def test_a_stop_that_cannot_be_sent_kills_and_raises(self):
        def cannot(process):
            raise OSError('no console')
        started = time.time()
        with self.assertRaisesRegex(ci_build.BuildError, 'Could not stop Ninja cleanly'):
            ci_build.run_until(self.ninja('import time; time.sleep(30)'), time.time() + 0.2, poll=0.05, grace=10, stop=cannot)
        self.assertLess(time.time() - started, 10)

    def test_finishing_just_as_it_is_stopped_counts_as_done(self):
        code = ('import signal, sys, time\n'
                'signal.signal(signal.SIGINT, lambda *a: sys.exit(0))\n'
                'time.sleep(30)')
        self.assertEqual(ci_build.run_until(self.ninja(code), time.time() + 0.2, poll=0.05, grace=10), 'done')

    def test_a_failure_raises(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.run_until(self.ninja('import sys; sys.exit(1)'), time.time() + 60, poll=0.05)

    def test_low_disk_stops_and_raises(self):
        code = ('import signal, sys, time\n'
                'signal.signal(signal.SIGINT, lambda *a: sys.exit(2))\n'
                'time.sleep(30)')
        with tempfile.TemporaryDirectory() as temp, self.assertRaises(ci_build.BuildError):
            ci_build.run_until(self.ninja(code), time.time() + 60, poll=0.05, grace=10, free_path=temp, floor=1 << 62)


class Xcode(unittest.TestCase):
    def make(self, root, name, version, build='17A1'):
        app = root / name
        (app / 'Contents').mkdir(parents=True, exist_ok=True)
        (app / 'Contents/version.plist').write_bytes(
            plistlib.dumps({'CFBundleShortVersionString': version, 'ProductBuildVersion': build}))
        return app

    def test_a_later_stage_needs_the_same_xcode(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            app = self.make(root, 'Xcode_27.2.app', '27.2', '17C52')
            wanted = ci_build.xcode_id(app / 'Contents/Developer')
            self.assertEqual(wanted, f'{app.as_posix()}@17C52')
            self.make(root, 'Xcode_27.3.app', '27.3', '17E10')  # a newer image: the first stage's one is still used
            self.assertEqual(ci_build.same_xcode(wanted), app / 'Contents/Developer')
            self.make(root, 'Xcode_27.2.app', '27.2', '17C99')  # the same path, another build
            with self.assertRaisesRegex(ci_build.BuildError, 'Start the release again'):
                ci_build.same_xcode(wanted)
            shutil.rmtree(app)
            with self.assertRaisesRegex(ci_build.BuildError, 'Start the release again'):
                ci_build.same_xcode(wanted)

    def test_newest_27_or_later(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {}, clear=False):
            os.environ.pop('DEVELOPER_DIR', None)
            root = Path(temp)
            self.make(root, 'Xcode_26.4.app', '26.4')
            self.make(root, 'Xcode_27.1.app', '27.1')
            newest = self.make(root, 'Xcode_27.2.app', '27.2')
            self.make(root, 'Xcode_27.10.app', '27.10')
            if LINKS:
                os.symlink(newest, root / 'Xcode.app')
            self.assertEqual(ci_build.select_xcode(root), root / 'Xcode_27.10.app/Contents/Developer')

    def test_never_a_prerelease(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {}, clear=False):
            os.environ.pop('DEVELOPER_DIR', None)
            root = Path(temp)
            self.make(root, 'Xcode_27.2.app', '27.2')
            self.make(root, 'Xcode_27.3_Release_Candidate.app', '27.3')
            self.make(root, 'Xcode_28.0_beta_2.app', '28.0')
            self.make(root, 'Xcode_28.0_RC.app', '28.0')
            self.assertEqual(ci_build.select_xcode(root), root / 'Xcode_27.2.app/Contents/Developer')
            shutil.rmtree(root / 'Xcode_27.2.app')
            with self.assertRaisesRegex(ci_build.BuildError, 'No released Xcode'):
                ci_build.select_xcode(root)

    def test_none_new_enough(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {}, clear=False):
            os.environ.pop('DEVELOPER_DIR', None)
            self.make(Path(temp), 'Xcode_26.4.app', '26.4')
            with self.assertRaises(ci_build.BuildError):
                ci_build.select_xcode(Path(temp))

    def test_developer_dir_wins(self):
        with patch.dict(os.environ, {'DEVELOPER_DIR': '/Applications/Chosen.app/Contents/Developer'}):
            self.assertEqual(ci_build.select_xcode(Path('/nonexistent')), Path('/Applications/Chosen.app/Contents/Developer'))


class SigningIdentity(unittest.TestCase):
    ONE = ('  1) 0123456789ABCDEF0123456789ABCDEF01234567 "Developer ID Application: Minyu Gao (RKS6P2346W)"\n'
           '     1 valid identities found\n')

    def test_exactly_crescents_identity(self):
        self.assertEqual(ci_build.check_identities(self.ONE, ci_build.IDENTITY), ci_build.IDENTITY)

    def test_other_or_extra_identities_are_refused(self):
        other = '  1) 89ABCDEF0123456789ABCDEF0123456789ABCDEF "Developer ID Application: Someone Else (ABCDE12345)"\n'
        development = '  1) 89ABCDEF0123456789ABCDEF0123456789ABCDEF "Apple Development: Minyu Gao (RKS6P2346W)"\n'
        for listing in ('     0 valid identities found\n', other, development, self.ONE + other.replace('1)', '2)')):
            with self.subTest(listing=listing), self.assertRaises(ci_build.BuildError):
                ci_build.check_identities(listing, ci_build.IDENTITY)

    def test_asking_for_another_identity_is_refused(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.check_identities(self.ONE, 'Developer ID Application: Someone Else (ABCDE12345)')

    def test_the_workflow_signs_with_this_identity(self):
        workflow = (ROOT / '.github/workflows/release-macos.yml').read_text()
        self.assertIn(f"SIGNING_IDENTITY: '{ci_build.IDENTITY}'", workflow)
        self.assertIn('ci_build.py check-identity', workflow)


class Product(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.out = self.root / 'out'
        self.out.mkdir()
        (self.out / 'args.gn').write_text('is_official_build = true\n')
        self.dest = self.root / 'product'

    def tearDown(self):
        self.temp.cleanup()

    def app(self, identifier):
        contents = self.out / 'Crescent Browser.app/Contents'
        (contents / 'Frameworks/F.framework/Versions/157.0.8103.51').mkdir(parents=True)
        if LINKS:
            os.symlink('157.0.8103.51', contents / 'Frameworks/F.framework/Versions/Current')
        (contents / 'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': identifier,
                                                              'CFBundleShortVersionString': '157.0.8103.51'}))

    def test_macos_release_gets_its_version(self):
        self.app(ci_build.PRODUCTION_ID)
        names = ci_build.collect_product('macos', self.out, self.dest, version='0.1.0', info={'release': True})
        self.assertEqual(names, ['args.gn', 'build.json', 'crescent-macos-arm64-app.tar'])
        with tarfile.open(self.dest / 'crescent-macos-arm64-app.tar') as tar:
            info = plistlib.loads(tar.extractfile('Crescent Browser.app/Contents/Info.plist').read())
            self.assertEqual(info['CFBundleShortVersionString'], '0.1.0')
            if LINKS:
                self.assertTrue(tar.getmember('Crescent Browser.app/Contents/Frameworks/F.framework/Versions/Current').issym())

    def test_macos_release_gets_its_update_build(self):
        self.app(ci_build.PRODUCTION_ID)
        ci_build.collect_product('macos', self.out, self.dest, version='0.1.2', info={'release': True}, update_build=7)
        with tarfile.open(self.dest / 'crescent-macos-arm64-app.tar') as tar:
            info = plistlib.loads(tar.extractfile('Crescent Browser.app/Contents/Info.plist').read())
        self.assertEqual(info['CrescentUpdateBuild'], 7)
        self.assertIs(type(info['CrescentUpdateBuild']), int)
        for bad in (0, -1, True, '7', 1.5):
            with self.assertRaises(ci_build.BuildError):
                ci_build.set_app_version(self.out / 'Crescent Browser.app', '0.1.2', bad)

    def test_a_build_without_an_update_build_writes_none(self):
        self.app(ci_build.PRODUCTION_ID)
        ci_build.set_app_version(self.out / 'Crescent Browser.app', '0.1.2')
        info = plistlib.loads((self.out / 'Crescent Browser.app/Contents/Info.plist').read_bytes())
        self.assertNotIn('CrescentUpdateBuild', info)

    def test_only_a_production_app_gets_a_release_version(self):
        self.app(ci_build.DEVELOPMENT_ID)
        with self.assertRaises(ci_build.BuildError):
            ci_build.collect_product('macos', self.out, self.dest, version='0.1.0')
        with self.assertRaises(ci_build.BuildError):
            ci_build.set_app_version(self.out / 'Crescent Browser.app', '0.1')

    def test_macos_test_build_keeps_the_chromium_version(self):
        self.app(ci_build.DEVELOPMENT_ID)
        ci_build.collect_product('macos', self.out, self.dest)
        with tarfile.open(self.dest / 'crescent-macos-arm64-app.tar') as tar:
            info = plistlib.loads(tar.extractfile('Crescent Browser.app/Contents/Info.plist').read())
        self.assertEqual(info['CFBundleShortVersionString'], '157.0.8103.51')

    def test_windows_installer(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.collect_product('windows', self.out, self.dest)
        (self.out / 'mini_installer.exe').write_bytes(b'MZ')
        self.assertIn('mini_installer.exe', ci_build.collect_product('windows', self.out, self.dest))

    def test_linux_files(self):
        with self.assertRaises(ci_build.BuildError):
            ci_build.collect_product('linux', self.out, self.dest)
        for name in ci_build.LINUX_REQUIRED:
            if name == 'locales':
                (self.out / name).mkdir()
                (self.out / name / 'en-US.pak').write_text('l')
            else:
                (self.out / name).write_text(name)
        (self.out / 'libEGL.so').write_text('egl')
        (self.out / 'chrome-sandbox').write_text('setuid helper, never shipped in an AppImage')
        source = self.root / 'src'
        (source / Path(ci_build.LINUX_ICON).parent).mkdir(parents=True)
        (source / ci_build.LINUX_ICON).write_bytes(b'png')
        ci_build.collect_product('linux', self.out, self.dest, source)
        with tarfile.open(self.dest / 'crescent-linux-x64-files.tar') as tar:
            names = set(tar.getnames())
        self.assertIn('files/chrome', names)
        self.assertIn('files/locales/en-US.pak', names)
        self.assertIn('files/libEGL.so', names)
        self.assertIn('crescent-browser.png', names)
        self.assertNotIn('files/chrome-sandbox', names)
        self.assertNotIn('files/crescent-version', names)
        # A release writes its version next to the program, where the browser reads it.
        ci_build.collect_product('linux', self.out, self.dest, source, version='0.2.1')
        with tarfile.open(self.dest / 'crescent-linux-x64-files.tar') as tar:
            self.assertEqual(tar.extractfile('files/crescent-version').read(), b'0.2.1')
        with self.assertRaises(ci_build.BuildError):
            ci_build.collect_product('linux', self.out, self.dest, source, version='0.2')


class Refusals(unittest.TestCase):
    HOSTED = {'GITHUB_ACTIONS': 'true', 'RUNNER_ENVIRONMENT': 'github-hosted'}

    def test_machine_changing_steps_need_a_runner(self):
        with patch.dict(os.environ, {**self.HOSTED, 'GITHUB_ACTIONS': ''}):
            with self.assertRaises(ci_build.BuildError):
                ci_build.require_runner('linux', system='Linux')
        with patch.dict(os.environ, self.HOSTED):
            ci_build.require_runner('linux', system='Linux')
            with self.assertRaises(ci_build.BuildError):
                ci_build.require_runner('windows', system='Linux')  # no cross builds

    def test_only_a_github_hosted_runner_will_do(self):
        for value in ('self-hosted', '', 'GitHub-Hosted', 'github-hosted ', None):
            with self.subTest(value=value), patch.dict(os.environ, self.HOSTED):
                if value is None:
                    del os.environ['RUNNER_ENVIRONMENT']  # a runner too old to say
                else:
                    os.environ['RUNNER_ENVIRONMENT'] = value
                with self.assertRaisesRegex(ci_build.BuildError, 'GitHub-hosted'):
                    ci_build.require_runner('linux', system='Linux')

    def test_a_blacksmith_runner_is_known_by_its_label(self):
        blacksmith = {**self.HOSTED, 'RUNNER_ENVIRONMENT': 'self-hosted', 'CRESCENT_RUNNER_LABEL': 'blacksmith-32vcpu-ubuntu-2404'}
        with patch.dict(os.environ, blacksmith):
            ci_build.require_runner('linux', system='Linux')
        for change in ({'CRESCENT_RUNNER_LABEL': 'self-hosted'}, {'CRESCENT_RUNNER_LABEL': 'my-blacksmith-box'},
                       {'RUNNER_ENVIRONMENT': ''}, {'GITHUB_ACTIONS': ''}):
            with self.subTest(change=change), patch.dict(os.environ, {**blacksmith, **change}):
                with self.assertRaises(ci_build.BuildError):
                    ci_build.require_runner('linux', system='Linux')

    def free_disk(self, platform, environment, temp):
        """`free-disk` with every way of starting a process replaced by a mock: nothing is run or deleted. Returns the
        exit status and the mock."""
        unused = Path(temp) / 'preinstalled'
        unused.mkdir(exist_ok=True)
        processes = MagicMock()
        processes.run.return_value.returncode = 0
        developer = Path(temp) / 'Xcode.app/Contents/Developer'
        system = ci_build.PLATFORMS[platform]['system']
        with patch.dict(os.environ, environment), patch.object(ci_build, 'subprocess', processes), \
                patch.object(ci_build, 'CLEANUP', {platform: [str(unused)]}), \
                patch.object(ci_build, 'CACHE', Path(temp) / '.cache'), \
                patch.object(ci_build.host, 'system', return_value=system), \
                patch.object(ci_build, 'free_gib', return_value=500.0), \
                patch.object(ci_build.os, 'sysconf', return_value=1 << 20, create=True), \
                patch.object(ci_build, 'select_xcode', return_value=developer), \
                patch.object(ci_build, 'xcode_id', return_value='Xcode@1'), \
                patch.object(Path, 'glob', return_value=[]), \
                patch('sys.stdout', new_callable=io.StringIO), patch('sys.stderr', new_callable=io.StringIO):
            for name in ('GITHUB_OUTPUT', 'GITHUB_ENV'):
                os.environ.pop(name, None)
            code = ci_build.main(['free-disk', '--platform', platform, '--need-gib', '1'])
        self.assertTrue(unused.is_dir())
        return code, processes

    def test_a_self_hosted_runner_loses_nothing(self):
        for platform in ci_build.PLATFORMS:
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as temp:
                code, processes = self.free_disk(platform, {**self.HOSTED, 'RUNNER_ENVIRONMENT': 'self-hosted'}, temp)
                self.assertEqual(code, 1)
                self.assertEqual(processes.mock_calls, [])
                self.assertFalse((Path(temp) / '.cache').exists())

    def test_a_github_hosted_runner_still_makes_room(self):
        for platform in ('linux', 'macos'):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as temp:
                (Path(temp) / '.cache').mkdir()  # already there, so nothing links it to a second disk
                code, processes = self.free_disk(platform, self.HOSTED, temp)
                self.assertEqual(code, 0)
                commands = [call.args[0] for call in processes.run.call_args_list]
                self.assertTrue([c for c in commands if 'rm' in c and c[-1].endswith('preinstalled')], commands)

    def test_commands_refuse_here(self):
        # Even if a command did not refuse, it could not start a process, and its folders are throwaway ones.
        processes = MagicMock()
        with tempfile.TemporaryDirectory() as temp, patch.object(ci_build, 'subprocess', processes), \
                patch.multiple(ci_build, CACHE=Path(temp) / 'c', CHECKOUT=Path(temp) / 'k', SOURCE=Path(temp) / 's',
                               DEPOT=Path(temp) / 'd'), patch('sys.stderr', new_callable=io.StringIO) as stderr:
            for environment in ({'GITHUB_ACTIONS': ''}, {**self.HOSTED, 'RUNNER_ENVIRONMENT': 'self-hosted'}):
                for argv in (['free-disk', '--platform', 'linux'], ['checkout', '--platform', 'macos'],
                             ['prepare', '--platform', 'macos'], ['build', '--platform', 'linux', '--stop-at', '0'],
                             ['product', '--platform', 'windows', '--out-dir', 'x']):
                    with self.subTest(argv=argv, environment=environment), patch.dict(os.environ, environment):
                        self.assertEqual(ci_build.main(argv), 1)
            self.assertIn('GitHub Actions', stderr.getvalue())
            self.assertEqual(processes.mock_calls, [])

    def test_args_command_prints_the_settings(self):
        with patch('sys.stdout', new_callable=io.StringIO) as stdout:
            self.assertEqual(ci_build.main(['args', '--platform', 'windows']), 0)
        self.assertIn('target_cpu = "x64"', stdout.getvalue())

    def test_gclient_fetches_the_pgo_profiles(self):
        spec = ci_build.gclient_spec({'repository': 'https://chromium.googlesource.com/chromium/src.git'})
        namespace = {}
        exec(spec, namespace)  # the .gclient file is Python
        self.assertTrue(namespace['solutions'][0]['custom_vars']['checkout_pgo_profiles'])
        self.assertFalse(namespace['solutions'][0]['managed'])

    def test_pin(self):
        pin = ci_build.load_pin()
        self.assertRegex(pin['revision'], r'^[0-9a-f]{40}$')


if __name__ == '__main__':
    unittest.main()
