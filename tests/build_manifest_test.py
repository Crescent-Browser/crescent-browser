"""Regression tests use synthetic source and artifacts, never browser Profiles."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from chromium_build_manifest import (MANIFEST, args_file, artifact_hashes, build_lock,
                                     capture_inputs, complete_build, verified_build,
                                     check_small_incremental_plan,
                                     incremental_plan_environment)

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == 'nt'
# The smallest output folder a build manifest accepts on this system: {name under out/Crescent: contents}.
ARTIFACTS = ({'chrome.exe': 'binary', 'component.dll': 'library', 'resources.pak': 'pak', 'locales/en-US.pak': 'locale'}
             if WINDOWS else {'Crescent Browser.app/Contents/MacOS/Crescent Browser': 'binary', 'component.dylib': 'library'})


class BuildManifestTests(unittest.TestCase):
    def test_incremental_plan_environment_overrides_user_format(self):
        inherited = {'PATH': '/usr/bin', 'NINJA_STATUS': '[%f/%u] '}
        fixed = incremental_plan_environment(inherited)
        self.assertEqual('[%f/%t] ', fixed['NINJA_STATUS'])
        self.assertEqual('/usr/bin', fixed['PATH'])
        self.assertEqual('[%f/%u] ', inherited['NINJA_STATUS'])

    def test_real_ninja_rejects_large_plan_with_custom_status(self):
        ninja = ROOT / ('.cache/chromium/src/third_party/ninja/ninja' + ('.exe' if WINDOWS else ''))
        if not ninja.is_file():
            self.skipTest('Pinned Ninja not installed')
        plan = self.root / 'ninja-fixture'
        plan.mkdir()
        (plan / 'build.ninja').write_text(newline='\n', data='rule fixture\n  command = unused-dry-run-command\n' +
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
        self.git('config', 'core.autocrlf', 'false')  # Git for Windows' default would rewrite the fixture's line endings
        self.write('src/browser.cc', 'upstream\n')
        self.git('add', 'browser.cc')
        self.git('-c', 'user.name=Crescent Test', '-c', 'user.email=test@example.invalid',
                 'commit', '-qm', 'Synthetic source')
        (self.root / 'tools').mkdir()
        pin = {'revision': self.git('rev-parse', 'HEAD').strip()}
        self.write('tools/chromium-target.json', json.dumps(pin))
        self.settings = args_file(self.root).relative_to(self.root).as_posix()
        self.write(self.settings, 'is_component_build=true\n')
        self.write('src/out/Crescent/args.gn', 'is_component_build=true\n')
        self.write('src/browser.cc', 'Crescent\n')
        self.write('chromium/patches/0001-test.patch', self.git('diff'))
        self.write('chromium/crescent/BUILD.gn', '# test adapter\n')
        self.write('src/crescent/BUILD.gn', '# test adapter\n')
        for name in ('model.h', 'model.cc', 'arc_import_impl.h', 'arc_import_result.h'):
            self.write('native/core/' + name, '// test\n')
            self.write('src/crescent/native/core/' + name, '// test\n')
        # The onboarding page's engine is owned in design/ and staged under onboarding/.
        self.write('design/prism-engine.js', '// test\n')
        self.write('src/crescent/onboarding/prism-engine.js', '// test\n')
        # The import smokes' made-up fixtures are staged too.
        for name in ('arc-sidebar.json', 'import/chrome-snapshot.json'):
            self.write(f'fixtures/{name}', '{}\n')
            self.write(f'src/crescent/testdata/fixtures/{name}', '{}\n')
        for name in ('field-guide.webp', 'tour-poster.jpg', 'travel-pin.webp', 'welcome-tour.mp4'):
            self.write(f'design/onboarding/{name}', 'fixture')
            self.write(f'src/crescent/onboarding/{name}', 'fixture')
        for theme in ('Pixel', 'Aurora'):
            asset = f'Icon{theme}Preview'
            self.write(f'ios/CrescentMobile/Resources/Assets.xcassets/{asset}.imageset/{asset}.png', theme)
            self.write(f'src/crescent/onboarding/{theme.lower()}.png', theme)
        for name, text in ARTIFACTS.items():
            self.write('src/out/Crescent/' + name, text)
        self.inputs = capture_inputs(self.root, self.source, self.out)

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.source), *args], text=True)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())  # LF on every system, as the repository checks files out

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
        patch.write_bytes(patch.read_bytes() + b'\n')
        with self.assertRaisesRegex(ValueError, 'Inputs changed'):
            self.verify()

    def test_pin_change_rejected(self):
        self.complete()
        self.write('tools/chromium-target.json', json.dumps({'revision': '0' * 40}))
        with self.assertRaisesRegex(ValueError, 'revision differs'):
            self.verify()

    def test_changed_binary_or_library_rejected(self):
        self.complete()
        for path in (self.out / name for name in ARTIFACTS):
            with self.subTest(path=path.name):
                original = path.read_bytes()
                path.write_text('different binary')
                with self.assertRaisesRegex(ValueError, 'App or component'):
                    self.verify()
                path.write_bytes(original)

    def test_changed_inputs_during_build_get_no_receipt(self):
        self.write(self.settings, 'is_component_build=true\n# changed\n')
        self.write('src/out/Crescent/args.gn', 'is_component_build=true\n# changed\n')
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

    def test_manifest_names_are_the_same_on_every_system(self):
        inputs = self.complete()['inputs']
        self.assertIn('native/core/model.h', inputs['overlay'])
        for name in [*inputs['overlay'], *self.verify()['artifacts']]:
            self.assertNotIn('\\', name)

    def test_windows_artifacts_are_the_program_its_libraries_and_packaged_files(self):
        out = self.root / 'windows-out'
        with self.assertRaisesRegex(ValueError, 'Missing chrome.exe'):
            artifact_hashes(out, windows=True)
        for name in ('chrome.exe', 'base.dll', 'resources.pak', 'icudtl.dat', 'locales/en-US.pak', 'obj/chrome.obj', 'gn.ninja'):
            self.write('windows-out/' + name, name)
        self.assertEqual(sorted(artifact_hashes(out, windows=True)),
                         ['base.dll', 'chrome.exe', 'icudtl.dat', 'locales/en-US.pak', 'resources.pak'])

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
        with build_lock(self.out):
            pass  # released when the holder left


@unittest.skipUnless(WINDOWS, 'the Windows toolchain is looked for on Windows only')
class WindowsPreflightTests(unittest.TestCase):
    """Stand-in installations named by vs2026_install and WINDOWSSDKDIR, which decide over anything installed here."""
    def preflight(self, leave_out=()):
        with tempfile.TemporaryDirectory(prefix='crescent-preflight-test-') as temp:
            studio, sdk = Path(temp) / 'vs', Path(temp) / 'sdk'
            studio.mkdir(), sdk.mkdir()
            for path in (studio / 'VC/Tools/MSVC/14.0/bin/Hostx64/x64', studio / 'VC/Tools/MSVC/14.0/atlmfc',
                         sdk / 'Include/10.0.28000.0/um', sdk / 'Debuggers/x64/dbghelp.dll'):
                if path.name not in leave_out:
                    path.mkdir(parents=True)  # the preflight asks dbghelp.dll to be a file:
                    if path.suffix == '.dll':
                        path.rmdir(), path.write_bytes(b'')
            env = {**os.environ, 'vs2026_install': str(studio), 'WINDOWSSDKDIR': str(sdk), 'GIT_CONFIG_COUNT': '1',
                   'GYP_MSVS_OVERRIDE_PATH': str(Path(temp) / 'another-visual-studio'),
                   'GIT_CONFIG_KEY_0': 'user.name', 'GIT_CONFIG_VALUE_0': 'Test'}
            result = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/chromium-preflight.py')], env=env,
                                    capture_output=True, text=True)
            report = json.loads(result.stdout)
            self.assertEqual((report['visualStudioPath'], report['windowsSdkPath']), (str(studio), str(sdk)))
            return report

    def test_a_complete_toolchain_is_ready_and_named_for_child_processes(self):
        report = self.preflight()
        self.assertTrue(report['readyToAttemptCheckout'] and report['readyToBuild'], report)
        settings = report['toolchainEnvironment']
        self.assertEqual(settings['DEPOT_TOOLS_WIN_TOOLCHAIN'], '0')
        self.assertEqual((settings['vs2026_install'], settings['WINDOWSSDKDIR']),
                         (report['visualStudioPath'], report['windowsSdkPath']))
        self.assertEqual(settings['GYP_MSVS_OVERRIDE_PATH'], report['visualStudioPath'])  # not the inherited one
        # Git settings are added after those the caller already passes, never written to a config file.
        self.assertEqual(settings['GIT_CONFIG_COUNT'], '4')
        self.assertEqual((settings['GIT_CONFIG_KEY_2'], settings['GIT_CONFIG_VALUE_2']), ('core.autocrlf', 'false'))
        self.assertNotIn('GIT_CONFIG_KEY_0', settings)

    def test_a_missing_part_stops_the_build_but_not_the_checkout(self):
        for part, key in (('x64', 'visualStudio'), ('atlmfc', 'visualStudio'), ('um', 'sdk'), ('dbghelp.dll', 'debuggingTools')):
            with self.subTest(part):
                report = self.preflight(leave_out=(part,))
                self.assertTrue(report['readyToAttemptCheckout'])
                self.assertFalse(report['readyToBuild'])
                self.assertFalse(report[key]['ok'], report[key])

# Runs a real tool script from a stand-in repository: `program` (GN, gclient) is replaced by Python running `code`.
DRIVER = '''
import json, pathlib, runpy, shutil, subprocess, sys
tools, script, fake = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])
sys.path.insert(0, tools)
import chromium_build_manifest
chromium_build_manifest.capture_inputs = lambda *_: {}
shutil.disk_usage = lambda _: shutil._ntuple_diskusage(1 << 50, 0, 1 << 50)
started = []
class Popen(subprocess.Popen):
    def __init__(self, command, *args, **kwargs):
        stand_in = pathlib.Path(command[0]).stem == fake['program']
        super().__init__([sys.executable, '-c', fake['code']] if stand_in else command, *args, **kwargs)
        if stand_in:
            started.append(self)
subprocess.Popen = Popen
if fake['refuse_records']:
    replace = pathlib.Path.replace
    def refuse(self, target):
        if self.suffix == '.tmp':
            raise PermissionError('sharing violation')
        return replace(self, target)
    pathlib.Path.replace = refuse
sys.argv = [script, *fake['arguments']]
try:
    runpy.run_path(script, run_name='__main__')
    status = 0
except SystemExit as error:
    status = error.code
print(json.dumps({'status': status, 'started': len(started), 'running': sum(child.poll() is None for child in started)}))
for child in started:
    child.kill()
'''
# A stand-in for Ninja or gclient that ends while a process it started is still running, as a compiler or its helper can.
LEAVES_A_PROCESS = ('import pathlib, subprocess, sys; '
                    'other = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"]); '
                    'pathlib.Path({!r}).write_text(str(other.pid))')


class ToolProcessTests(unittest.TestCase):
    """build-chromium.py and checkout-chromium.py over a throwaway repository; no Chromium, depot_tools or toolchain."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-tools-test-', ignore_cleanup_errors=True)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()
        self.source = self.root / '.cache/chromium/src'
        self.revision = self.repository(self.source)
        self.write('tools/chromium-preflight.py', 'print(\'{"readyToBuild": true, "readyToAttemptCheckout": true, '
                                                  '"freeDiskGiB": 1000, "developerDirectory": "none"}\')\n')

    def git(self, folder, *args):
        return subprocess.check_output(['git', '-C', str(folder), *args], text=True).strip()

    def repository(self, folder):
        folder.mkdir(parents=True, exist_ok=True)
        self.git(folder, 'init', '-q')
        self.git(folder, '-c', 'user.name=Crescent Test', '-c', 'user.email=test@example.invalid',
                 'commit', '-q', '--allow-empty', '-m', 'Synthetic')
        return self.git(folder, 'rev-parse', 'HEAD')

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def run_tool(self, name, program, code, arguments, refuse_records=False):
        script = self.root / 'tools' / name
        script.write_bytes((ROOT / 'tools' / name).read_bytes())
        fake = {'program': program, 'code': code, 'arguments': arguments, 'refuse_records': refuse_records}
        result = subprocess.run([sys.executable, '-B', '-c', DRIVER, str(ROOT / 'tools'), str(script), json.dumps(fake)],
                                capture_output=True, text=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout.splitlines()[-1])

    def build(self, code, **options):
        self.write('tools/chromium-target.json', json.dumps({'revision': self.revision}))
        self.write('tools/' + args_file(ROOT).name, 'is_component_build=true\n')
        self.write('tests/command_registry_defaults_test.py', '')
        return self.run_tool('build-chromium.py', 'gn', code, ['--generate-only'], **options)

    def assert_ended(self, pid_file):
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32')
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        pid = int(pid_file.read_text())
        handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not handle:
            return
        ended = kernel.WaitForSingleObject(handle, 10000) == 0
        kernel.CloseHandle(handle)
        if not ended:
            os.kill(pid, signal.SIGTERM)
        self.assertTrue(ended, 'a process the tool started is still running')

    def test_a_build_that_cannot_record_its_state_does_not_leave_gn_running(self):
        report = self.build('import time; time.sleep(60)', refuse_records=True)
        self.assertEqual((report['status'], report['started'], report['running']), ('sharing violation', 1, 0))

    @unittest.skipUnless(WINDOWS, 'Job Objects are Windows only')
    def test_nothing_the_build_started_outlives_it(self):
        pid = self.root / 'pid'
        self.assertEqual(self.build(LEAVES_A_PROCESS.format(str(pid)))['status'], 0)
        self.assert_ended(pid)

    def test_the_remote_migration_and_the_sync_stay_inside_their_own_tree(self):
        depot = self.root / '.cache/depot_tools'
        self.repository(depot)
        for name in ('gclient', 'gclient.bat'):
            (depot / name).write_bytes(b'')
        self.write('.cache/depot_tools/bootstrap/win_tools.bat', '@exit /b 0\r\n')
        self.write('tools/chromium-target.json', json.dumps({
            'version': '1', 'revision': self.revision, 'depotToolsRevision': self.git(depot, 'rev-parse', 'HEAD'),
            'repository': 'https://example.invalid/src.git'}))
        self.write('.cache/chromium/.gclient_entries', 'entries = {}\n')
        cached = self.root / '.cache/chromium-git-cache/dep.git'
        cached.mkdir(parents=True)
        self.git(cached, 'init', '-q', '--bare')
        self.git(cached, 'config', 'remote.origin.url', 'https://example.invalid/dep.git')
        repositories = [self.source / 'third_party/dep', self.root / 'other-checkout', self.root / 'other-git-folder']
        for repository in repositories:
            self.repository(repository)
            self.git(repository, 'remote', 'add', 'origin', str(cached))
        inside, other, borrowed = repositories
        (self.source / 'third_party/borrowed').mkdir()
        link(other, self.source / 'third_party/linked')
        link(borrowed / '.git', self.source / 'third_party/borrowed/.git')
        pid = self.root / 'pid'
        # Only Windows stops what gclient left running (its job object), so only there is something left to look at.
        program = LEAVES_A_PROCESS.format(str(pid)) if WINDOWS else 'pass'
        report = self.run_tool('checkout-chromium.py', 'gclient', program, ['--fetch', '--no-hooks'])
        self.assertEqual((report['status'], report['started']), (0, 1))
        self.assertEqual(self.git(inside, 'remote', 'get-url', 'origin'), 'https://example.invalid/dep.git')
        for repository in (other, borrowed):
            self.assertEqual(Path(self.git(repository, 'remote', 'get-url', 'origin')), cached, repository.name)
        if WINDOWS:
            self.assert_ended(pid)


def link(target, path):
    """A folder junction on Windows, which needs no rights; a symbolic link elsewhere."""
    if WINDOWS:
        import _winapi
        _winapi.CreateJunction(str(target), str(path))
    else:
        os.symlink(target, path, target_is_directory=True)


if __name__ == '__main__':
    unittest.main()
