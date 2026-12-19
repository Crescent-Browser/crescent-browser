"""Static checks of when the workflows start (no workflow runs here; standard library only, so the YAML is read as text).

They pin the rule the owner set on 2026-12-01: a push to a branch starts nothing, and a pull request starts CI only once it
is ready for review. A workflow may start from a pull request (ready ones only), from the merge to main, from a tag, or by
hand. One more since 2026-12-19, also the owner's: website.yml starts when a release is published or taken back, so that the
website's download follows by itself. Anything else (a schedule, a push to any other branch, pull_request_target) fails here
until this rule is changed on purpose."""
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from release_workflows_test import jobs, section, text  # noqa: E402

WORKFLOWS = sorted((ROOT / '.github/workflows').glob('*.yml'))
EVENTS = {'push', 'pull_request', 'workflow_dispatch', 'workflow_call'}
DRAFT_GUARD = '!github.event.pull_request.draft'


class Unreadable(Exception):
    """The `on:` block of a workflow is not one this test can read, so nothing it checks would hold."""


def events(source):
    """The event names listed under `on:` (2-space keys), with the lines under each. A workflow whose triggers cannot be read
    this way (`on: [push]`, `on: push`, a list of events, no `on:` at all, an `on:` with nothing under it) raises Unreadable:
    an empty answer would pass every check below for a workflow that does start on a push."""
    header = re.search(r'^on:(.*)$', source, re.M)
    if not header or re.sub(r'#.*', '', header.group(1)).strip():
        raise Unreadable('the `on:` key is missing or has its events written on the same line (use the block form: '
                         '`on:` then one 2-space key per event)')
    found, current = {}, None
    for line in section(source, 'on').splitlines():
        match = re.fullmatch(r'  ([a-z_]+):.*', line)
        if match:
            current = match.group(1)
            found[current] = ''
        elif re.match(r'  \S', line) and not line.lstrip().startswith('#'):
            # A line at the level of the event names that is not one this test reads (`"push":`, `'push':`, `- push`): skipping
            # it would leave an event the other checks never see.
            raise Unreadable(f'an event key this test cannot read: {line.strip()[:40]!r} (write the name bare: `push:`)')
        elif current:
            found[current] += line + '\n'
    if not found:
        raise Unreadable('no event was read under `on:` (a list such as `- push` is not the block form this test reads)')
    return found


class WhenWorkflowsStart(unittest.TestCase):
    def test_there_are_workflows_to_check(self):
        self.assertIn('ci.yml', [path.name for path in WORKFLOWS])

    def test_every_workflow_has_at_least_one_trigger_this_test_could_read(self):
        for path in WORKFLOWS:
            with self.subTest(workflow=path.name):
                self.assertTrue(events(text(path)))

    def test_a_trigger_that_cannot_be_read_is_not_an_empty_one(self):
        for label, source in {'a flow list': 'on: [push]\njobs:\n  a:\n    runs-on: x\n',
                              'a single event': 'on: push\njobs:\n',
                              'a flow map': 'on: {push: {branches: [x]}}\njobs:\n',
                              'an inline event beside a block': 'on: [push]\n  workflow_dispatch:\njobs:\n',
                              'a quoted event beside a readable one': 'on:\n  pull_request:\n    types: [opened]\n  "push":\n'
                                                                         '    branches: [x]\njobs:\n',
                              'a single-quoted event': "on:\n  workflow_dispatch:\n  'push':\njobs:\n",
                              'a list item beside an event': 'on:\n  workflow_dispatch:\n  - push\njobs:\n',
                              'a list under on': 'on:\n  - push\njobs:\n',
                              'nothing under on': 'on:\njobs:\n',
                              'no on at all': 'name: x\njobs:\n'}.items():
            with self.subTest(label), self.assertRaises(Unreadable):
                events(source)
        self.assertEqual(set(events('on:  # the events\n  push:\n    branches: [main]\n  workflow_dispatch:\njobs:\n')),
                         {'push', 'workflow_dispatch'})

    def test_only_known_events(self):
        for path in WORKFLOWS:
            with self.subTest(workflow=path.name):
                allowed = EVENTS | ({'release'} if path.name == 'website.yml' else set())
                self.assertLessEqual(set(events(text(path))), allowed)

    def test_a_published_desktop_release_refreshes_the_website(self):
        source = text(ROOT / '.github/workflows/website.yml')
        found = events(source)
        self.assertEqual(set(found), {'release', 'workflow_dispatch'})
        self.assertIn('types: [published, unpublished, deleted]', found['release'])
        self.assertIn('\npermissions:\n  contents: read\n', source)
        job = jobs(source)['refresh']
        self.assertIn("startsWith(github.event.release.tag_name, 'desktop-v')", job)  # a phone release changes nothing there
        # The token is the website environment's, and only the step that starts the website's workflow sees it.
        self.assertIn('\n    environment: website\n', job)
        self.assertEqual(set(re.findall(r'secrets\.(\w+)', source)), {'WEBSITE_DISPATCH_TOKEN'})
        self.assertEqual(source.count('secrets.'), 1)
        self.assertIn('gh workflow run pages.yml --repo Crescent-Browser/crescent-landing --ref main', job)
        # The live site is held to the one rule for "the newest desktop release".
        self.assertIn('node tools/release/select-desktop-release.mjs', job)

    def test_a_push_starts_a_run_only_on_main_or_for_a_tag(self):
        for path in WORKFLOWS:
            block = events(text(path)).get('push')
            if block is None:
                continue
            with self.subTest(workflow=path.name):
                keys = set(re.findall(r'^    ([a-z-]+):', block, re.M))
                self.assertLessEqual(keys, {'branches', 'tags', 'paths', 'paths-ignore'})
                self.assertTrue(keys & {'branches', 'tags'}, 'a push trigger without branches or tags starts on every branch')
                branches = re.search(r'^    branches:[ \t]*(.*)$', block, re.M)
                if branches:
                    self.assertEqual(branches.group(1).strip(), '[main]')

    def test_a_pull_request_starts_a_run_only_when_ready(self):
        for path in WORKFLOWS:
            source = text(path)
            block = events(source).get('pull_request')
            if block is None:
                continue
            with self.subTest(workflow=path.name):
                types = re.search(r'^    types:[ \t]*\[([^\]]*)\]', block, re.M)
                self.assertTrue(types, 'list the pull request types, so that ready_for_review is among them')
                self.assertEqual({name.strip() for name in types.group(1).split(',')},
                                 {'opened', 'reopened', 'synchronize', 'ready_for_review'})
                for name, job in jobs(source).items():
                    # A job with no `needs` is a start of the workflow: it must be the gate (or behind one).
                    if not re.search(r'^    needs:', job, re.M):
                        self.assertIn(DRAFT_GUARD, job, f'{name} would run for a draft pull request')

    def test_ci_runs_through_one_gate(self):
        found = jobs(text(ROOT / '.github/workflows/ci.yml'))
        self.assertIn(DRAFT_GUARD, found['changes'])
        for name, job in found.items():
            if name != 'changes':
                with self.subTest(job=name):
                    self.assertRegex(job, r'(?m)^    needs: changes\s*$')

    def test_the_hygiene_workflow_checks_every_change_including_receipts(self):
        path = ROOT / '.github/workflows/hygiene.yml'
        source = text(path)
        found = events(source)
        self.assertEqual(set(found), {'push', 'pull_request'})
        for event, block in found.items():
            with self.subTest(event=event):
                self.assertNotIn('paths', block)  # no `paths` and no `paths-ignore`: research-only changes are looked at too
        self.assertIn('\npermissions:\n  contents: read\n', source)
        self.assertNotIn('secrets.', source)
        job = jobs(source)['home-paths']
        self.assertIn(DRAFT_GUARD, job)
        self.assertIn('python3 tools/check-index.py --tracked', job)
        self.assertIn('persist-credentials: false', job)

    def test_ci_runs_this_test(self):
        self.assertIn('python3 -B tests/ci_triggers_test.py', text(ROOT / '.github/workflows/ci.yml'))


if __name__ == '__main__':
    unittest.main()
