"""Tests for tools/rebase_chromium_patches.py on throwaway git repositories. Chromium is not touched and nothing is fetched."""
import base64
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.error

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import rebase_chromium_patches as rebase  # noqa: E402


def git(cwd, *args):
    return subprocess.run(['git', *args], cwd=cwd, capture_output=True, text=True, check=True).stdout.strip()


def diff(cwd, *args):
    """A patch file's text: the trailing newline matters, so it is not stripped."""
    return subprocess.run(['git', 'diff', *args], cwd=cwd, capture_output=True, text=True, check=True).stdout


def lines(n=40, prefix='line'):
    return [f'{prefix} {i}' for i in range(1, n + 1)]


def edit(text, number, new):
    out = text.split('\n')
    out[number - 1] = new
    return '\n'.join(out)


BASE = '\n'.join(lines()) + '\n'


class Fixture(unittest.TestCase):
    """A base commit, a two-patch stack made from it, and a `new` commit that moved on in different ways."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.src = self.root / 'src'
        self.src.mkdir()
        git(self.src, 'init', '-q')
        git(self.src, 'config', 'user.email', 'test@example.invalid')
        git(self.src, 'config', 'user.name', 'Test')
        for name in ('clean.txt', 'conflict.txt', 'same.txt', 'gone.txt', 'converged.txt', 'del.txt'):
            (self.src / name).write_text(BASE)
        (self.src / 'tool.sh').write_text(BASE)
        os.chmod(self.src / 'tool.sh', 0o755)
        (self.src / 'image.bin').write_bytes(b'\0\1\2\3' * 64)
        git(self.src, 'add', '.')
        git(self.src, 'commit', '-q', '-m', 'base')
        self.base = git(self.src, 'rev-parse', 'HEAD')
        self.patches = self.root / 'patches'
        self.patches.mkdir()
        # Patch 0001: edits near the top of three files, and adds two files.
        (self.src / 'clean.txt').write_text(edit(BASE, 5, 'ours 5'))
        (self.src / 'conflict.txt').write_text(edit(BASE, 10, 'ours 10'))
        (self.src / 'converged.txt').write_text(edit(BASE, 20, 'both 20'))
        (self.src / 'added.txt').write_text('added by us\n')
        (self.src / 'added-both.txt').write_text('added by us, too\n')
        git(self.src, 'add', '-N', 'added.txt', 'added-both.txt')
        (self.patches / '0001.patch').write_text(diff(self.src, '--binary'))
        git(self.src, 'reset', '-q', '--hard')
        # Patch 0002: more files, one binary, one deleted, one edited in an executable.
        (self.src / 'gone.txt').write_text(edit(BASE, 3, 'ours 3'))
        (self.src / 'image.bin').write_bytes(b'\0\1\2\3' * 63 + b'OURS')
        (self.src / 'tool.sh').write_text(edit(BASE, 2, 'ours 2'))
        (self.src / 'del.txt').unlink()
        (self.patches / '0002.patch').write_text(diff(self.src, '--binary'))
        git(self.src, 'reset', '-q', '--hard')
        # The new upstream.
        (self.src / 'clean.txt').write_text(edit(BASE, 30, 'upstream 30'))
        (self.src / 'conflict.txt').write_text(edit(BASE, 10, 'upstream 10'))
        (self.src / 'converged.txt').write_text(edit(BASE, 20, 'both 20'))
        (self.src / 'tool.sh').write_text(edit(BASE, 38, 'upstream 38'))
        (self.src / 'added-both.txt').write_text('upstream added it\n')
        (self.src / 'image.bin').write_bytes(b'UP' + b'\0\1\2\3' * 63)
        (self.src / 'del.txt').write_text(edit(BASE, 1, 'upstream 1'))
        (self.src / 'gone.txt').unlink()
        git(self.src, 'add', '-A')
        git(self.src, 'commit', '-q', '-m', 'new')
        self.new = git(self.src, 'rev-parse', 'HEAD')
        git(self.src, 'checkout', '-q', self.base)
        self.work = self.root / 'work'

    def tearDown(self):
        self.temp.cleanup()

    def stack(self):
        return sorted(self.patches.glob('*.patch'))

    def merge(self, **kwargs):
        provider = rebase.GitProvider(self.src, self.new)
        return rebase.run_merge(self.src, self.stack(), self.base, provider.read, 'T', self.work, commit=self.new,
                                base_version='1.0', **kwargs)

    def status(self, report):
        return {entry['path']: entry['status'] for entry in report['files']}


class Merge(Fixture):
    def test_every_file_gets_the_right_status(self):
        report = self.merge()
        self.assertEqual(self.status(report), {
            'added.txt': 'added', 'added-both.txt': 'conflict-added', 'clean.txt': 'clean', 'conflict.txt': 'conflict',
            'converged.txt': 'converged', 'del.txt': 'conflict-deleted', 'gone.txt': 'deleted-upstream',
            'image.bin': 'conflict-binary', 'tool.sh': 'clean'})

    def test_merged_files_carry_both_changes_or_mark_the_conflict(self):
        self.merge()
        clean = (self.work / 'merged/clean.txt').read_text().split('\n')
        self.assertEqual((clean[4], clean[29]), ('ours 5', 'upstream 30'))
        conflict = (self.work / 'merged/conflict.txt').read_text()
        self.assertIn(rebase.MARKER, conflict)
        self.assertIn('ours 10', conflict)
        self.assertIn('upstream 10', conflict)
        self.assertIn('>>>>>>> upstream-T', conflict)
        self.assertEqual((self.work / 'merged/added.txt').read_text(), 'added by us\n')
        self.assertFalse((self.work / 'merged/gone.txt').exists())  # deleted upstream: nothing to merge into
        self.assertFalse((self.work / 'merged/del.txt').exists())

    def test_report_counts_and_names_the_owning_patch(self):
        report = self.merge()
        entries = {e['path']: e for e in report['files']}
        self.assertEqual(entries['clean.txt']['patch'], '0001.patch')
        self.assertEqual(entries['gone.txt']['patch'], '0002.patch')
        self.assertEqual(entries['conflict.txt']['regions'], [[10, 16]])
        self.assertEqual(report['summary']['files'], 9)
        self.assertEqual(report['summary']['conflictFiles'], 5)  # conflict, added-both, del, gone, image
        self.assertEqual(report['summary']['manual'], 4)
        self.assertEqual(report['summary']['conflictRegions'], 5)
        self.assertEqual(report['byPatch']['0001.patch']['files'], 5)
        self.assertEqual(report['byPatch']['0002.patch']['conflictFiles'], 3)
        self.assertEqual(report['summary']['byStatus']['clean'], 2)
        self.assertEqual(json.loads((self.work / 'report.json').read_text()), report)
        self.assertEqual(report['to'], {'tag': 'T', 'commit': self.new})
        self.assertIn('5 conflicted', rebase.describe(report))

    def test_a_file_two_patches_edit_counts_under_each(self):
        git(self.src, 'apply', str(self.patches / '0001.patch'))
        git(self.src, 'add', '-A')
        (self.src / 'clean.txt').write_text(edit((self.src / 'clean.txt').read_text(), 8, 'ours 8'))
        (self.patches / '0003.patch').write_text(diff(self.src))  # only the second change: the first is staged
        git(self.src, 'reset', '-q', '--hard')
        report = self.merge()
        entry = next(e for e in report['files'] if e['path'] == 'clean.txt')
        self.assertEqual(entry['patches'], ['0001.patch', '0003.patch'])
        self.assertEqual(report['byPatch']['0003.patch']['files'], 1)
        self.assertEqual(report['byPatch']['0001.patch']['files'], 5)
        self.assertEqual(report['summary']['files'], 9)  # still counted once overall

    def test_the_report_says_when_the_overlay_headers_were_not_checked(self):
        report = self.merge()
        self.assertIsNone(report['overlayHeadersChecked'])
        self.assertIn('NOT checked', rebase.describe(report))

    def test_the_checkout_is_not_touched(self):
        before = {p.name: p.read_bytes() for p in self.src.iterdir() if p.is_file()}
        self.merge()
        self.assertEqual(git(self.src, 'rev-parse', 'HEAD'), self.base)
        self.assertEqual(git(self.src, 'status', '--porcelain'), '')
        self.assertEqual({p.name: p.read_bytes() for p in self.src.iterdir() if p.is_file()}, before)

    def test_it_works_whatever_state_the_work_tree_is_in(self):
        (self.src / 'clean.txt').write_text('scribbled over by something else\n')
        report = self.merge()
        clean = (self.work / 'merged/clean.txt').read_text().split('\n')
        self.assertEqual(clean[4], 'ours 5')
        self.assertEqual(report['summary']['files'], 9)


    def test_a_generated_file_is_regenerated_not_merged(self):
        upper = lambda text: text.replace('line', 'LINE')  # noqa: E731
        report = self.merge(generators={'conflict.txt': upper, 'clean.txt': upper})
        self.assertEqual(self.status(report)['clean.txt'], 'generator-mismatch')  # patch 0001 did not make this change
        self.assertEqual(self.status(report)['conflict.txt'], 'generator-mismatch')
        self.assertEqual(report['summary']['manual'], 6)

    def test_a_generator_that_reproduces_our_version_carries_it_to_the_new_upstream(self):
        # Make the stack's own change the rule: line 10 of conflict.txt becomes "ours 10" by rule.
        def rule(text):
            return text.replace('line 10\n', 'ours 10\n')
        report = self.merge(generators={'conflict.txt': rule})
        self.assertEqual(self.status(report)['conflict.txt'], 'regenerated')
        merged = (self.work / 'merged/conflict.txt').read_text().split('\n')
        self.assertEqual(merged[9], 'upstream 10')  # upstream's own change wins where the rule finds nothing to replace
        self.assertNotIn(rebase.MARKER, (self.work / 'merged/conflict.txt').read_text())
        self.assertEqual(report['summary']['byStatus']['regenerated'], 1)
        self.assertEqual(report['summary']['conflictFiles'], 4)  # one fewer than before

    def rule_patch(self, *names):
        """Patch 0000, before the stack, makes the rule's change to `names`: line 1 becomes "RULE 1"."""
        for name in names:
            (self.src / name).write_text(edit(BASE, 1, 'RULE 1'))
        (self.patches / '0000.patch').write_text(diff(self.src))
        git(self.src, 'reset', '-q', '--hard')
        return lambda text: text.replace('line 1\n', 'RULE 1\n', 1) if text.startswith('line 1\n') else text

    def test_a_later_patch_s_edits_are_merged_onto_the_rule_s_new_result(self):
        # Patch 0000 is the rule's (line 1), patch 0001 edits line 5 on top of it, upstream changed line 30.
        rule = self.rule_patch('clean.txt')
        report = self.merge(generators={'clean.txt': rule})
        self.assertEqual(self.status(report)['clean.txt'], 'regenerated-merged')
        merged = (self.work / 'merged/clean.txt').read_text().split('\n')
        self.assertEqual((merged[0], merged[4], merged[29]), ('RULE 1', 'ours 5', 'upstream 30'))
        entry = next(e for e in report['files'] if e['path'] == 'clean.txt')
        self.assertEqual(entry['patches'], ['0000.patch', '0001.patch'])
        self.assertTrue(entry['onRule'])
        checked = {item['path']: item for item in rebase.verify(
            self.work, self.src, self.base, rebase.GitProvider(self.src, self.new).read, generators={'clean.txt': rule})}
        self.assertEqual((checked['clean.txt']['lost'], checked['clean.txt']['resurrected']), ([], []))

    def test_a_later_patch_s_edit_that_upstream_also_changed_still_conflicts(self):
        rule = self.rule_patch('conflict.txt')
        report = self.merge(generators={'conflict.txt': rule})
        self.assertEqual(self.status(report)['conflict.txt'], 'conflict')
        merged = (self.work / 'merged/conflict.txt').read_text()
        self.assertTrue(merged.startswith('RULE 1\n'))  # the rule's own edit is on both sides: no conflict there
        self.assertIn('ours 10', merged)
        self.assertIn('upstream 10', merged)

    def test_a_later_patch_that_adds_what_the_rule_would_change_is_not_trusted(self):
        rule = self.rule_patch('clean.txt')
        (self.patches / '0000.patch').unlink()  # the rule's change is missing: line 1 is still "line 1"
        report = self.merge(generators={'clean.txt': rule})
        self.assertEqual(self.status(report)['clean.txt'], 'generator-mismatch')

    def test_the_real_generator_covers_exactly_the_rule_s_string_files(self):
        self.assertEqual(sorted(rebase.GENERATORS), sorted(rebase.generate_product_strings.FILES))


    def verify(self):
        return {item['path']: item for item in
                rebase.verify(self.work, self.src, self.base, rebase.GitProvider(self.src, self.new).read)}

    def test_verify_passes_a_resolution_that_keeps_our_lines(self):
        self.merge()
        (self.work / 'merged/conflict.txt').write_text(edit(BASE, 10, 'ours 10'))  # took ours: a real choice, nothing lost
        found = self.verify()
        self.assertEqual(found['conflict.txt']['lost'], [])
        self.assertFalse(found['conflict.txt']['markers'])
        self.assertEqual(found['clean.txt']['lost'], [])

    def test_verify_lists_our_lines_a_resolution_dropped(self):
        self.merge()
        (self.work / 'merged/conflict.txt').write_text(edit(BASE, 10, 'upstream 10'))  # took theirs: our line is gone
        (self.work / 'merged/clean.txt').write_text(edit(BASE, 30, 'upstream 30'))  # dropped our line 5 from a clean merge
        found = self.verify()
        self.assertEqual(found['conflict.txt']['lost'], ['ours 10'])
        self.assertEqual(found['clean.txt']['lost'], ['ours 5'])

    def test_verify_flags_conflict_markers_still_there(self):
        self.merge()
        self.assertTrue(self.verify()['conflict.txt']['markers'])


class Metric(unittest.TestCase):
    """verify's line metric on small functions."""
    BASE = b'void F() {\n  ShowToolbar();\n  Upstream();\n}\n'

    def test_a_dropped_bare_return_is_lost(self):
        patched = b'void F() {\n  CrescentHook();\n  return;\n  ShowToolbar();\n  Upstream();\n}\n'
        resolved_without_return = b'void F() {\n  CrescentHook();\n  ShowToolbar();\n  Upstream();\n}\n'
        self.assertEqual(rebase.lost_lines(self.BASE, patched, self.BASE, resolved_without_return), ['return;'])
        self.assertEqual(rebase.lost_lines(self.BASE, patched, self.BASE, patched), [])

    def test_a_deletion_the_resolution_did_not_carry_is_restored(self):
        patched = b'void F() {\n  Upstream();\n}\n'  # our stack removed ShowToolbar();
        self.assertEqual(rebase.resurrected_lines(self.BASE, patched, self.BASE, self.BASE), ['ShowToolbar();'])
        self.assertEqual(rebase.resurrected_lines(self.BASE, patched, self.BASE, patched), [])
        theirs_dropped_it_too = b'void F() {\n  Upstream();\n}\n'
        self.assertEqual(rebase.resurrected_lines(self.BASE, patched, theirs_dropped_it_too, theirs_dropped_it_too), [])

    def test_a_line_upstream_has_twice_and_we_removed_once_may_stay_once(self):
        base = b'a();\nb();\nb();\n'
        patched = b'a();\nb();\n'  # removed one b();
        self.assertEqual(rebase.resurrected_lines(base, patched, base, patched), [])
        self.assertEqual(rebase.resurrected_lines(base, patched, base, base), ['b();'])

    def test_a_moved_line_is_not_a_deletion_that_came_back(self):
        base, moved = b'A();\nB();\n', b'B();\nA();\n'  # our stack only reordered them: nothing was removed
        self.assertEqual(rebase.resurrected_lines(base, moved, base, moved), [])
        self.assertEqual(rebase.resurrected_lines(base, moved, base, base), [])

    def test_a_guard_kept_next_to_the_unguarded_call_is_reported(self):
        base = b'void F() {\n  CallAi();\n}\n'
        guarded = b'void F() {\n  if (!crescent) {\n    CallAi();\n  }\n}\n'  # our stack wrapped the call
        keep_both = b'void F() {\n  CallAi();\n  if (!crescent) {\n    CallAi();\n  }\n}\n'  # a resolution kept both
        self.assertEqual(rebase.resurrected_lines(base, guarded, base, guarded), [])
        self.assertEqual(rebase.resurrected_lines(base, guarded, base, keep_both), ['CallAi();'])

    def test_a_line_upstream_dropped_is_never_restored_by_us(self):
        base, patched = b'A();\nB();\n', b'A();\nB();\nC();\n'
        self.assertEqual(rebase.resurrected_lines(base, patched, b'A();\n', b'A();\nB();\n'), [])


class Acknowledgements(unittest.TestCase):
    ITEM = {'lost': ['a();', 'a();', 'b();'], 'resurrected': ['c();']}

    def test_nothing_acknowledged_covers_nothing(self):
        self.assertEqual(rebase.unacknowledged_lines(self.ITEM, None), (['a();', 'a();', 'b();'], ['c();']))

    def test_a_note_covers_the_whole_file_as_before(self):
        self.assertEqual(rebase.unacknowledged_lines(self.ITEM, 'looked at it'), ([], []))
        self.assertEqual(rebase.acknowledgement_note('looked at it'), 'looked at it')

    def test_lines_cover_exactly_those_lines_including_how_often_they_repeat(self):
        entry = {'note': 'n', 'lost': ['a();', 'b();'], 'resurrected': ['c();']}
        self.assertEqual(rebase.unacknowledged_lines(self.ITEM, entry), (['a();'], []))  # the second a(); is new
        self.assertEqual(rebase.unacknowledged_lines(self.ITEM, {'note': 'n'}), (['a();', 'a();', 'b();'], ['c();']))
        self.assertEqual(rebase.acknowledgement_note(entry), 'n')


class VerifyCommand(Fixture):
    def verify(self, *flags):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = rebase.main(['verify', '--work', str(self.work), '--source', str(self.src), *flags])
        return code, buffer.getvalue()

    def drop_our_line(self):
        self.merge()
        (self.work / 'merged/conflict.txt').write_text(edit(BASE, 10, 'upstream 10'))  # a resolution that loses our line

    def test_markers_left_fail_every_run(self):
        self.merge()
        code, text = self.verify()
        self.assertEqual(code, 1)
        self.assertIn('CONFLICT MARKERS LEFT', text)

    def test_a_lost_line_is_listed_but_only_fails_in_strict_mode(self):
        self.drop_our_line()
        code, text = self.verify()
        self.assertEqual(code, 0)
        self.assertIn('missing : ours 10', text)
        self.assertIn('1 not acknowledged', text)
        self.assertEqual(self.verify('--strict')[0], 1)

    # Files with no merged text the metric can read: a port by hand, a conflict nobody resolved, a binary.
    UNCHECKED = ('added-both.txt', 'del.txt', 'gone.txt', 'image.bin')

    def acknowledge(self, **entries):
        entries.update({path: 'looked at by hand' for path in self.UNCHECKED if path not in entries})
        (self.work / 'acknowledged.json').write_text(json.dumps(entries))

    def test_an_acknowledged_file_passes_strict_mode(self):
        self.drop_our_line()
        self.acknowledge(**{'conflict.txt': 'upstream took the change'})
        code, text = self.verify('--strict')
        self.assertEqual(code, 0)
        self.assertIn('acknowledged: upstream took the change', text)
        self.assertIn('0 not acknowledged', text)

    def test_files_that_could_not_be_checked_are_listed_and_must_be_acknowledged_in_strict_mode(self):
        self.drop_our_line()
        (self.work / 'acknowledged.json').write_text(json.dumps({'conflict.txt': 'upstream took the change'}))
        code, text = self.verify()
        self.assertEqual(code, 0)  # listed, never a failure on their own outside strict mode
        self.assertIn('gone.txt (0002.patch, deleted-upstream): NOT CHECKED', text)
        self.assertIn('4 files could not be checked, 4 of them not acknowledged', text)
        self.assertEqual(self.verify('--strict')[0], 1)
        self.acknowledge(**{'conflict.txt': 'upstream took the change'})
        self.assertEqual(self.verify('--strict')[0], 0)

    def test_a_line_level_acknowledgement_covers_only_the_lines_it_names(self):
        self.drop_our_line()
        self.acknowledge(**{'conflict.txt': {'note': 'ok', 'lost': ['some other line']}})
        code, text = self.verify('--strict')
        self.assertEqual(code, 1)
        self.assertIn('1 line(s) NOT covered by the acknowledgement', text)
        self.acknowledge(**{'conflict.txt': {'note': 'ok', 'lost': ['ours 10']}})
        self.assertEqual(self.verify('--strict')[0], 0)

    def test_a_strict_run_that_checked_nothing_fails_even_when_everything_skipped_is_acknowledged(self):
        self.merge()
        shutil.rmtree(self.work / 'ours')  # as left by a merge made before ours/ was kept
        (self.work / 'merged/conflict.txt').write_text(edit(BASE, 10, 'resolved 10'))
        code, text = self.verify()
        self.assertEqual(code, 0)
        self.assertIn('no ours/ copy', text)
        self.acknowledge(**{path: 'looked at by hand' for path in ('conflict.txt', 'clean.txt')})
        code, text = self.verify('--strict')
        self.assertEqual(code, 1)
        self.assertIn('Nothing was checked', text)

    def test_a_strict_run_with_nothing_to_merge_passes(self):
        self.merge()
        report = json.loads((self.work / 'report.json').read_text())
        report['files'] = [dict(entry, status='upstream-unchanged') for entry in report['files'][:2]]  # upstream touched none
        (self.work / 'report.json').write_text(json.dumps(report))
        code, text = self.verify('--strict')
        self.assertEqual(code, 0)
        self.assertIn('0 resolved files checked', text)

    def test_a_malformed_acknowledgement_is_an_error_not_a_traceback_or_a_pass(self):
        self.drop_our_line()
        for bad in ({'conflict.txt': True}, {'conflict.txt': None}, {'conflict.txt': ['a']},
                    {'conflict.txt': {'lost': 5}}, {'conflict.txt': {'lost': 'ours 10'}},
                    {'conflict.txt': {'note': 3}}, ['conflict.txt']):
            with self.subTest(bad=bad):
                (self.work / 'acknowledged.json').write_text(json.dumps(bad))
                with self.assertRaises(rebase.RebaseError):
                    rebase.load_acknowledged(self.work / 'acknowledged.json')
                self.assertEqual(self.verify('--strict')[0], 1)


class Install(Fixture):
    def prepare(self):
        """Merge, then move the checkout to the new commit, as a sync would."""
        report = self.merge()
        git(self.src, 'checkout', '-q', self.new)
        return report

    def resolve(self):
        (self.work / 'merged/conflict.txt').write_text(edit(BASE, 10, 'resolved 10'))

    def test_refuses_conflict_markers(self):
        self.prepare()
        with self.assertRaisesRegex(rebase.RebaseError, 'Conflict markers remain'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_refuses_manual_ports_unless_allowed(self):
        self.prepare()
        self.resolve()
        with self.assertRaisesRegex(rebase.RebaseError, 'manual port') as caught:
            rebase.run_install(self.work, self.src)
        for name in ('gone.txt', 'image.bin', 'del.txt', 'added-both.txt'):
            self.assertIn(name, str(caught.exception))

    def test_refuses_a_checkout_that_is_not_at_the_target(self):
        self.merge()  # the checkout stays at the base commit
        self.resolve()
        with self.assertRaisesRegex(rebase.RebaseError, 'not the report'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_refuses_a_modified_checkout(self):
        self.prepare()
        self.resolve()
        (self.src / 'same.txt').write_text('modified\n')
        with self.assertRaisesRegex(rebase.RebaseError, 'modified tracked files'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_writes_the_merged_files(self):
        self.prepare()
        self.resolve()
        written = rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertIn('clean.txt', written)
        self.assertIn('added.txt', written)
        self.assertEqual((self.src / 'clean.txt').read_text().split('\n')[4], 'ours 5')
        self.assertEqual((self.src / 'conflict.txt').read_text().split('\n')[9], 'resolved 10')
        self.assertEqual((self.src / 'added.txt').read_text(), 'added by us\n')
        self.assertTrue((self.src / 'del.txt').exists())  # conflict-deleted is left for the operator, not removed
        self.assertTrue(os.access(self.src / 'tool.sh', os.X_OK))  # the file mode survives
        self.assertEqual((self.src / 'image.bin').read_bytes(), b'UP' + b'\0\1\2\3' * 63)  # binary conflicts are not written
        self.assertFalse((self.src / 'gone.txt').exists())  # deleted upstream: not brought back

    def test_a_deletion_the_stack_makes_is_carried_out(self):
        report = self.prepare()
        self.resolve()
        # Make del.txt unchanged upstream so the stack's deletion applies cleanly.
        entry = next(e for e in report['files'] if e['path'] == 'del.txt')
        entry['status'] = 'deleted'
        (self.work / 'report.json').write_text(json.dumps(report))
        written = rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertIn('del.txt', written)
        self.assertFalse((self.src / 'del.txt').exists())


    def test_a_file_both_sides_added_is_left_for_a_person(self):
        self.prepare()
        self.resolve()
        rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual((self.src / 'added-both.txt').read_text(), 'upstream added it\n')  # not overwritten by ours

    def test_a_deletion_does_not_follow_a_symbolic_link_out_of_the_checkout(self):
        report = self.prepare()
        self.resolve()
        outside = self.root / 'outside'
        outside.mkdir()
        (outside / 'victim.txt').write_text('keep\n')
        os.symlink(outside, self.src / 'link')
        git(self.src, 'add', 'link')
        git(self.src, 'commit', '-q', '-m', 'symlink')
        report['to']['commit'] = git(self.src, 'rev-parse', 'HEAD')
        report['files'].append({'path': 'link/victim.txt', 'patch': '0001.patch', 'patches': ['0001.patch'], 'status': 'deleted',
                                'conflicts': 0, 'upstreamChanged': False})
        (self.work / 'report.json').write_text(json.dumps(report))
        with self.assertRaisesRegex(rebase.RebaseError, 'symbolic link'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual((outside / 'victim.txt').read_text(), 'keep\n')

    def test_nothing_is_written_when_a_later_target_is_not_usable(self):
        report = self.prepare()
        self.resolve()
        (self.src / 'zzz').write_text('a file where the install needs a folder\n')
        git(self.src, 'add', 'zzz')
        git(self.src, 'commit', '-q', '-m', 'file zzz')
        report['to']['commit'] = git(self.src, 'rev-parse', 'HEAD')
        report['files'].append({'path': 'zzz/inner.txt', 'patch': '0001.patch', 'patches': ['0001.patch'], 'status': 'added',
                                'conflicts': 0, 'upstreamChanged': False})
        (self.work / 'merged/zzz').mkdir(parents=True, exist_ok=True)
        (self.work / 'merged/zzz/inner.txt').write_text('x\n')
        (self.work / 'report.json').write_text(json.dumps(report))
        before = (self.src / 'clean.txt').read_text()
        with self.assertRaisesRegex(rebase.RebaseError, 'is not a folder'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual((self.src / 'clean.txt').read_text(), before)  # nothing was written first

    def test_an_install_that_fails_halfway_can_be_run_again(self):
        self.prepare()
        self.resolve()
        real = rebase.shutil.copyfile
        calls = []

        def flaky(src, dst):
            calls.append(dst)
            if len(calls) == 3:
                raise OSError(28, 'No space left on device')
            return real(src, dst)
        rebase.shutil.copyfile = flaky
        try:
            with self.assertRaisesRegex(rebase.RebaseError, 'safe to repeat'):
                rebase.run_install(self.work, self.src, allow_manual=True)
        finally:
            rebase.shutil.copyfile = real
        self.assertTrue((self.work / rebase.INSTALL_JOURNAL).is_file())
        (self.src / 'same.txt').write_text('edited by hand meanwhile\n')  # not in the journal: still refused
        with self.assertRaisesRegex(rebase.RebaseError, 'modified tracked files'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        git(self.src, 'checkout', '-q', '--', 'same.txt')
        written = rebase.run_install(self.work, self.src, allow_manual=True)  # the second run finishes the job
        self.assertIn('clean.txt', written)
        self.assertEqual((self.src / 'clean.txt').read_text().split('\n')[4], 'ours 5')

    def test_a_finished_install_removes_its_journal_and_cannot_overwrite_hand_edits_on_a_rerun(self):
        self.prepare()
        self.resolve()
        rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertFalse((self.work / rebase.INSTALL_JOURNAL).exists())
        (self.src / 'clean.txt').write_text('edited by hand after the install\n')
        with self.assertRaisesRegex(rebase.RebaseError, 'modified tracked files'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual((self.src / 'clean.txt').read_text(), 'edited by hand after the install\n')

    def test_a_journal_from_another_report_does_not_open_the_dirty_check(self):
        self.prepare()
        self.resolve()
        real = rebase.shutil.copyfile
        calls = []

        def flaky(src, dst):
            calls.append(dst)
            if len(calls) == 3:
                raise OSError(28, 'No space left on device')
            return real(src, dst)
        rebase.shutil.copyfile = flaky
        try:
            with self.assertRaisesRegex(rebase.RebaseError, 'safe to repeat'):
                rebase.run_install(self.work, self.src, allow_manual=True)
        finally:
            rebase.shutil.copyfile = real
        # The report changes (a rerun of merge for the same tag, with a patch dropped): the old journal no longer applies.
        report = json.loads((self.work / 'report.json').read_text())
        report['files'] = [e for e in report['files'] if e['path'] != 'tool.sh']
        (self.work / 'report.json').write_text(json.dumps(report))
        with self.assertRaisesRegex(rebase.RebaseError, 'modified tracked files'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_a_file_in_the_journal_but_not_in_this_plan_stays_refused(self):
        self.prepare()
        self.resolve()
        journal = self.work / rebase.INSTALL_JOURNAL
        report = json.loads((self.work / 'report.json').read_text())
        journal.write_text(json.dumps({'report': rebase.report_digest(self.work), 'commit': report['to']['commit'],
                                       'paths': ['same.txt', 'clean.txt']}))
        (self.src / 'same.txt').write_text('modified; not part of any plan\n')
        with self.assertRaisesRegex(rebase.RebaseError, 'same.txt'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_a_target_that_is_a_folder_is_refused_before_anything_is_written(self):
        report = self.prepare()
        self.resolve()
        (self.src / 'sub').mkdir()
        (self.src / 'sub/keep.txt').write_text('x\n')
        git(self.src, 'add', 'sub')
        git(self.src, 'commit', '-q', '-m', 'a folder called sub')
        report['to']['commit'] = git(self.src, 'rev-parse', 'HEAD')
        report['files'].append({'path': 'sub', 'patch': '0001.patch', 'patches': ['0001.patch'], 'status': 'added',
                                'conflicts': 0, 'upstreamChanged': False})
        (self.work / 'merged/sub').write_text('a file where the checkout has a folder\n')
        (self.work / 'report.json').write_text(json.dumps(report))
        before = (self.src / 'clean.txt').read_text()
        with self.assertRaisesRegex(rebase.RebaseError, 'is a folder'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual((self.src / 'clean.txt').read_text(), before)

    def test_a_missing_merged_file_for_a_conflict_is_a_clear_error(self):
        self.prepare()
        (self.work / 'merged/conflict.txt').unlink()
        with self.assertRaisesRegex(rebase.RebaseError, 'missing from the work folder'):
            rebase.run_install(self.work, self.src, allow_manual=True)

    def test_dirty_paths_are_read_with_nul_separators(self):
        (self.src / 'a b.txt').write_text('x\n')
        (self.src / 'caf\u00e9.txt').write_text('y\n')
        git(self.src, 'add', 'a b.txt', 'caf\u00e9.txt')
        git(self.src, 'commit', '-q', '-m', 'odd names')
        (self.src / 'a b.txt').write_text('changed\n')
        (self.src / 'caf\u00e9.txt').write_text('changed\n')
        git(self.src, 'mv', 'clean.txt', 'renamed.txt')
        found = rebase.dirty_tracked_paths(self.src)
        for name in ('a b.txt', 'caf\u00e9.txt', 'renamed.txt', 'clean.txt'):  # both names of the rename
            self.assertIn(name, found)

    def test_a_tampered_report_cannot_write_outside_the_checkout(self):
        report = self.prepare()
        self.resolve()
        outside = self.root / 'outside.txt'
        for name in ('../outside.txt', '/etc/hosts', 'a/../../outside.txt', 'a//b', './x', ''):
            with self.subTest(name=name):
                tampered = json.loads(json.dumps(report))
                tampered['files'][0]['path'] = name
                (self.work / 'report.json').write_text(json.dumps(tampered))
                with self.assertRaisesRegex(rebase.RebaseError, 'Unsafe path'):
                    rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertFalse(outside.exists())

    def test_it_will_not_write_through_a_symbolic_link(self):
        self.prepare()
        self.resolve()
        victim = self.root / 'victim.txt'
        victim.write_text('keep\n')
        git(self.src, 'rm', '-q', '-f', 'clean.txt')
        os.symlink(victim, self.src / 'clean.txt')
        git(self.src, 'add', 'clean.txt')
        git(self.src, 'commit', '-q', '-m', 'symlink')
        report = json.loads((self.work / 'report.json').read_text())
        report['to']['commit'] = git(self.src, 'rev-parse', 'HEAD')
        (self.work / 'report.json').write_text(json.dumps(report))
        with self.assertRaisesRegex(rebase.RebaseError, 'symbolic link'):
            rebase.run_install(self.work, self.src, allow_manual=True)
        self.assertEqual(victim.read_text(), 'keep\n')

    def test_the_safe_path_rule(self):
        for name in ('a/b.cc', 'chrome/browser/x.mm', 'a.b/c-d_e.h'):
            self.assertEqual(rebase.safe_relpath(name), name)
        for name in ('', '/a', 'a/', 'a/./b', 'a/../b', '..', 'a\\b', 'a\0b'):
            with self.subTest(name=name), self.assertRaises(rebase.RebaseError):
                rebase.safe_relpath(name)


class Classify(unittest.TestCase):
    def test_cases(self):
        c = rebase.classify
        self.assertEqual(c(b'a\n', b'b\n', b'a\n', 'T')[0], 'upstream-unchanged')
        self.assertEqual(c(b'a\n', b'b\n', b'b\n', 'T')[0], 'converged')
        self.assertEqual(c(b'a\n', b'a\n', b'c\n', 'T'), ('unchanged', b'c\n', 0))
        self.assertEqual(c(None, b'x\n', None, 'T'), ('added', b'x\n', 0))
        self.assertEqual(c(None, b'x\n', b'x\n', 'T')[0], 'added-same')
        self.assertEqual(c(None, b'x\n', b'y\n', 'T')[0], 'conflict-added')
        self.assertEqual(c(b'a\n', None, None, 'T')[0], 'deleted-both')
        self.assertEqual(c(b'a\n', None, b'a\n', 'T')[0], 'deleted')
        self.assertEqual(c(b'a\n', None, b'b\n', 'T')[0], 'conflict-deleted')
        self.assertEqual(c(b'a\n', b'b\n', None, 'T')[0], 'deleted-upstream')
        self.assertEqual(c(b'a\0', b'b\0', b'c\0', 'T')[0], 'conflict-binary')

    def test_conflict_ranges(self):
        text = (f'one\n{rebase.MARKER}\nmine\n||||||| base\nold\n=======\ntheirs\n>>>>>>> upstream-T\ntwo\n'
                f'{rebase.MARKER}\nx\n||||||| base\ny\n=======\nz\n>>>>>>> upstream-T\n')
        self.assertEqual(rebase.conflict_ranges(text.encode(), 'T'), [[2, 8], [10, 16]])

    def test_a_line_of_content_that_looks_like_a_marker_does_not_end_a_block_early(self):
        text = (f'{rebase.MARKER}\nmine\n||||||| base\n>>>>>>> decoy\n=======\n=======\ntheirs\n>>>>>>> upstream-T\n'
                f'>>>>>>> upstream-T\n')
        self.assertEqual(rebase.conflict_ranges(text.encode(), 'T'), [[1, 8]])
        self.assertEqual(rebase.conflict_ranges(f'>>>>>>> upstream-T\n=======\n{rebase.MARKER}\n'.encode(), 'T'), [])

    def test_line_numbers_ignore_other_line_breaks_and_carriage_returns(self):
        text = (f'a\x0cb\nc\u2028d\n{rebase.MARKER}\r\nmine\r\n||||||| base\r\nold\r\n=======\r\ntheirs\r\n'
                f'>>>>>>> upstream-T\r\n')
        self.assertEqual(rebase.conflict_ranges(text.encode(), 'T'), [[3, 9]])

    def test_more_than_127_conflicts_are_all_counted(self):
        base = '\n'.join(f'line {i}' for i in range(1, 801)) + '\n'

        def changed(prefix):
            return '\n'.join(f'{prefix} {i}' if i % 4 == 0 else f'line {i}' for i in range(1, 801)) + '\n'
        merged, conflicts = rebase.merge_text(changed('ours').encode(), base.encode(), changed('theirs').encode(), 'T')
        self.assertEqual(conflicts, 200)  # git merge-file's own exit status stops at 127
        self.assertEqual(len(rebase.conflict_ranges(merged, 'T')), 200)

    def test_no_net_change_and_deleted_upstream_is_its_own_status(self):
        self.assertEqual(rebase.classify(b'a\n', b'a\n', None, 'T'), ('upstream-deleted', None, 0))
        self.assertIn('upstream-deleted', rebase.OK)


class Gitiles(unittest.TestCase):
    def provider(self, responses, **kwargs):
        calls = []

        def opener(url, timeout=0):
            calls.append(url)
            answer = responses.pop(0)
            if isinstance(answer, int):
                raise urllib.error.HTTPError(url, answer, 'status', {}, io.BytesIO(b''))
            return io.BytesIO(base64.b64encode(answer))
        sleeps = []
        provider = rebase.GitilesProvider('refs/tags/160.0.1.0', opener=opener, sleep=sleeps.append, **kwargs)
        return provider, calls, sleeps

    def test_reads_a_file_and_a_missing_one(self):
        provider, calls, _ = self.provider([b'hello\n', 404])
        self.assertEqual(provider.read('a/b c.cc'), b'hello\n')
        self.assertIsNone(provider.read('gone.cc'))
        self.assertEqual(calls[0], 'https://chromium.googlesource.com/chromium/src/+/refs/tags/160.0.1.0/a/b%20c.cc?format=TEXT'.replace('%2F', '/'))

    def test_backs_off_on_429_then_succeeds(self):
        provider, calls, sleeps = self.provider([429, 429, b'ok'])
        self.assertEqual(provider.read('x.cc'), b'ok')
        self.assertEqual(sleeps, [1, 2])
        self.assertEqual(len(calls), 3)

    def test_gives_up_and_names_the_status(self):
        provider, _, sleeps = self.provider([429] * 10, retries=2)
        with self.assertRaisesRegex(rebase.RebaseError, '429'):
            provider.read('x.cc')
        self.assertEqual(len(sleeps), 2)

    def test_a_403_is_not_retried(self):
        provider, calls, sleeps = self.provider([403, b'never'])
        with self.assertRaisesRegex(rebase.RebaseError, '403'):
            provider.read('x.cc')
        self.assertEqual((len(calls), sleeps), (1, []))

    def test_cache_avoids_a_second_request(self):
        with tempfile.TemporaryDirectory() as cache:
            provider, calls, _ = self.provider([b'data', 404], cache_dir=cache)
            self.assertEqual(provider.read('d/x.cc'), b'data')
            self.assertEqual(provider.read('d/x.cc'), b'data')
            self.assertIsNone(provider.read('d/y.cc'))
            self.assertIsNone(provider.read('d/y.cc'))
            self.assertEqual(len(calls), 2)

    def test_a_path_ending_in_dot_missing_does_not_collide_with_the_missing_marker(self):
        with tempfile.TemporaryDirectory() as cache:
            first, _, _ = self.provider([404, b'hello'], cache_dir=cache)
            self.assertIsNone(first.read('foo'))
            self.assertEqual(first.read('foo.missing'), b'hello')  # a real file with that name, not the marker for foo
            second, calls, _ = self.provider([], cache_dir=cache)  # a fresh provider: any request would raise
            self.assertIsNone(second.read('foo'))
            self.assertEqual(second.read('foo.missing'), b'hello')
            self.assertEqual(calls, [])

    def test_the_cache_is_per_ref(self):
        with tempfile.TemporaryDirectory() as cache:
            def provider(ref, answers):
                def opener(url, timeout=0):
                    return io.BytesIO(base64.b64encode(answers.pop(0)))
                return rebase.GitilesProvider(ref, opener=opener, sleep=lambda s: None, cache_dir=cache)
            self.assertEqual(provider('refs/tags/160.0.1.0', [b'tag A']).read('x.cc'), b'tag A')
            self.assertEqual(provider('refs/tags/160.0.2.0', [b'tag B']).read('x.cc'), b'tag B')  # not tag A's file
            self.assertEqual(provider('refs/tags/160.0.1.0', []).read('x.cc'), b'tag A')  # but each is cached for its own ref

    def test_unusual_refs_are_refused(self):
        for ref in ('', '--upload-pack=x', 'a b', '../x', '-n'):
            with self.subTest(ref=ref), self.assertRaises(rebase.RebaseError):
                rebase.GitilesProvider(ref)


class Watching(unittest.TestCase):
    def test_schema_values(self):
        files = {'components/history/core/browser/history_database.cc':
                 b'constexpr int kCurrentVersionNumber = 70;\nconstexpr int kCompatibleVersionNumber = 16;\n',
                 'net/extras/sqlite/sqlite_persistent_cookie_store.cc': b'const int kCurrentVersionNumber = 24;\n'}
        found = {item['name']: item['values'] for item in rebase.schema_values(files.get)}
        self.assertEqual(found['history'], {'kCurrentVersionNumber': 70, 'kCompatibleVersionNumber': 16})
        self.assertEqual(found['cookies'], {'kCurrentVersionNumber': 24, 'kCompatibleVersionNumber': None})
        self.assertEqual(found['logins'], {'kCurrentVersionNumber': None, 'kCompatibleVersionNumber': None})

    def test_overlay_includes_only_upstream_headers_that_exist_at_the_base(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'a.cc'
            source.write_text('#include "chrome/browser/ui/browser.h"\n#include "crescent/own.h"\n'
                              '#include "base/new_header.h"\n#include <vector>\n#  include "components/x/y.h"\n')
            present = {'chrome/browser/ui/browser.h', 'components/x/y.h'}
            found = rebase.overlay_includes([source, Path(temp) / 'notes.txt'], lambda h: b'x' if h in present else None)
        self.assertEqual(found, ['chrome/browser/ui/browser.h', 'components/x/y.h'])

    def test_the_report_lists_changed_headers_and_schema(self):
        with tempfile.TemporaryDirectory() as temp:
            overlay = Path(temp) / 'o.cc'
            overlay.write_text('#include "chrome/a.h"\n#include "chrome/b.h"\n')
            base = {'chrome/a.h': b'1', 'chrome/b.h': b'2'}
            new = {'chrome/a.h': b'1', 'chrome/b.h': b'3'}
            headers = [h for h in rebase.overlay_includes([overlay], base.get) if new.get(h) != base.get(h)]
        self.assertEqual(headers, ['chrome/b.h'])


class Tag(unittest.TestCase):
    def test_fetch_and_resolve_refuse_odd_names(self):
        for call in (rebase.fetch_tag, lambda tag: rebase.resolve_tag(tag)):
            for tag in ('', '-x', 'a b', '$(x)'):
                with self.subTest(tag=tag), self.assertRaises(rebase.RebaseError):
                    call(Path('.'), tag) if call is rebase.fetch_tag else call(tag)

    def test_a_missing_commit_is_named(self):
        with tempfile.TemporaryDirectory() as temp:
            git(temp, 'init', '-q')
            with self.assertRaisesRegex(rebase.RebaseError, 'fetch it first'):
                rebase.GitProvider(temp, 'deadbeef' * 5)


if __name__ == '__main__':
    unittest.main()
