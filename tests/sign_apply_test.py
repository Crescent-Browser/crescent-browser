"""Signing runner tests: ad-hoc (`-`) signatures on copies in a temporary folder only.

The synthetic app is the recorded layout (tests/fixtures/crescent-app-layout.json)
with tiny real Mach-O files. The end-to-end test on the real build clones it
(APFS `cp -cR`) and is skipped when the build is absent. No keychain or real
identity is used."""
import importlib.util
import io
import plistlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_fixtures as fixtures  # noqa: E402

ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / 'tools/release'))
spec = importlib.util.spec_from_file_location('sign_apply', ROOT / 'tools/release/sign_apply.py')
sign_apply = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sign_apply)
from audit import Log  # noqa: E402

MAC = unittest.skipUnless(fixtures.is_macos() and fixtures.has_tools('codesign', 'clang'),
                          'needs macOS with codesign and clang (ad-hoc signing a synthetic app)')
FRAMEWORK = 'Contents/Frameworks/Crescent Browser Framework.framework'
# The Chromium version the recorded layout was taken from (it follows the Chromium pin, so it is read, not written here).
VERSION = FRAMEWORK + '/Versions/' + fixtures.LAYOUT['symlinks'][FRAMEWORK + '/Versions/Current']


def quiet():
    return Log('test', stream=io.StringIO())


class Refusals(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def test_the_build_directory_is_refused_unless_in_place(self):
        out = self.root / 'out/Crescent'
        app = fixtures.build_app(out)
        (out / 'args.gn').write_text('is_debug = false\n')
        (out / 'build.ninja').write_text('')
        self.assertEqual(sign_apply.build_directory(app), out.resolve())
        with self.assertRaisesRegex(sign_apply.SignError, 'build directory'):
            sign_apply.apply(app, '-', log=quiet())
        report = sign_apply.apply(app, '-', in_place=True, entitlements_dir=self.root / 'e', log=quiet())
        self.assertFalse(report['executed'])

    def test_the_chromium_tree_is_refused_by_its_path(self):
        app = fixtures.build_app(self.root / '.cache/chromium/src/out/Other')
        with self.assertRaisesRegex(sign_apply.SignError, 'build directory'):
            sign_apply.apply(app, '-', log=quiet())

    def test_identity_must_be_given_plainly(self):
        app = fixtures.build_app(self.root)
        for identity in ('', ' -', 'a\nb'):
            with self.subTest(repr(identity)), self.assertRaises(sign_apply.SignError):
                sign_apply.apply(app, identity, log=quiet())

    def test_dry_run_prints_exact_commands_and_signs_nothing(self):
        app = fixtures.build_app(self.root)
        before = {p: p.read_bytes() for p in app.rglob('*') if p.is_file() and not p.is_symlink()}
        log = quiet()
        report = sign_apply.apply(app, '-', entitlements_dir=self.root / 'e', log=log)
        self.assertEqual(len(report['steps']), 13)
        self.assertTrue(all(s['exitCode'] is None for s in report['steps']))
        commands = [s['command'] for s in report['steps']]
        self.assertTrue(all(c.startswith('codesign --force --timestamp=none --sign -') for c in commands))
        copier = [c for c in commands if 'web_app_shortcut_copier' in c]
        self.assertEqual(len(copier), 1)
        self.assertIn("--identifier com.crescentbrowser.macos.dev.web_app_shortcut_copier", copier[0])
        self.assertTrue(any('renderer-helper.entitlements.plist' in c for c in commands))
        # The command-line tool is signed with its own identifier and no entitlements, before the app that holds it.
        cli = [c for c in commands if 'Contents/MacOS/crescent' in c]
        self.assertEqual(len(cli), 1)
        self.assertIn("--identifier com.crescentbrowser.macos.dev.cli", cli[0])
        self.assertNotIn('--entitlements', cli[0])
        self.assertLess(commands.index(cli[0]), len(commands) - 1)
        self.assertTrue(commands[-1].endswith("'" + str(app) + "'"))
        self.assertEqual(before, {p: p.read_bytes() for p in app.rglob('*') if p.is_file() and not p.is_symlink()})
        self.assertTrue((self.root / 'e/renderer-helper.entitlements.plist').is_file())

    def test_a_real_identity_keeps_the_secure_timestamp(self):
        app = fixtures.build_app(self.root)
        report = sign_apply.apply(app, sign_apply.IDENTITY, team_id=sign_apply.TEAM_ID,
                                  entitlements_dir=self.root / 'e', log=quiet())
        self.assertTrue(all(' --timestamp ' in s['command'] for s in report['steps']))

    def test_display_parsing(self):
        fields = sign_apply.parse_display('Identifier=org.x\nCodeDirectory v=20500 size=1 flags=0x10002(adhoc,runtime)'
                                          ' hashes=2+7\nAuthority=A\nAuthority=B\nTimestamp=Nov 1\n')
        self.assertEqual(fields['flags'], {'adhoc', 'runtime'})
        self.assertEqual(fields['Authority'], ['A', 'B'])
        self.assertEqual(fields['Identifier'], 'org.x')


@MAC
class AdHoc(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.app = fixtures.build_app(self.root, real_code=True)

    def tearDown(self):
        self.temp.cleanup()

    def sign(self, **kwargs):
        return sign_apply.apply(self.app, '-', execute=True, entitlements_dir=self.root / 'e', log=quiet(), **kwargs)

    def test_signs_innermost_first_and_every_item_matches_the_plan(self):
        report = self.sign()
        self.assertEqual(report['problems'], [])
        self.assertEqual([s['exitCode'] for s in report['steps']], [0] * 13)
        display = subprocess.run(['codesign', '-d', '--verbose=2', str(self.app / VERSION / 'Helpers/web_app_shortcut_copier')],
                                 capture_output=True, text=True).stderr
        self.assertIn('Identifier=com.crescentbrowser.macos.dev.web_app_shortcut_copier', display)
        again = self.sign()  # idempotent: signing again gives the same verified result
        self.assertEqual(again['problems'], [])

    def test_a_drifted_item_is_reported(self):
        self.sign()
        renderer = self.app / VERSION / 'Helpers/Crescent Browser Helper (Renderer).app'
        subprocess.run(['codesign', '--force', '--sign', '-', '--timestamp=none', str(renderer)], check=True,
                       capture_output=True)
        with self.assertRaises(sign_apply.SignError):
            self.sign(verify_only=True)
        report_log = quiet()
        try:
            sign_apply.apply(self.app, '-', execute=True, verify_only=True, entitlements_dir=self.root / 'e',
                             log=report_log)
        except sign_apply.SignError:
            pass
        messages = ' '.join(str(e.get('message', '')) for e in report_log.events)
        self.assertIn('hardened runtime flag missing', messages)
        self.assertIn('entitlements', messages)
        self.assertIn('codesign --verify --deep --strict failed', messages)  # the framework seal no longer matches

    def test_stops_at_the_first_failure(self):
        libraries = self.app / VERSION / 'Libraries'
        (libraries / 'libaperitif.dylib').chmod(0o444)
        libraries.chmod(0o555)  # codesign cannot write the signed library: that step fails
        dry = sign_apply.apply(self.app, '-', entitlements_dir=self.root / 'e', log=quiet())
        failing = 1 + next(i for i, s in enumerate(dry['steps']) if 'libaperitif.dylib' in s['command'])
        log = quiet()
        try:
            with self.assertRaisesRegex(sign_apply.SignError, f'step {failing}\\b'):
                sign_apply.apply(self.app, '-', execute=True, entitlements_dir=self.root / 'e', log=log)
        finally:
            libraries.chmod(0o755)
        signed = [e for e in log.events if e['step'].startswith('sign ')]
        self.assertEqual(len(signed), failing)
        main = subprocess.run(['codesign', '-d', '--verbose=2', str(self.app)], capture_output=True, text=True)
        self.assertNotIn('runtime', main.stderr)  # the app itself was never reached

    def test_command_line(self):
        tool = ROOT / 'tools/release/sign_apply.py'
        dry = subprocess.run([sys.executable, '-B', str(tool), str(self.app), '--identity', '-',
                              '--entitlements-dir', str(self.root / 'e')], capture_output=True, text=True)
        self.assertEqual(dry.returncode, 0, dry.stdout)
        self.assertIn('dry run; nothing was signed', dry.stdout)
        report = self.root / 'report.json'
        done = subprocess.run([sys.executable, '-B', str(tool), str(self.app), '--identity', '-', '--execute',
                               '--entitlements-dir', str(self.root / 'e'), '--report', str(report),
                               '--log', str(self.root / 'log.jsonl')], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout)
        self.assertIn('"problems": []', report.read_text())
        self.assertGreater(len((self.root / 'log.jsonl').read_text().splitlines()), 3 * 13)  # three lines or more for each step


BUILT = fixtures.built_app()


@MAC
@unittest.skipUnless(BUILT, 'no built Crescent Browser.app (set CRESCENT_BUILT_APP to point at one)')
class RealBuild(unittest.TestCase):
    def test_ad_hoc_signing_a_clone_of_the_real_build(self):
        main = BUILT / 'Contents/MacOS' / plistlib.loads((BUILT / 'Contents/Info.plist').read_bytes())['CFBundleExecutable']
        before = main.read_bytes()
        with self.assertRaisesRegex(sign_apply.SignError, 'build directory'):
            sign_apply.apply(BUILT, '-', execute=True, log=quiet())
        with tempfile.TemporaryDirectory(prefix='crescent-sign-real-') as tmp:
            copy = fixtures.clone(BUILT, Path(tmp) / BUILT.name)
            report = sign_apply.apply(copy, '-', execute=True, entitlements_dir=Path(tmp) / 'e', log=quiet())
            self.assertEqual(report['problems'], [])
            # A build made before the command-line tool existed has no Contents/MacOS/crescent and one step fewer.
            self.assertEqual(len(report['steps']), 13 if (BUILT / 'Contents/MacOS/crescent').exists() else 12)
        self.assertEqual(main.read_bytes(), before, 'the original build was modified')


if __name__ == '__main__':
    unittest.main()
