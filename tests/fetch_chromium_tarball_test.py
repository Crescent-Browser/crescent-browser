#!/usr/bin/env python3
"""Tests for tools/fetch_chromium_tarball.py on small synthetic tarballs; nothing is downloaded."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import fetch_chromium_tarball as fetch  # noqa: E402

VERSION = '1.2.3.4'
TOP = f'chromium-{VERSION}'
FILE = f'{TOP}-lite.tar.xz'
URL = 'https://commondatastorage.googleapis.com/chromium-browser-official/' + FILE


def add_file(archive, name, data=b'', mode=0o644):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mode = mode
    archive.addfile(info, io.BytesIO(data))


def add_special(archive, name, kind, linkname='', mode=0o644):
    info = tarfile.TarInfo(name)
    info.type = kind
    info.linkname = linkname
    info.mode = mode
    archive.addfile(info)


def make_tarball(path, members):
    """members: callables taking the open tar archive."""
    with tarfile.open(path, 'w:xz') as archive:
        add_file(archive, TOP + '/', b'')  # a directory entry written as an empty file is fine to skip
        for member in members:
            member(archive)
    return Path(path)


def good_members():
    return [
        lambda a: add_file(a, TOP + '/chrome/VERSION', b'MAJOR=1\n'),
        lambda a: add_file(a, TOP + '/BUILD.gn', b'# build\n'),
        lambda a: add_file(a, TOP + '/tools/run.sh', b'#!/bin/sh\n', mode=0o4755),  # setuid must not survive
        lambda a: add_special(a, TOP + '/link-in', tarfile.SYMTYPE, 'chrome/VERSION'),
    ]


def pin_for(path):
    data = Path(path).read_bytes()
    return {'version': VERSION, 'file': FILE, 'topDirectory': TOP, 'url': URL, 'hashesUrl': URL + '.hashes',
            'sha256': hashlib.sha256(data).hexdigest(), 'size': len(data)}


class FakeResponse:
    def __init__(self, data, status=200):
        self.data, self.status, self.pos = data, status, 0

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def read(self, count=-1):
        count = len(self.data) - self.pos if count is None or count < 0 else count
        chunk = self.data[self.pos:self.pos + count]
        self.pos += len(chunk)
        return chunk


def serving(data, honour_range=True, calls=None):
    def opener(request, timeout=60):
        if calls is not None:
            calls.append(dict(request.header_items()))
        range_header = request.get_header('Range')
        if range_header and honour_range:
            start = int(range_header.split('=')[1].rstrip('-'))
            return FakeResponse(data[start:], 206)
        return FakeResponse(data, 200)
    return opener


class PinTests(unittest.TestCase):
    def test_real_pin_is_valid_and_matches_the_chromium_pin(self):
        pin = fetch.load_pin()
        target = json.loads((ROOT / 'tools/chromium-target.json').read_text())
        self.assertRegex(pin['sha256'], r'^[0-9a-f]{64}$')
        if target.get('channel') in ('Stable', 'Extended'):  # only those have a lite tarball: the pin must be this build
            self.assertEqual(pin['version'], target['version'])
        else:  # a Dev, Beta or Canary build has none, so the pin stays on an older build, and the tool says so
            key = lambda version: tuple(int(part) for part in version.split('.'))
            self.assertLessEqual(key(pin['version']), key(target['version']))

    def _pin_file(self, **changes):
        pin = {'version': VERSION, 'file': FILE, 'topDirectory': TOP, 'url': URL, 'hashesUrl': URL + '.hashes',
               'sha256': 'a' * 64, 'size': 10}
        pin.update(changes)
        handle = tempfile.NamedTemporaryFile('w', suffix='.json', delete=False)
        self.addCleanup(lambda: Path(handle.name).unlink())
        json.dump(pin, handle)
        handle.close()
        return handle.name

    def test_a_good_pin_loads(self):
        self.assertEqual(fetch.load_pin(self._pin_file())['file'], FILE)

    def test_bad_pins_are_refused(self):
        for changes in (
                {'url': URL.replace('https', 'http')},
                {'url': URL.replace('commondatastorage.googleapis.com', 'evil.example')},
                {'url': URL + '?x=1'},
                {'url': URL.replace(FILE, 'other.tar.xz')},
                {'url': 'https://user:pw@commondatastorage.googleapis.com/chromium-browser-official/' + FILE},
                {'hashesUrl': 'https://commondatastorage.googleapis.com/chromium-browser-official/x.hashes'},
                {'file': 'chromium-9.9.9.9-lite.tar.xz'},
                {'topDirectory': 'elsewhere'},
                {'sha256': 'xyz'},
                {'sha256': 'A' * 64},
                {'size': 0},
                {'size': '10'},
                {'version': '1.2'}):
            with self.assertRaises(fetch.TarballError, msg=str(changes)):
                fetch.load_pin(self._pin_file(**changes))

    def test_a_file_address_is_for_the_tests_only(self):
        with self.assertRaises(fetch.TarballError):
            fetch.check_address('file:///tmp/x.tar.xz', 'x.tar.xz')

    def test_parse_hashes(self):
        text = ('md5  aa  other.tar.xz\nsha256  ' + 'b' * 64 + f'  {FILE}\nsha1  cc  {FILE}\njunk\n')
        found = fetch.parse_hashes(text, FILE)
        self.assertEqual(found, {'sha256': 'b' * 64, 'sha1': 'cc'})
        self.assertEqual(fetch.parse_hashes('sha256 dd other', FILE), {})


class DownloadTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-tarball-test-')
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)
        self.tarball = make_tarball(self.dir / 'made.tar.xz', good_members())
        self.data = self.tarball.read_bytes()
        self.pin = pin_for(self.tarball)
        self.dest = self.dir / 'dest'
        self.logs = []

    def test_download_verifies_and_names_the_file_last(self):
        path = fetch.download(self.pin, self.dest, serving(self.data), log=self.logs.append)
        self.assertEqual(path.read_bytes(), self.data)
        self.assertFalse((self.dest / (FILE + '.part')).exists())

    def test_a_wrong_hash_never_gets_the_name(self):
        pin = dict(self.pin, sha256='0' * 64)
        with self.assertRaises(fetch.TarballError):
            fetch.download(pin, self.dest, serving(self.data), log=self.logs.append)
        self.assertFalse((self.dest / FILE).exists())

    def test_a_wrong_size_is_refused(self):
        pin = dict(self.pin, size=self.pin['size'] + 1)
        with self.assertRaises(fetch.TarballError):
            fetch.download(pin, self.dest, serving(self.data), log=self.logs.append)

    def test_more_bytes_than_the_pin_stop_the_download(self):
        pin = dict(self.pin, size=len(self.data) - 5)
        with self.assertRaises(fetch.TarballError):
            fetch.download(pin, self.dest, serving(self.data), log=self.logs.append)
        self.assertFalse((self.dest / FILE).exists())

    def test_resume_keeps_what_was_downloaded(self):
        self.dest.mkdir()
        (self.dest / (FILE + '.part')).write_bytes(self.data[:100])
        calls = []
        path = fetch.download(self.pin, self.dest, serving(self.data, calls=calls), log=self.logs.append)
        self.assertEqual(path.read_bytes(), self.data)
        self.assertEqual(calls[0]['Range'], 'bytes=100-')

    def test_a_server_that_ignores_the_range_starts_again(self):
        self.dest.mkdir()
        (self.dest / (FILE + '.part')).write_bytes(self.data[:100])
        path = fetch.download(self.pin, self.dest, serving(self.data, honour_range=False), log=self.logs.append)
        self.assertEqual(path.read_bytes(), self.data)

    def test_a_corrupt_part_file_fails_verification_not_silently(self):
        self.dest.mkdir()
        (self.dest / (FILE + '.part')).write_bytes(b'x' * 100)
        with self.assertRaises(fetch.TarballError):
            fetch.download(self.pin, self.dest, serving(self.data), log=self.logs.append)

    def test_a_verified_file_is_not_fetched_again(self):
        self.dest.mkdir()
        (self.dest / FILE).write_bytes(self.data)
        calls = []
        fetch.download(self.pin, self.dest, serving(self.data, calls=calls), log=self.logs.append)
        self.assertEqual(calls, [])

    def test_a_damaged_file_is_replaced(self):
        self.dest.mkdir()
        (self.dest / FILE).write_bytes(b'damaged')
        path = fetch.download(self.pin, self.dest, serving(self.data), log=self.logs.append)
        self.assertEqual(path.read_bytes(), self.data)


class ExtractTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-tarball-test-')
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)

    def extract(self, members, name='t.tar.xz'):
        tarball = make_tarball(self.dir / name, members)
        return fetch.extract(tarball, self.dir / ('out-' + name), TOP, log=lambda *_: None)

    def test_a_good_tarball_extracts_without_its_top_directory(self):
        self.extract(good_members())
        out = self.dir / 'out-t.tar.xz'
        self.assertEqual((out / 'chrome/VERSION').read_text(), 'MAJOR=1\n')
        self.assertTrue((out / 'link-in').is_symlink())
        self.assertEqual(json.loads((out / '.crescent-source.json').read_text())['kind'], 'tarball')

    def test_setuid_and_group_bits_do_not_survive(self):
        self.extract(good_members())
        mode = (self.dir / 'out-t.tar.xz/tools/run.sh').stat().st_mode & 0o7777
        self.assertEqual(mode & 0o7000, 0)

    def test_unsafe_members_are_refused(self):
        cases = {
            'dotdot': lambda a: add_file(a, TOP + '/../escape', b'x'),
            'dotdot-inside': lambda a: add_file(a, TOP + '/a/../../escape', b'x'),
            'absolute': lambda a: add_file(a, '/etc/escape', b'x'),
            'outside-top': lambda a: add_file(a, 'other/escape', b'x'),
            'symlink-up': lambda a: add_special(a, TOP + '/l', tarfile.SYMTYPE, '../../escape'),
            'symlink-absolute': lambda a: add_special(a, TOP + '/l', tarfile.SYMTYPE, '/etc/passwd'),
            'symlink-deep': lambda a: add_special(a, TOP + '/a/b/l', tarfile.SYMTYPE, '../../../x'),
            'hardlink-out': lambda a: add_special(a, TOP + '/h', tarfile.LNKTYPE, '/etc/passwd'),
            'hardlink-up': lambda a: add_special(a, TOP + '/h', tarfile.LNKTYPE, TOP + '/../x'),
            'device': lambda a: add_special(a, TOP + '/dev', tarfile.CHRTYPE),
            'pipe': lambda a: add_special(a, TOP + '/fifo', tarfile.FIFOTYPE),
        }
        for label, member in cases.items():
            with self.subTest(label), self.assertRaises(fetch.TarballError):
                self.extract([member], name=f'{label}.tar.xz')
            self.assertFalse((self.dir / 'escape').exists(), label)

    def test_a_safe_symlink_inside_the_tree_is_kept(self):
        self.extract([lambda a: add_file(a, TOP + '/d/real', b'x'),
                      lambda a: add_special(a, TOP + '/d/ok', tarfile.SYMTYPE, 'real'),
                      lambda a: add_special(a, TOP + '/up', tarfile.SYMTYPE, 'd/real')], name='ok.tar.xz')

    def test_a_folder_that_is_not_empty_is_refused(self):
        tarball = make_tarball(self.dir / 'a.tar.xz', good_members())
        target = self.dir / 'taken'
        target.mkdir()
        (target / 'keep').write_text('mine')
        with self.assertRaises(fetch.TarballError):
            fetch.extract(tarball, target, TOP, log=lambda *_: None)
        self.assertEqual((target / 'keep').read_text(), 'mine')

    def test_too_many_members_are_refused(self):
        original = fetch.MAX_MEMBERS
        fetch.MAX_MEMBERS = 3
        self.addCleanup(lambda: setattr(fetch, 'MAX_MEMBERS', original))
        with self.assertRaises(fetch.TarballError):
            self.extract(good_members(), name='many.tar.xz')

    def test_too_many_bytes_are_refused(self):
        original = fetch.MAX_EXTRACTED_BYTES
        fetch.MAX_EXTRACTED_BYTES = 4
        self.addCleanup(lambda: setattr(fetch, 'MAX_EXTRACTED_BYTES', original))
        with self.assertRaises(fetch.TarballError):
            self.extract(good_members(), name='big.tar.xz')


class CommandTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='crescent-tarball-test-')
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)
        self.tarball = make_tarball(self.dir / 'made.tar.xz', good_members())
        self.data = self.tarball.read_bytes()
        pin = pin_for(self.tarball)
        self.pin_file = self.dir / 'pin.json'
        self.pin_file.write_text(json.dumps(pin))
        self.dest = self.dir / 'dest'

    def run_main(self, *args, opener=None):
        return fetch.main(['--pin', str(self.pin_file), '--dest', str(self.dest), '--min-free-gib', '0', *args],
                          opener=opener or serving(self.data))

    def test_the_default_is_a_plan_and_writes_nothing(self):
        self.assertEqual(self.run_main(), 0)
        self.assertFalse(self.dest.exists())

    def test_a_tarball_of_another_version_than_the_stack_is_flagged(self):
        flagged = io.StringIO()
        with contextlib.redirect_stdout(flagged):
            self.run_main()
        self.assertIn('Do not build this tree with the stack', flagged.getvalue())  # the test pin is 1.2.3.4
        target = self.dir / 'target.json'
        target.write_text(json.dumps({'version': VERSION}))
        self.assertEqual(fetch.pinned_chromium_version(target), VERSION)
        self.assertIsNone(fetch.pinned_chromium_version(self.dir / 'missing.json'))
        target.write_text('not json')
        self.assertIsNone(fetch.pinned_chromium_version(target))

    def test_not_enough_disk_refuses_before_writing(self):
        original = fetch.free_bytes
        fetch.free_bytes = lambda path: 10
        self.addCleanup(lambda: setattr(fetch, 'free_bytes', original))
        self.assertEqual(self.run_main('--execute'), 2)
        self.assertFalse(self.dest.exists())

    def test_execute_downloads_verifies_and_extracts(self):
        self.assertEqual(self.run_main('--execute'), 0)
        self.assertTrue((self.dest / FILE).is_file())
        self.assertEqual((self.dest / 'src/BUILD.gn').read_text(), '# build\n')

    def test_download_only_does_not_extract(self):
        self.assertEqual(self.run_main('--execute', '--download-only'), 0)
        self.assertTrue((self.dest / FILE).is_file())
        self.assertFalse((self.dest / 'src').exists())

    def test_verify_only(self):
        self.run_main('--execute', '--download-only')
        self.assertEqual(self.run_main('--verify-only'), 0)
        (self.dest / FILE).write_bytes(self.data[:-1] + b'!')
        self.assertEqual(self.run_main('--verify-only'), 2)

    def test_check_pin_compares_with_the_published_hashes(self):
        pin = json.loads(self.pin_file.read_text())

        def hashes(sha):
            return lambda request, timeout=60: FakeResponse(f'sha256  {sha}  {FILE}\n'.encode())
        self.assertEqual(self.run_main('--check-pin', opener=hashes(pin['sha256'])), 0)
        self.assertEqual(self.run_main('--check-pin', opener=hashes('f' * 64)), 2)

    def test_compare_tree(self):
        self.run_main('--execute')
        checkout = self.dir / 'checkout'
        (checkout / 'chrome').mkdir(parents=True)
        (checkout / 'chrome/VERSION').write_text('MAJOR=1\n')
        (checkout / 'BUILD.gn').write_text('# build\n')
        (checkout / 'tools').mkdir()
        (checkout / 'tools/run.sh').write_text('#!/bin/sh\n')
        compared, differing, names = fetch.compare_tree(self.dest / 'src', checkout, sample=10)
        self.assertEqual((compared, differing), (3, 0))
        (checkout / 'BUILD.gn').write_text('# changed\n')
        compared, differing, names = fetch.compare_tree(self.dest / 'src', checkout, sample=10)
        self.assertEqual((compared, differing, names), (3, 1, ['BUILD.gn']))
        self.assertEqual(self.run_main('--compare-tree', str(checkout)), 1)


if __name__ == '__main__':
    unittest.main()
