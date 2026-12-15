"""Tests for tools/bump_chromium_pin.py: no network, no repository files are written."""
import argparse
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import bump_chromium_pin as bump  # noqa: E402

SHA = 'a' * 40
OTHER = 'b' * 40
PIN = {'version': '157.0.8103.51', 'revision': '0' * 40, 'repository': 'https://example.invalid/src.git', 'releaseFeed': 'x',
       'verifiedOn': '2026-11-10', 'depotToolsRevision': 'c' * 40, 'status': 'old'}
HASHES = ('md5  ' + '1' * 32 + '  chromium-160.0.8300.5-lite.tar.xz\n'
          'sha256  ' + 'e' * 64 + '  chromium-160.0.8300.5-lite.tar.xz\n'
          'sha256  ' + 'f' * 64 + '  chromium-160.0.8300.5.tar.xz\n')


def args(**kwargs):
    base = dict(version=None, latest=False, milestone=None, channel=None, track=None, no_tarball=False)
    base.update(kwargs)
    return argparse.Namespace(**base)


def releases(*items):
    return [{'version': v, 'milestone': int(v.split('.')[0]), 'channel': c, 'hashes': {'chromium': h}} for v, c, h in items]


class Plan(unittest.TestCase):
    def target(self, version, pin=None, **kwargs):
        return bump.plan_target(pin or PIN, version, kwargs.get('milestone'), kwargs.get('channel'), kwargs.get('track'),
                                lambda v: SHA, '2026-12-02')

    def test_same_milestone_bump_keeps_unrelated_fields(self):
        new = self.target('157.0.8103.81')
        self.assertEqual((new['version'], new['revision'], new['milestone']), ('157.0.8103.81', SHA, 157))
        for key in ('repository', 'depotToolsRevision'):
            self.assertEqual(new[key], PIN[key])
        self.assertEqual(new['verifiedOn'], '2026-12-02')
        self.assertIn('not yet verified', new['status'])
        self.assertEqual(PIN['status'], 'old')  # the input is not changed

    def test_a_milestone_change_needs_to_be_asked_for(self):
        with self.assertRaisesRegex(bump.BumpError, '--milestone 160'):
            self.target('160.0.8171.0')
        new = self.target('160.0.8171.0', milestone=160, channel='Dev', track='extended')
        self.assertEqual((new['milestone'], new['channel'], new['track']), (160, 'Dev', 'extended'))
        self.assertIn('channel=Dev', new['releaseFeed'])

    def test_a_wrong_milestone_flag_is_refused(self):
        with self.assertRaisesRegex(bump.BumpError, 'does not match'):
            self.target('160.0.8171.0', milestone=159)

    def test_the_pinned_milestone_is_kept_once_recorded(self):
        pin = dict(PIN, milestone=160, version='160.0.8171.0', channel='Dev', track='extended')
        self.assertEqual(self.target('160.0.8190.2', pin)['version'], '160.0.8190.2')
        with self.assertRaisesRegex(bump.BumpError, 'milestone 161'):
            self.target('161.0.1.0', pin)

    def test_bad_input(self):
        for version in ('160', '160.0.1', 'x.y.z.w', '160.0.1.0-rc'):
            with self.subTest(version=version), self.assertRaises(bump.BumpError):
                self.target(version, milestone=160)
        with self.assertRaises(bump.BumpError):
            self.target('157.0.8103.81', channel='Nightly')
        with self.assertRaises(bump.BumpError):
            self.target('157.0.8103.81', track='lts')
        with self.assertRaisesRegex(bump.BumpError, '40-character'):
            bump.plan_target(PIN, '157.0.8103.81', None, None, None, lambda v: 'tooshort', 'd')


class Run(unittest.TestCase):
    def go(self, namespace, pin=PIN, feed=None, **kwargs):
        return bump.run(namespace, pin, {'version': '157.0.8103.51'}, fetch_json=lambda url: feed or [],
                        fetch_text=lambda url: HASHES, head_size=lambda url: 991107672, resolve=lambda v: kwargs.get('sha', SHA),
                        today='2026-12-02')

    def test_latest_takes_the_newest_build_of_the_pinned_milestone_on_the_channel(self):
        feed = releases(('157.0.8103.79', 'Stable', OTHER), ('158.0.8127.90', 'Stable', OTHER), ('157.0.8103.81', 'Stable', SHA),
                        ('157.0.8103.9', 'Stable', OTHER), ('157.0.9999.1', 'Beta', OTHER))
        target, tarball, notes = self.go(args(latest=True, no_tarball=True), feed=feed)
        self.assertEqual(target['version'], '157.0.8103.81')  # numeric, not alphabetic: .81 beats .9
        self.assertIsNone(tarball)
        self.assertTrue(any('newest Stable build of milestone 157' in n for n in notes))

    def test_latest_never_crosses_a_milestone_by_itself(self):
        feed = releases(('158.0.8127.90', 'Stable', SHA))
        with self.assertRaisesRegex(bump.BumpError, 'lists no milestone 157'):
            self.go(args(latest=True), feed=feed)

    def test_latest_checks_chromiumdash_against_the_tag(self):
        feed = releases(('157.0.8103.81', 'Stable', OTHER))
        with self.assertRaisesRegex(bump.BumpError, 'tag on the server'):
            self.go(args(latest=True), feed=feed)

    def test_version_and_latest_together_are_refused(self):
        with self.assertRaises(bump.BumpError):
            self.go(args(latest=True, version='157.0.8103.81'))
        with self.assertRaises(bump.BumpError):
            self.go(args())

    def test_tarball_pin_comes_from_the_hashes_file_for_release_channels_only(self):
        pin = dict(PIN, milestone=160, channel='Extended', track='extended', version='160.0.8300.1')
        target, tarball, _ = self.go(args(version='160.0.8300.5'), pin=pin)
        self.assertEqual(tarball['sha256'], 'e' * 64)  # not the other file's hash
        self.assertEqual((tarball['file'], tarball['size'], tarball['topDirectory']),
                         ('chromium-160.0.8300.5-lite.tar.xz', 991107672, 'chromium-160.0.8300.5'))
        self.assertTrue(tarball['url'].startswith('https://commondatastorage.googleapis.com/chromium-browser-official/'))
        dev = dict(pin, channel='Dev')
        _, none, notes = self.go(args(version='160.0.8171.0'), pin=dev)
        self.assertIsNone(none)
        self.assertTrue(any('no lite tarball for the Dev channel' in n for n in notes))

    def test_a_hashes_file_without_the_hash_is_an_error(self):
        pin = dict(PIN, channel='Stable')
        with self.assertRaisesRegex(bump.BumpError, 'No sha256'):
            bump.run(args(version='157.0.8103.81'), pin, {}, fetch_text=lambda url: 'md5  x  other.tar.xz\n',
                     head_size=lambda url: 1, resolve=lambda v: SHA, today='d')


class Cli(unittest.TestCase):
    def files(self, directory):
        target, tarball = Path(directory) / 'target.json', Path(directory) / 'tarball.json'
        target.write_text(json.dumps(PIN))
        return target, tarball

    def test_dry_run_writes_nothing_and_write_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            target, tarball = self.files(directory)
            injected = dict(fetch_json=lambda u: [], fetch_text=lambda u: HASHES, head_size=lambda u: 1, resolve=lambda v: SHA)
            common = ['--version', '157.0.8103.81', '--no-tarball', '--target', str(target), '--tarball', str(tarball)]
            self.assertEqual(bump.main(common, **injected), 0)
            self.assertEqual(json.loads(target.read_text()), PIN)
            self.assertEqual(bump.main(common + ['--write'], **injected), 0)
            written = json.loads(target.read_text())
            self.assertEqual((written['version'], written['revision']), ('157.0.8103.81', SHA))
            self.assertFalse(tarball.exists())

    def test_errors_exit_nonzero_and_leave_the_files(self):
        with tempfile.TemporaryDirectory() as directory:
            target, tarball = self.files(directory)
            code = bump.main(['--version', '160.0.8171.0', '--target', str(target), '--tarball', str(tarball), '--write'],
                             resolve=lambda v: SHA)
            self.assertEqual(code, 1)
            self.assertEqual(json.loads(target.read_text()), PIN)

    def test_a_failed_write_changes_neither_file(self):
        with tempfile.TemporaryDirectory() as directory:
            target, _ = self.files(directory)
            missing_folder = Path(directory) / 'nowhere' / 'tarball.json'  # its temporary file cannot be created
            pin = dict(PIN, channel='Stable')
            target.write_text(json.dumps(pin))
            injected = dict(fetch_json=lambda u: [], fetch_text=lambda u: HASHES, head_size=lambda u: 1, resolve=lambda v: SHA)
            code = bump.main(['--version', '157.0.8103.81', '--target', str(target), '--tarball', str(missing_folder), '--write'],
                             **injected)
            self.assertEqual(code, 1)
            self.assertEqual(json.loads(target.read_text()), pin)  # the pin did not move without the tarball pin
            self.assertEqual(list(Path(directory).glob('*.tmp')), [])

    def test_a_move_that_fails_after_the_first_one_puts_the_first_back(self):
        with tempfile.TemporaryDirectory() as directory:
            first, second = Path(directory) / 'one.json', Path(directory) / 'two.json'
            first.write_text('old one')
            second.write_text('old two')
            real = bump.os.replace
            calls = []

            def flaky(source, destination):
                calls.append(destination)
                if len(calls) == 2:
                    raise OSError(5, 'disk error')
                return real(source, destination)
            bump.os.replace = flaky
            try:
                with self.assertRaises(OSError):
                    bump.write_all({first: 'new one', second: 'new two'})
            finally:
                bump.os.replace = real
            self.assertEqual((first.read_text(), second.read_text()), ('old one', 'old two'))
            self.assertEqual(list(Path(directory).glob('*.tmp')), [])

    def test_a_partial_temporary_file_is_cleaned_up(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / 'one.json'
            target.write_text('old')
            real = Path.write_text

            def failing(self, text, *args, **kwargs):
                if self.name.endswith('.tmp'):
                    real(self, text[:2])  # a partial write, then the failure
                    raise OSError(28, 'No space left on device')
                return real(self, text, *args, **kwargs)
            Path.write_text = failing
            try:
                with self.assertRaises(OSError):
                    bump.write_all({target: 'new content'})
            finally:
                Path.write_text = real
            self.assertEqual(target.read_text(), 'old')
            self.assertEqual(list(Path(directory).glob('*.tmp')), [])

    def test_the_real_pin_is_a_valid_starting_point(self):
        pin = json.loads((ROOT / 'tools/chromium-target.json').read_text())
        self.assertRegex(pin['revision'], r'^[0-9a-f]{40}$')
        self.assertIsNotNone(bump.VERSION.fullmatch(pin['version']))


if __name__ == '__main__':
    unittest.main()
