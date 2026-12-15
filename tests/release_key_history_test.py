"""A pinned-key file only grows (tools/release/key_history.py), and the filter-list pins keep to the device's limit.

The keys here are random 32-byte values, public-key-sized and held by nobody: nothing in this file signs, and no private key
is made. The git checks run in a temporary repository."""
import base64
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/release'))
import filter_list_manifest as fl  # noqa: E402
import key_history  # noqa: E402
import update_manifest as um  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
UPDATE, LISTS = 'release/update-signing-keys.json', 'release/filter-list-signing-keys.json'


def material():
    return base64.b64encode(os.urandom(32)).decode()


def key_file(*entries):
    return json.dumps({'schemaVersion': 1, 'keys': [{'keyId': key_id, 'publicKey': public, 'status': status}
                                                      for key_id, public, status in entries]}, indent=2) + '\n'


class CheckKeyChange(unittest.TestCase):
    def setUp(self):
        self.old, self.current, self.spare = material(), material(), material()

    def load(self, *entries):
        return um.load_keys(key_file(*entries).encode())

    def change(self, before, after):
        return um.check_key_change(self.load(*before), self.load(*after))

    def test_nothing_changing_adding_a_key_and_retiring_one_are_allowed(self):
        old = ('crescent-old', self.old, 'active')
        self.change([old], [old])
        self.change([old], [old, ('crescent-next', self.current, 'active')])
        self.change([old], [('crescent-old', self.old, 'retired'), ('crescent-next', self.current, 'active')])
        self.change([('crescent-old', self.old, 'retired'), ('crescent-next', self.current, 'active')],
                    [('crescent-old', self.old, 'retired'), ('crescent-next', self.current, 'retired'),
                     ('crescent-third', self.spare, 'active')])

    def test_a_retired_key_is_not_made_active_again(self):
        with self.assertRaises(ValueError) as raised:
            self.change([('crescent-old', self.old, 'retired'), ('crescent-next', self.current, 'active')],
                        [('crescent-old', self.old, 'active'), ('crescent-next', self.current, 'active')])
        self.assertIn('stays retired', str(raised.exception))

    def test_a_key_is_not_removed_whatever_its_status(self):
        for status in ('retired', 'active'):
            with self.subTest(status=status), self.assertRaises(ValueError) as raised:
                self.change([('crescent-old', self.old, status), ('crescent-next', self.current, 'active')],
                            [('crescent-next', self.current, 'active')])
            self.assertIn('never removed', str(raised.exception))

    def test_a_key_id_is_not_given_other_key_material(self):
        with self.assertRaises(ValueError) as raised:
            self.change([('crescent-old', self.old, 'active')], [('crescent-old', self.spare, 'active')])
        self.assertIn('other key material', str(raised.exception))

    def test_a_retired_key_does_not_come_back_under_a_new_id(self):
        with self.assertRaises(ValueError):
            self.change([('crescent-old', self.old, 'retired'), ('crescent-next', self.current, 'active')],
                        [('crescent-renamed', self.old, 'active'), ('crescent-next', self.current, 'active')])


class FilterListLimit(unittest.TestCase):
    """The Python loader accepts no file the device's loader refuses for its length."""

    def entries(self, count):
        return [(f'crescent-list-{n}', material(), 'active' if n == 0 else 'retired') for n in range(count)]

    def test_the_limit_is_the_devices(self):
        native = re.search(r'constexpr size_t kMaxKeys = (\d+);', (ROOT / 'native/core/filter_list/manifest.cc').read_text())
        self.assertIsNotNone(native, 'kMaxKeys is no longer declared the way this test reads it')
        self.assertEqual(fl.MAX_KEYS, int(native.group(1)))

    def test_as_many_keys_as_the_device_reads_are_pinned_and_one_more_is_refused(self):
        self.assertEqual(len(fl.load_keys(key_file(*self.entries(fl.MAX_KEYS)).encode())), fl.MAX_KEYS)
        more = key_file(*self.entries(fl.MAX_KEYS + 1)).encode()
        self.assertEqual(len(um.load_keys(more)), fl.MAX_KEYS + 1)  # the app-update list may be longer: this limit is the lists'
        with self.assertRaises(ValueError) as raised:
            fl.load_keys(more)
        self.assertIn(f'at most {fl.MAX_KEYS}', str(raised.exception))

    def test_the_limit_counts_retired_keys_and_active_ones_alike(self):
        two_active = [(f'crescent-list-{n}', material(), 'active') for n in range(2)]
        three_retired = [(f'crescent-list-r{n}', material(), 'retired') for n in range(fl.MAX_KEYS - 1)]
        with self.assertRaises(ValueError):
            fl.load_keys(key_file(*two_active, *three_retired).encode())


class History(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='crescent-key-history-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.old, self.current, self.spare = material(), material(), material()
        self.git('init', '-q')
        (self.root / 'release').mkdir()
        self.write(UPDATE, key_file(('crescent-old', self.old, 'retired'), ('crescent-update-key', self.current, 'active')))
        self.write(LISTS, key_file(('crescent-list-old', material(), 'retired'), ('crescent-list-key', material(), 'active')))
        self.git('add', '.')
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'commit.gpgsign=false', 'commit', '-q', '-m', 'base')
        self.base = self.git('rev-parse', 'HEAD').stdout.strip()

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), *args], capture_output=True, text=True, check=True)

    def write(self, name, text):
        (self.root / name).write_text(text)

    def problems(self, base=None):
        return key_history.problems(self.root, base or self.base)

    def test_an_unchanged_checkout_is_clean(self):
        self.assertEqual(self.problems(), [])
        self.assertEqual(key_history.main(['--root', str(self.root), '--base', self.base]), 0)

    def test_a_retired_key_marked_active_again_is_refused_in_either_file(self):
        for name, retired in ((UPDATE, 'crescent-old'), (LISTS, 'crescent-list-old')):
            with self.subTest(name=name):
                data = json.loads((self.root / name).read_text())
                for entry in data['keys']:
                    if entry['keyId'] == retired:
                        entry['status'] = 'active'
                self.write(name, json.dumps(data))
                found = self.problems()
                self.assertEqual(len(found), 1, found)
                self.assertIn(f'{name}: ', found[0])
                self.assertIn('stays retired', found[0])
                self.assertEqual(key_history.main(['--root', str(self.root), '--base', self.base]), 1)
                self.git('checkout', '--', name)

    def test_a_key_that_is_retired_and_a_new_one_pinned_is_clean(self):
        self.write(UPDATE, key_file(('crescent-old', self.old, 'retired'), ('crescent-update-key', self.current, 'retired'),
                                    ('crescent-next', self.spare, 'active')))
        self.assertEqual(self.problems(), [])

    def test_a_removed_key_a_changed_key_and_a_deleted_file_are_refused(self):
        self.write(UPDATE, key_file(('crescent-update-key', self.current, 'active')))
        self.assertIn('never removed', ' '.join(self.problems()))
        self.write(UPDATE, key_file(('crescent-old', self.old, 'retired'), ('crescent-update-key', self.spare, 'active')))
        self.assertIn('other key material', ' '.join(self.problems()))
        self.git('checkout', '--', UPDATE)
        (self.root / LISTS).unlink()
        self.assertIn('is gone', ' '.join(self.problems()))

    def test_a_file_that_is_new_only_has_to_be_valid(self):
        self.git('rm', '-q', '-f', LISTS)
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'commit.gpgsign=false', 'commit', '-q', '-m', 'none')
        base = self.git('rev-parse', 'HEAD').stdout.strip()
        self.write(LISTS, key_file(('crescent-list-key', material(), 'active')))
        self.assertEqual(self.problems(base), [])
        self.write(LISTS, key_file(*[(f'crescent-list-{n}', material(), 'active' if n == 0 else 'retired') for n in range(5)]))
        self.assertIn(f'at most {fl.MAX_KEYS}', ' '.join(self.problems(base)))

    def test_a_base_that_cannot_be_read_is_a_failure_not_a_pass(self):
        self.assertIn('not a commit', ' '.join(self.problems('no-such-revision')))
        self.assertEqual(key_history.main(['--root', str(self.root), '--base', 'no-such-revision']), 1)


    # Anything git cannot answer is a failure, never an absent file (a read error once passed as "the file did not exist").
    def failing(self, *words):
        real = key_history.git

        def git(root, *args):
            if all(word in args for word in words):
                return subprocess.CompletedProcess(args, 128, b'', b'fatal: unable to read tree (simulated)')
            return real(root, *args)

        return mock.patch.object(key_history, 'git', git)

    def test_a_failure_to_list_the_base_is_a_problem_for_each_file_even_when_the_files_are_unchanged(self):
        with self.failing('ls-tree'):
            found = self.problems()
        self.assertEqual(len(found), 2, found)
        self.assertTrue(all('could not look for' in line and 'simulated' in line for line in found), found)
        with self.failing('ls-tree'):
            self.assertEqual(key_history.main(['--root', str(self.root), '--base', self.base]), 1)

    def test_an_answer_that_is_neither_the_file_nor_nothing_is_a_problem(self):
        real = key_history.git

        def git(root, *args):
            if 'ls-tree' in args:
                return subprocess.CompletedProcess(args, 0, b'release/other.json\0release/more.json\0', b'')
            return real(root, *args)

        with mock.patch.object(key_history, 'git', git):
            found = self.problems()
        self.assertEqual(len(found), 2, found)
        self.assertTrue(all('not one file or none' in line for line in found), found)

    def test_a_failure_to_read_the_file_at_the_base_is_a_problem(self):
        with self.failing('show'):
            found = self.problems()
        self.assertEqual(len(found), 2, found)
        self.assertTrue(all('could not be read' in line for line in found), found)

    def test_git_that_cannot_run_is_a_problem(self):
        with mock.patch.object(subprocess, 'run', side_effect=FileNotFoundError('no git here')):
            found = self.problems()
        self.assertEqual(len(found), 1, found)
        self.assertIn('not a commit', found[0])  # the base cannot even be looked up

    def test_a_file_that_is_absent_at_the_base_is_still_only_new(self):
        self.git('rm', '-q', '-f', LISTS)
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'commit.gpgsign=false', 'commit', '-q', '-m', 'none')
        base = self.git('rev-parse', 'HEAD').stdout.strip()
        self.write(LISTS, key_file(('crescent-list-key', material(), 'active')))
        self.assertEqual(self.problems(base), [])


class Wiring(unittest.TestCase):
    def test_a_pull_request_is_checked_against_its_base(self):
        source = (ROOT / '.github/workflows/hygiene.yml').read_text()
        job = source[source.index('\n  pinned-keys:'):]
        self.assertIn("if: github.event_name == 'pull_request' && !github.event.pull_request.draft", job)
        self.assertIn('fetch-depth: 2', job)  # a pull request is checked out as the merge: its first parent is the base
        self.assertIn('python3 tools/release/key_history.py --base HEAD^1', job)
        self.assertNotIn('secrets.', job)
        self.assertIn('persist-credentials: false', job)

    def test_the_documents_say_a_retired_key_stays_retired(self):
        for name in ('docs/releases.md', 'docs/signing.md'):
            with self.subTest(name=name):
                text = (ROOT / name).read_text()
                self.assertIn('key_history.py', text)
                self.assertIn('retired key stays retired', text)


if __name__ == '__main__':
    unittest.main()
