"""Signing-plan tests: synthetic bundles only; nothing is signed and no credential is read.

tests/fixtures/crescent-app-layout.json records the code layout of a built Crescent
Browser.app (its bundles, Mach-O files, links, Info.plists and the one script), so
the tests rebuild the real shape without the 1 GB app."""
import importlib.util, json, plistlib, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).parents[1]
spec = importlib.util.spec_from_file_location('sign_plan', ROOT / 'tools/release/sign_plan.py')
sign_plan = importlib.util.module_from_spec(spec); spec.loader.exec_module(sign_plan)
LAYOUT = json.loads((ROOT / 'tests/fixtures/crescent-app-layout.json').read_text())
MACHO = b'\xcf\xfa\xed\xfe' + b'\0' * 12
UPSTREAM = ROOT / '.cache/chromium/src/chrome/app'
FRAMEWORK = 'Contents/Frameworks/Crescent Browser Framework.framework'
# The Chromium version the recorded layout was taken from (it follows the Chromium pin, so it is read, not written here).
VERSION = FRAMEWORK + '/Versions/' + LAYOUT['symlinks'][FRAMEWORK + '/Versions/Current']


def write(path, data=MACHO):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def build(root):
    """The recorded layout as a real folder tree."""
    app = root / LAYOUT['app']
    for relative in LAYOUT['bundles']:
        (app / relative).mkdir(parents=True, exist_ok=True)
    for relative in LAYOUT['macho']:
        write(app / relative)
    for relative, info in LAYOUT['plists'].items():
        write(app / relative, plistlib.dumps(info))
    for relative in LAYOUT['scripts']:
        write(app / relative, b'#!/bin/sh\n')
    for relative, target in LAYOUT['symlinks'].items():
        link = app / relative
        link.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(target)
    return app


class SignPlan(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.root = Path(self.temp.name)
        self.app = build(self.root)

    def tearDown(self):
        self.temp.cleanup()

    def plan(self):
        return sign_plan.plan(self.app)

    def test_the_real_layout_gives_exactly_these_steps(self):
        steps = self.plan()
        sign_plan.check_order(steps)
        got = [(Path(s['path']).name, s['role'], s['entitlements'], s.get('identifier')) for s in steps]
        jit = ['com.apple.security.cs.allow-jit']
        self.assertEqual(got, [
            ('Crescent Browser Helper (Alerts).app', 'alerts-helper', [], None),
            ('Crescent Browser Helper (GPU).app', 'gpu-helper', jit, None),
            ('Crescent Browser Helper (Renderer).app', 'renderer-helper', jit, None),
            ('Crescent Browser Helper.app', 'utility-helper', [], None),
            ('app_mode_loader', 'web-app-loader', [], None),
            ('chrome_crashpad_handler', 'crash-handler', [], None),
            ('web_app_shortcut_copier', 'web-app-copier', [], 'com.crescentbrowser.macos.dev.web_app_shortcut_copier'),
            ('libaperitif.dylib', 'library', [], None),
            ('libvk_swiftshader.dylib', 'library', [], None),
            ('libvulkan.dylib', 'library', [], None),
            ('Crescent Browser Framework.framework', 'framework', [], None),
            ('crescent', 'command-line-tool', [], 'com.crescentbrowser.macos.dev.cli'),
            ('Crescent Browser.app', 'main-app', [
                'com.apple.security.automation.apple-events',
                'com.apple.security.device.audio-input', 'com.apple.security.device.camera',
                'com.apple.security.personal-information.location',
                'com.apple.security.personal-information.photos-library'], None),
        ])
        self.assertEqual(len({s['path'] for s in steps}), len(steps))
        self.assertTrue(all(s['hardenedRuntime'] for s in steps))

    def test_a_bundles_own_executable_is_signed_with_it(self):
        names = {Path(s['path']).name for s in self.plan()}
        self.assertNotIn('Crescent Browser Framework', names)
        self.assertNotIn('Crescent Browser Helper (Renderer)', names)
        self.assertNotIn('install.sh', names)

    def test_links_are_not_followed(self):
        self.assertFalse(any('Current' in s['path'] for s in self.plan()))

    def assertUnnamed(self, fragment):
        with self.assertRaises(ValueError) as caught:
            self.plan()
        self.assertIn(fragment, str(caught.exception))

    def test_an_unknown_helper_or_tool_stops_the_plan(self):
        write(self.app / VERSION / 'Helpers/Crescent Browser Helper (Surprise).app/Contents/MacOS/x')
        (self.app / VERSION / 'Helpers/Crescent Browser Helper (Surprise).app/Contents/Info.plist').write_bytes(
            plistlib.dumps({'CFBundleExecutable': 'x'}))
        self.assertUnnamed('Surprise')

    def test_code_the_old_rules_skipped_now_stops_the_plan(self):
        cases = {
            'an extension (.appex)': 'Contents/PlugIns/Thing.appex/Contents/MacOS/Thing',
            'a plug-in bundle': 'Contents/PlugIns/Thing.bundle/Contents/MacOS/Thing',
            'a tool next to the main executable': 'Contents/MacOS/extra_tool',
            'a tool in a MacOS folder inside the framework': VERSION + '/Helpers/MacOS/tool',
            'a Mach-O named like the framework in Helpers': VERSION + '/Helpers/Crescent Browser Framework',
            'a stray library elsewhere': 'Contents/Resources/loose.so',
        }
        for what, relative in cases.items():
            with self.subTest(what):
                path = self.app / relative
                write(path)
                try:
                    self.assertUnnamed(path.name)
                finally:
                    path.unlink()
                    for parent in path.parents:
                        if parent == self.app: break
                        try: parent.rmdir()
                        except OSError: break

    def test_a_bundle_with_an_uppercase_suffix_or_no_suffix_is_still_a_bundle(self):
        for name in ('Thing.APP', 'Thing.Appex', 'Odd'):
            with self.subTest(name):
                bundle = self.app / 'Contents/Frameworks' / name
                write(bundle / 'Contents/MacOS/Thing')
                (bundle / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleExecutable': 'Thing'}))
                try:
                    self.assertUnnamed(name)
                finally:
                    import shutil; shutil.rmtree(bundle)

    def test_a_library_the_policy_does_not_list_stops_the_plan(self):
        for name in ('libplanted.dylib', 'libvulkan.1.dylib', 'LibVulkan.dylib.dylib'):
            with self.subTest(name):
                write(self.app / VERSION / 'Libraries' / name)
                try:
                    self.assertUnnamed(name)
                finally:
                    (self.app / VERSION / 'Libraries' / name).unlink()

    def test_a_listed_library_that_is_missing_stops_the_plan(self):
        for name in ('libaperitif.dylib', 'libvk_swiftshader.dylib', 'libvulkan.dylib'):
            path = self.app / VERSION / 'Libraries' / name
            for what, replace in (('gone', lambda: None), ('not code', lambda: path.write_text('text')),
                                  ('a link', lambda: path.symlink_to('../Crescent Browser Framework'))):
                with self.subTest(name=name, what=what):
                    path.unlink()
                    replace()
                    try:
                        with self.assertRaisesRegex(ValueError, 'does not hold') as caught:
                            self.plan()
                        self.assertIn(name, str(caught.exception))
                    finally:
                        path.unlink(missing_ok=True)
                        write(path)
        self.plan()

    def test_the_listed_libraries_are_those_of_the_recorded_build(self):
        """A Chromium move that adds or drops a library shows up here (record_layout.py)."""
        recorded = sorted(Path(p).name for p in LAYOUT['macho'] if '/Libraries/' in p)
        self.assertEqual(sorted(sign_plan.load_policy()['libraries']['targets']['macos-arm64']), recorded)

    def test_a_target_without_a_library_list_is_refused(self):
        for target in ('macos-x64', 'macos-universal', 'linux-x64'):
            with self.subTest(target), self.assertRaisesRegex(ValueError, f'lists no libraries for {target}'):
                sign_plan.plan(self.app, target=target)

    def test_the_policy_cannot_accept_libraries_by_pattern(self):
        base = json.loads(sign_plan.POLICY.read_text())
        path = self.root / 'policy.json'

        def refused(change):
            bad = json.loads(json.dumps(base)); change(bad); path.write_text(json.dumps(bad))
            with self.assertRaises(ValueError):
                sign_plan.load_policy(path)
        refused(lambda p: p['rules'].append({'path': p['libraries']['folder'] + '/*.dylib', 'role': 'library',
                                             'entitlements': []}))
        refused(lambda p: p['libraries']['targets']['macos-arm64'].append('*.dylib'))
        refused(lambda p: p['libraries']['targets']['macos-arm64'].append('sub/libx.dylib'))
        refused(lambda p: p['libraries']['targets']['macos-arm64'].append('libvulkan.dylib'))
        refused(lambda p: p['libraries']['targets'].__setitem__('macos-arm64', []))
        refused(lambda p: p['libraries'].__setitem__('entitlements', ['com.apple.security.get-task-allow']))
        refused(lambda p: p['libraries'].__setitem__('folder', '../outside'))

    def test_a_stale_framework_version_stops_the_plan(self):
        (self.app / FRAMEWORK / 'Versions/0/Libraries').mkdir(parents=True)
        write(self.app / FRAMEWORK / 'Versions/0/Libraries/libold.dylib')
        with self.assertRaisesRegex(ValueError, 'old versions'):
            self.plan()

    def test_xpc_services_and_misplaced_names_are_not_matched(self):
        write(self.app / 'Contents/XPCServices/Surprise.xpc/Contents/MacOS/s')
        (self.app / 'Contents/XPCServices/Surprise.xpc/Contents/Info.plist').write_bytes(
            plistlib.dumps({'CFBundleExecutable': 's'}))
        self.assertUnnamed('Surprise.xpc')
        import shutil; shutil.rmtree(self.app / 'Contents/XPCServices')
        # A bundle called like a helper, but not where the helpers are, is not that helper.
        copy = self.app / 'Contents/Resources/Crescent Browser Helper (Renderer).app'
        write(copy / 'Contents/MacOS/Crescent Browser Helper (Renderer)')
        (copy / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleExecutable': 'Crescent Browser Helper (Renderer)'}))
        self.assertUnnamed('Resources/Crescent Browser Helper (Renderer).app')

    def test_rules_match_one_folder_at_a_time(self):
        match = sign_plan.path_matches
        self.assertTrue(match('A/Versions/*/Helpers/x', 'A/Versions/1/Helpers/x'))
        self.assertFalse(match('A/Versions/*/Helpers/x', 'A/Versions/1/Other/Helpers/x'))
        self.assertFalse(match('A/Versions/*/Helpers/x', 'A/Versions/Helpers/x'))

    def test_policy_refuses_dangerous_entitlements_and_unsafe_rules(self):
        policy = sign_plan.load_policy()
        for key in policy['neverEntitled']:
            self.assertNotIn(key, policy['allowedEntitlements'])
        base = json.loads(sign_plan.POLICY.read_text())
        path = self.root / 'policy.json'

        def refused(change):
            bad = json.loads(json.dumps(base)); change(bad); path.write_text(json.dumps(bad))
            with self.assertRaises(ValueError):
                sign_plan.load_policy(path)
        refused(lambda p: p['rules'][1].__setitem__('entitlements', ['com.apple.security.get-task-allow']))
        refused(lambda p: p['allowedEntitlements'].append('com.apple.security.get-task-allow'))
        refused(lambda p: p.__setitem__('hardenedRuntime', False))
        refused(lambda p: p['rules'][0].__setitem__('path', 'Contents/Frameworks/[ab].framework'))
        refused(lambda p: p['rules'][0].__setitem__('path', '../outside'))

    def test_commands_are_runnable_and_carry_the_identity_only_as_an_argument(self):
        steps = self.plan()
        files = sign_plan.write_entitlements(steps, self.root / 'entitlements')
        commands = sign_plan.codesign_commands(self.app, steps, 'TEST-IDENTITY', files)
        self.assertEqual(len(commands), len(steps))
        for command, step in zip(commands, steps):
            self.assertEqual(command[:2], ['codesign', '--force'])
            self.assertEqual(command[command.index('--sign') + 1], 'TEST-IDENTITY')
            self.assertIn('runtime', command)
            if step['entitlements']:
                plist = Path(command[command.index('--entitlements') + 1])
                self.assertEqual(sorted(plistlib.loads(plist.read_bytes())), sorted(step['entitlements']))
            if step.get('identifier'):
                self.assertEqual(command[command.index('--identifier') + 1], step['identifier'])
            else:
                self.assertNotIn('--identifier', command)

    def test_out_of_order_plans_are_caught(self):
        with self.assertRaises(ValueError):
            sign_plan.check_order(list(reversed(self.plan())))

    def test_not_an_app(self):
        with self.assertRaises(ValueError):
            sign_plan.discover(self.root)

    @unittest.skipUnless((UPSTREAM / 'app-entitlements.plist').is_file(), 'no Chromium checkout')
    def test_entitlements_follow_chromiums_own(self):
        """A Chromium rebase that changes its entitlements shows up here."""
        policy = sign_plan.load_policy()
        upstream = lambda name: set(plistlib.loads((UPSTREAM / name).read_bytes()))
        omitted = set(policy['knownUpstreamOmissions'])
        self.assertEqual(set(policy['mainApp']['entitlements']),
                         (upstream('app-entitlements.plist') - omitted) |
                         {'com.apple.security.automation.apple-events'})
        by_role = {r['role']: set(r['entitlements']) for r in policy['rules']}
        self.assertEqual(by_role['renderer-helper'], upstream('helper-renderer-entitlements.plist'))
        self.assertEqual(by_role['gpu-helper'], upstream('helper-gpu-entitlements.plist'))

    @unittest.skipUnless(
        (ROOT / '.cache/chromium/src/out/Crescent/Crescent Browser.app').is_dir(), 'no built app')
    def test_the_built_app_matches_the_recorded_layout(self):
        built = ROOT / '.cache/chromium/src/out/Crescent/Crescent Browser.app'
        steps = sign_plan.plan(built)
        self.assertEqual([s['path'] for s in steps], [s['path'] for s in self.plan()])


if __name__ == '__main__':
    unittest.main()
