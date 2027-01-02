"""Tests for putting one release together from its platform jobs (tools/release/assemble.py), the release run's source
check (tools/release/source.py) and the AppImage layout (tools/release/make_appimage.py). No installer is built or signed."""
import hashlib
import io
import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import assemble  # noqa: E402
import make_appimage  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools'))
import ci_build  # noqa: E402

TAG, COMMIT = 'desktop-v0.1.0', 'a' * 40
OFFICIAL = 'is_official_build = true\nis_component_build = false\n'
TARGETS = {'macos-arm64': 'macos', 'windows-x64': 'windows', 'linux-x64': 'linux'}


def build_product(root, target, args_text=OFFICIAL, **changes):
    """What the build job of `target` hands to its packaging job (ci_build.py product), from stand-in outputs."""
    platform = TARGETS[target]
    out, product = Path(root) / ('out-' + platform), Path(root) / ('product-' + platform)
    out.mkdir(parents=True, exist_ok=True)
    (out / 'args.gn').write_text(args_text)
    if platform == 'macos':
        (out / ci_build.APP / 'Contents').mkdir(parents=True, exist_ok=True)
        (out / ci_build.APP / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': ci_build.PRODUCTION_ID}))
    elif platform == 'windows':
        (out / 'mini_installer.exe').write_bytes(b'MZ installer')
    else:
        for name in ci_build.LINUX_REQUIRED:
            (out / name).write_bytes(name.encode())
    info = {'platform': platform, 'cpu': 'arm64' if platform == 'macos' else 'x64', 'release': True,
            'sourceCommit': COMMIT, 'version': '0.1.0'}
    ci_build.collect_product(platform, out, product, info={**info, **changes})
    return product


class Assemble(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.args = self.root / 'args.gn'
        self.args.write_text(OFFICIAL)
        self.release = self.root / 'release-input'

    def tearDown(self):
        self.temp.cleanup()

    def write(self, name, data=b'x'):
        path = self.root / name
        path.write_bytes(data)
        return path

    def record(self, target):
        """The build record the build job leaves beside a release build of `target` (ci_build.py product)."""
        path = self.root / f'build-{target}.json'
        path.write_text(json.dumps({'platform': target.split('-')[0], 'cpu': 'x64', 'release': True, 'sourceCommit': COMMIT,
                                    'version': '0.1.0', 'argsSha256': hashlib.sha256(self.args.read_bytes()).hexdigest()}))
        return path

    def stage_macos(self, directory):
        """What build_release.py's stage step leaves for macOS, then adopted."""
        directory.mkdir(parents=True, exist_ok=True)
        name = assemble.file_name('macos-arm64', TAG)
        (directory / name).write_bytes(b'dmg')
        (directory / (name + '.update.json')).write_text('{}')
        (directory / 'release-input.json').write_text(json.dumps({
            'tag': TAG, 'sourceCommit': COMMIT, 'buildType': 'official', 'componentBuild': False,
            'targets': {'macos-arm64': {'file': name, 'sha256': hashlib.sha256(b'dmg').hexdigest()}}}))
        assemble.adopt('macos-arm64', directory)

    def stage_all(self):
        self.stage_macos(self.release)
        assemble.fragment('windows-x64', self.write('mini_installer.exe', b'MZ'), TAG, COMMIT, self.args, self.release,
                          build_record=self.record('windows-x64'))
        (self.release / (assemble.file_name('windows-x64', TAG) + '.update.json')).write_text('{}')  # (release-windows.yml signs it after this step)
        assemble.fragment('linux-x64', self.write('a.AppImage', b'ELF'), TAG, COMMIT, self.args, self.release,
                          signature=self.write('a.asc', b'sig'), build_record=self.record('linux-x64'))

    def test_fragment_names_and_digest(self):
        data = assemble.fragment('windows-x64', self.write('mini_installer.exe', b'MZ'), TAG, COMMIT, self.args, self.release,
                                 build_record=self.record('windows-x64'))
        item = data['targets']['windows-x64']
        self.assertEqual(item['file'], 'Crescent-Browser-v0.1.0-windows-x64.exe')
        self.assertEqual(item['sha256'], hashlib.sha256(b'MZ').hexdigest())
        self.assertEqual(json.loads((self.release / 'release-input-windows-x64.json').read_text()), data)

    def test_fragment_reads_the_build_type(self):
        for text in ('is_official_build = false\nis_component_build = false\n', 'is_official_build = true\nis_component_build = true\n',
                     'is_component_build = false\n'):
            self.args.write_text(text)
            with self.subTest(text=text), self.assertRaises(assemble.AssembleError):
                assemble.fragment('windows-x64', self.write('i.exe'), TAG, COMMIT, self.args, self.release)

    def test_fragment_refusals(self):
        installer = self.write('i.exe')
        cases = [('linux-x64', None), ('windows-x64', self.write('s.asc')), ('macos-arm64', None), ('android-arm64', None)]
        for target, signature in cases:
            with self.subTest(target=target), self.assertRaises(assemble.AssembleError):
                assemble.fragment(target, installer, TAG, COMMIT, self.args, self.release, signature)
        for tag, commit in (('v0.1.0', COMMIT), ('ios-v1.0.0', COMMIT), (TAG, 'abc')):
            with self.subTest(tag=tag, commit=commit), self.assertRaises(assemble.AssembleError):
                assemble.fragment('windows-x64', installer, tag, commit, self.args, self.release)

    def test_merge_all_three(self):
        self.stage_all()
        merged = assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')
        self.assertEqual(set(merged['targets']), {'macos-arm64', 'windows-x64', 'linux-x64'})
        self.assertEqual(json.loads((self.release / 'release-input.json').read_text()), merged)
        self.assertEqual(sorted(p.name for p in self.release.iterdir()), sorted([
            'release-input.json', 'Crescent-Browser-v0.1.0-macos-arm64.dmg', 'Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json',
            'Crescent-Browser-v0.1.0-windows-x64.exe', 'Crescent-Browser-v0.1.0-windows-x64.exe.update.json', 'Crescent-Browser-v0.1.0-linux-x64.AppImage',
            'Crescent-Browser-v0.1.0-linux-x64.AppImage.asc']))

    def test_merge_needs_exactly_the_requested_platforms(self):
        self.stage_all()
        with self.assertRaisesRegex(assemble.AssembleError, 'not requested linux-x64'):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows')
        (self.release / 'release-input-windows-x64.json').unlink()
        with self.assertRaisesRegex(assemble.AssembleError, 'missing windows-x64'):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')

    def test_merge_one_platform(self):
        self.stage_macos(self.release)
        self.assertEqual(set(assemble.merge(self.release, TAG, COMMIT, 'macos')['targets']), {'macos-arm64'})

    def test_merge_refuses_stray_files_and_missing_companions(self):
        self.stage_all()
        (self.release / 'notes.txt').write_text('stray')
        with self.assertRaisesRegex(assemble.AssembleError, 'notes.txt'):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')
        (self.release / 'notes.txt').unlink()
        (self.release / 'Crescent-Browser-v0.1.0-linux-x64.AppImage.asc').unlink()
        with self.assertRaisesRegex(assemble.AssembleError, r'\.asc is missing'):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')
        (self.release / 'Crescent-Browser-v0.1.0-linux-x64.AppImage.asc').write_bytes(b'sig')
        (self.release / 'Crescent-Browser-v0.1.0-windows-x64.exe.update.json').unlink()
        with self.assertRaisesRegex(assemble.AssembleError, r'windows-x64\.exe\.update\.json is missing'):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')

    def test_merge_refuses_another_tag_commit_or_build(self):
        self.stage_all()
        path = self.release / 'release-input-windows-x64.json'
        original = json.loads(path.read_text())
        for key, value in (('tag', 'desktop-v0.2.0'), ('sourceCommit', 'b' * 40), ('buildType', 'qa'), ('componentBuild', True)):
            path.write_text(json.dumps(dict(original, **{key: value})))
            with self.subTest(key=key), self.assertRaises(assemble.AssembleError):
                assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')
        path.write_text(json.dumps(dict(original, extra=1)))
        with self.assertRaises(assemble.AssembleError):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')

    def test_merge_checks_digests(self):
        self.stage_all()
        (self.release / 'Crescent-Browser-v0.1.0-windows-x64.exe').write_bytes(b'changed')
        with self.assertRaises(assemble.AssembleError):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')

    def test_a_platform_that_staged_the_whole_input_is_refused(self):
        self.stage_all()
        (self.release / 'release-input.json').write_text('{}')
        with self.assertRaises(assemble.AssembleError):
            assemble.merge(self.release, TAG, COMMIT, 'macos,windows,linux')

    def test_adopt_needs_one_target(self):
        self.release.mkdir()
        (self.release / 'release-input.json').write_text(json.dumps({'targets': {'macos-arm64': {}, 'macos-x64': {}}}))
        with self.assertRaises(assemble.AssembleError):
            assemble.adopt('macos-arm64', self.release)

    def test_platform_lists(self):
        self.assertEqual(assemble.parse_platforms(' macos , linux '), ['macos', 'linux'])
        for text in ('', 'macos,macos', 'macos,android', ','):
            with self.subTest(text=text), self.assertRaises(assemble.AssembleError):
                assemble.parse_platforms(text)


class BuildRecord(unittest.TestCase):
    """A Windows or Linux installer is signed and staged only from the build the release names (build.json)."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def check(self, target, product, tag=TAG, commit=COMMIT):
        return assemble.check_build(product, target, tag, commit)

    def test_the_build_records_the_digest_of_what_it_hands_on(self):
        for target in TARGETS:
            with self.subTest(target=target):
                product = build_product(self.root, target)
                payload = product / assemble.PRODUCT_FILES[target]
                record = json.loads((product / 'build.json').read_text())
                self.assertEqual(record['payload'], {'file': payload.name, 'size': payload.stat().st_size,
                                                     'sha256': hashlib.sha256(payload.read_bytes()).hexdigest()})
                self.assertEqual(record['argsSha256'], hashlib.sha256((product / 'args.gn').read_bytes()).hexdigest())
                self.assertEqual(self.check(target, product), record)

    def test_another_release_is_refused_before_signing(self):
        for target in TARGETS:
            product = build_product(self.root / target, target)
            for tag, commit in ((TAG, 'b' * 40), ('desktop-v0.2.0', COMMIT), ('v0.1.0', COMMIT), (TAG, 'abc'),
                                ('browser-v0.1.0', COMMIT)):  # the first release's old name makes no new release
                with self.subTest(target=target, tag=tag, commit=commit), self.assertRaises(assemble.AssembleError):
                    self.check(target, product, tag, commit)
        with self.assertRaisesRegex(assemble.AssembleError, 'platform'):
            self.check('linux-x64', build_product(self.root / 'crossed', 'windows-x64'))

    def test_a_test_or_foreign_build_is_refused(self):
        cases = {'release': (False, 1, None), 'sourceCommit': ('b' * 40, None), 'version': (None, '0.2.0'),
                 'cpu': ('arm64',), 'platform': ('macos',)}
        for number, (key, value) in enumerate((key, value) for key, values in cases.items() for value in values):
            product = build_product(self.root / str(number), 'windows-x64', **{key: value})
            with self.subTest(key=key, value=value), self.assertRaisesRegex(assemble.AssembleError, key):
                self.check('windows-x64', product)

    def test_a_changed_payload_or_settings_file_is_refused(self):
        for target in TARGETS:
            product = build_product(self.root / target, target)
            payload = product / assemble.PRODUCT_FILES[target]
            original = payload.read_bytes()
            for what, change in (('changed', lambda: payload.write_bytes(original[:-1] + b'!')),
                                 ('longer', lambda: payload.write_bytes(original + b'!')),
                                 ('missing', payload.unlink),
                                 ('a link', lambda: (payload.unlink(), payload.symlink_to(product / 'args.gn')))):
                with self.subTest(target=target, what=what):
                    change()
                    with self.assertRaises(assemble.AssembleError):
                        self.check(target, product)
                    payload.unlink(missing_ok=True)
                    payload.write_bytes(original)
            self.check(target, product)
            (product / 'args.gn').write_text(OFFICIAL + 'extra = true\n')
            with self.assertRaisesRegex(assemble.AssembleError, 'args.gn'):
                self.check(target, product)

    def test_the_build_type_is_refused_before_signing_not_only_when_staging(self):
        # A record whose args.gn digest is right, for a build that is not an official non-component one.
        for target in TARGETS:
            for number, text in enumerate(('is_official_build = false\nis_component_build = false\n',
                                           'is_official_build = true\nis_component_build = true\n',
                                           'is_official_build = true\n', '')):
                product = build_product(self.root / f'{target}-{number}', target, text)
                with self.subTest(target=target, settings=text), self.assertRaisesRegex(assemble.AssembleError,
                                                                                         'official, non-component'):
                    self.check(target, product)
        with patch('sys.stderr', new_callable=io.StringIO) as errors:
            product = build_product(self.root / 'cli', 'macos-arm64', 'is_official_build = true\nis_component_build = true\n')
            self.assertEqual(assemble.main(['check-build', '--target', 'macos-arm64', '--product-dir', str(product),
                                            '--tag', TAG, '--commit', COMMIT]), 1)
        self.assertIn('official, non-component', errors.getvalue())

    def test_the_macos_app_archive_must_be_the_one_the_record_names(self):
        product = build_product(self.root, 'macos-arm64')
        record = json.loads((product / 'build.json').read_text())
        self.assertEqual(record['payload']['file'], 'crescent-macos-arm64-app.tar')
        self.assertEqual(self.check('macos-arm64', product, TAG, COMMIT)['platform'], 'macos')
        for tag, commit in (('desktop-v0.2.0', COMMIT), (TAG, 'b' * 40)):  # another version, another commit
            with self.subTest(tag=tag, commit=commit), self.assertRaises(assemble.AssembleError):
                self.check('macos-arm64', product, tag, commit)
        (product / 'crescent-macos-arm64-app.tar').write_bytes(b'another app')
        with self.assertRaisesRegex(assemble.AssembleError, 'not the file the build record names'):
            self.check('macos-arm64', product)
        with self.assertRaisesRegex(assemble.AssembleError, 'platform'):
            self.check('macos-arm64', build_product(self.root / 'windows', 'windows-x64'))

    def test_a_missing_or_incomplete_record_is_refused(self):
        product = build_product(self.root, 'windows-x64')
        record = json.loads((product / 'build.json').read_text())
        for text in (None, '', '[]', json.dumps({k: v for k, v in record.items() if k != 'payload'}),
                     json.dumps(dict(record, payload={'file': 'other.exe'}))):
            with self.subTest(text=text):
                (product / 'build.json').unlink(missing_ok=True)
                if text is not None:
                    (product / 'build.json').write_text(text)
                with self.assertRaises(assemble.AssembleError):
                    self.check('windows-x64', product)
        with self.assertRaisesRegex(assemble.AssembleError, 'no build job'):
            self.check('windows-arm64', product)

    def test_staging_needs_the_record_of_this_release(self):
        product = build_product(self.root, 'windows-x64', sourceCommit='b' * 40)
        staged = self.root / 'staged'
        arguments = ['windows-x64', product / 'mini_installer.exe', TAG, COMMIT, product / 'args.gn', staged]
        with self.assertRaisesRegex(assemble.AssembleError, 'build record'):
            assemble.fragment(*arguments)
        with self.assertRaisesRegex(assemble.AssembleError, 'sourceCommit'):
            assemble.fragment(*arguments, build_record=product / 'build.json')
        self.assertFalse(staged.exists())
        with patch('sys.stderr', new_callable=io.StringIO):
            self.assertEqual(assemble.main(['check-build', '--target', 'windows-x64', '--product-dir', str(product),
                                            '--tag', TAG, '--commit', COMMIT]), 1)
        # Signing changes the installer, so staging holds the record to the release and the settings, not to its bytes.
        product = build_product(self.root / 'good', 'windows-x64')
        (product / 'mini_installer.exe').write_bytes(b'MZ installer, now signed')
        data = assemble.fragment('windows-x64', product / 'mini_installer.exe', TAG, COMMIT, product / 'args.gn', staged,
                                 build_record=product / 'build.json')
        self.assertEqual(data['sourceCommit'], COMMIT)


class Source(unittest.TestCase):
    """tools/release/source.py, run in a throwaway repository with a main branch and tags."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.repo = Path(self.temp.name)
        env = dict(os.environ, GIT_AUTHOR_NAME='t', GIT_AUTHOR_EMAIL='t@example.com', GIT_COMMITTER_NAME='t',
                   GIT_COMMITTER_EMAIL='t@example.com', GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM='1')
        self.git_env = env

        def git(*args):
            return subprocess.run(['git', *args], cwd=self.repo, env=env, check=True, capture_output=True, text=True).stdout.strip()
        self.git_cmd = git
        git('init', '-q', '-b', 'main')
        git('commit', '-q', '--allow-empty', '-m', 'one')
        git('tag', TAG)
        self.on_main = git('rev-parse', 'HEAD')
        git('update-ref', 'refs/remotes/origin/main', 'HEAD')
        git('switch', '-q', '-c', 'side')
        git('commit', '-q', '--allow-empty', '-m', 'unmerged')
        git('tag', 'desktop-v0.2.0')
        self.off_main = git('rev-parse', 'HEAD')
        self.output = self.repo / 'github-output.txt'

    def tearDown(self):
        self.temp.cleanup()

    def run_source(self, **overrides):
        env = dict(self.git_env, GH_REPO='Crescent-Browser/crescent-browser', RELEASE_TAG=TAG, GITHUB_REF_TYPE='tag',
                   GITHUB_REF_NAME=TAG, GITHUB_SHA=self.on_main, PLATFORMS='macos,windows,linux', BUILD_NUMBER='7',
                   GITHUB_OUTPUT=str(self.output))
        env.update(overrides)
        return subprocess.run([sys.executable, '-B', str(ROOT / 'tools/release/source.py')], cwd=self.repo, env=env,
                              capture_output=True, text=True)

    def test_accepts_a_tag_on_main(self):
        result = self.run_source(PLATFORMS='macos,linux')
        self.assertEqual(result.returncode, 0, result.stderr)
        values = dict(line.split('=', 1) for line in self.output.read_text().splitlines())
        self.assertEqual(values['commit'], self.on_main)
        self.assertEqual(values['version'], '0.1.0')
        self.assertEqual(values['build'], '7')
        self.assertEqual(json.loads(values['platforms']), ['macos', 'linux'])
        self.assertEqual((values['macos'], values['windows'], values['linux']), ('true', 'false', 'true'))

    def test_only_a_desktop_tag_before_anything_else(self):
        for tag in ('v0.1.0', 'ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'desktop-v0.1', 'desktop-v0.1.0-rc1', 'Desktop-v0.1.0',
                    'xdesktop-v0.1.0', 'desktop-0.1.0', 'browser-v0.1', 'browser-v0.1.0-rc1'):
            with self.subTest(tag=tag):
                result = self.run_source(RELEASE_TAG=tag, GITHUB_REF_NAME=tag)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('desktop tag', result.stderr)
                self.assertNotIn('old name', result.stderr)
        for tag in ('browser-v0.1.0', 'browser-v0.2.0'):  # the first release's old name: a new release is never started under it
            with self.subTest(tag=tag):
                result = self.run_source(RELEASE_TAG=tag, GITHUB_REF_NAME=tag)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('desktop-vMAJOR.MINOR.PATCH', result.stderr)
                self.assertIn('browser-v* is the old name of the first release', result.stderr)
                self.assertFalse(self.output.exists())
        result = self.run_source(GH_REPO='someone/else')
        self.assertIn('desktop tag', result.stderr)

    def test_must_be_dispatched_from_the_tag(self):
        for overrides in ({'GITHUB_REF_TYPE': 'branch', 'GITHUB_REF_NAME': 'main'}, {'GITHUB_REF_NAME': 'desktop-v0.2.0'}):
            with self.subTest(overrides=overrides):
                result = self.run_source(**overrides)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('Use workflow from', result.stderr)

    def test_the_tag_commit_must_be_on_main_and_be_the_one_built(self):
        result = self.run_source(RELEASE_TAG='desktop-v0.2.0', GITHUB_REF_NAME='desktop-v0.2.0', GITHUB_SHA=self.off_main)
        self.assertIn('not on main', result.stderr)
        result = self.run_source(GITHUB_SHA=self.off_main)
        self.assertIn("not building the tag's commit", result.stderr)
        result = self.run_source(RELEASE_TAG='desktop-v0.3.0', GITHUB_REF_NAME='desktop-v0.3.0')
        self.assertIn('does not resolve', result.stderr)

    def test_platforms_and_build_number(self):
        for overrides in ({'PLATFORMS': 'macos,android'}, {'PLATFORMS': ''}, {'BUILD_NUMBER': '0'}, {'BUILD_NUMBER': '-3'},
                          {'BUILD_NUMBER': 'seven'}, {'BUILD_NUMBER': str(2 ** 53)}):
            with self.subTest(overrides=overrides):
                self.assertNotEqual(self.run_source(**overrides).returncode, 0)
        self.assertFalse(self.output.exists())


class AppImage(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def files_tar(self, names=('files/chrome', 'files/locales/en-US.pak', 'files/resources.pak', 'crescent-browser.png')):
        path = self.root / 'files.tar'
        with tarfile.open(path, 'w') as tar:
            for name in names:
                info = tarfile.TarInfo(name)
                data = name.encode()
                info.size, info.mode = len(data), 0o755
                tar.addfile(info, io.BytesIO(data))
        return path

    # Python 3.12, and the security releases before it, can filter what an archive extracts; without that nothing is.
    FILTERS = unittest.skipUnless(hasattr(tarfile, 'data_filter'), 'this Python has no archive filters: nothing is unpacked')

    def test_a_python_that_cannot_filter_an_archive_unpacks_nothing(self):
        tar = self.files_tar(('files/chrome', 'crescent-browser.png', 'files/../../../escaped'))
        unfiltered = SimpleNamespace(**{name: getattr(tarfile, name) for name in dir(tarfile)
                                        if name not in ('tar_filter', 'data_filter')})
        with patch.object(make_appimage, 'tarfile', unfiltered), \
                self.assertRaisesRegex(make_appimage.AppImageError, 'cannot filter'):
            make_appimage.make_appdir(tar, self.root / 'work/Crescent.AppDir')
        self.assertEqual(list(self.root.rglob('escaped')), [])
        self.assertFalse((self.root / 'work').exists())

    @FILTERS
    def test_the_filter_refuses_an_entry_that_climbs_out(self):
        with self.assertRaises(tarfile.TarError):
            make_appimage.make_appdir(self.files_tar(('files/chrome', 'crescent-browser.png', 'files/../../../escaped')),
                                      self.root / 'work/Crescent.AppDir')
        self.assertEqual(list(self.root.rglob('escaped')), [])

    @FILTERS
    def test_appdir_layout(self):
        appdir = make_appimage.make_appdir(self.files_tar(), self.root / 'work/Crescent.AppDir')
        self.assertTrue((appdir / 'usr/lib/crescent-browser/chrome').is_file())
        self.assertTrue((appdir / 'usr/lib/crescent-browser/locales/en-US.pak').is_file())
        self.assertTrue((appdir / 'crescent-browser.png').is_file())
        self.assertTrue(os.access(appdir / 'AppRun', os.X_OK))
        self.assertIn('usr/lib/crescent-browser/chrome', (appdir / 'AppRun').read_text())
        desktop = (appdir / 'crescent-browser.desktop').read_text()
        self.assertIn('Icon=crescent-browser\n', desktop)
        self.assertIn('Categories=Network;WebBrowser;\n', desktop)
        self.assertFalse((appdir / '.unpack').exists())

    def test_appdir_refusals(self):
        for names in (('files/resources.pak', 'crescent-browser.png'), ('files/chrome',),
                      ('files/chrome', 'crescent-browser.png', 'usr/bin/evil')):
            with self.subTest(names=names), self.assertRaises(make_appimage.AppImageError):
                make_appimage.make_appdir(self.files_tar(names), self.root / 'work/Crescent.AppDir')

    def test_tools_must_match_their_pins(self):
        payload = b'tool bytes'
        pins = {name: {'url': 'https://example.invalid/' + name, 'size': len(payload),
                       'sha256': hashlib.sha256(payload).hexdigest()} for name in make_appimage.TOOLS}
        with patch.dict(make_appimage.TOOLS, pins):
            paths = make_appimage.fetch_tools(self.root / 'tools', opener=lambda url: io.BytesIO(payload))
            self.assertEqual(set(paths), set(pins))
            self.assertTrue(all(os.access(p, os.X_OK) for p in paths.values()))
        with self.assertRaises(make_appimage.AppImageError):
            make_appimage.fetch_tools(self.root / 'other', opener=lambda url: io.BytesIO(b'something else'))
        self.assertEqual(list((self.root / 'other').iterdir()), [])  # nothing half-downloaded is kept

    def test_the_runtime_is_given_so_nothing_else_is_downloaded(self):
        command = make_appimage.appimagetool_command({'appimagetool': 'tool', 'runtime-x86_64': 'rt'}, 'AppDir', 'out.AppImage')
        self.assertEqual(command, ['tool', '--no-appstream', '--runtime-file', 'rt', 'AppDir', 'out.AppImage'])
        for pin in make_appimage.TOOLS.values():
            self.assertTrue(pin['url'].startswith('https://github.com/AppImage/'))
            self.assertRegex(pin['sha256'], r'^[0-9a-f]{64}$')

    @FILTERS
    def test_dry_run(self):
        with patch('sys.stdout', new_callable=io.StringIO) as stdout:
            code = make_appimage.main(['--files-tar', str(self.files_tar()), '--output', str(self.root / 'x.AppImage'),
                                       '--work-dir', str(self.root / 'work'), '--tools-dir', str(self.root / 'tools')])
        self.assertEqual(code, 0)
        self.assertIn('--runtime-file', stdout.getvalue())
        self.assertFalse((self.root / 'tools').exists())


if __name__ == '__main__':
    unittest.main()
