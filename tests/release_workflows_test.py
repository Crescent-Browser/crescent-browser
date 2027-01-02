"""Static checks of the release workflows' wiring (no workflow runs here; standard library only, so the YAML is read as
text, one job at a time). They pin what review relies on: one dispatch builds every platform and only release.yml makes the
draft, secrets appear only in the signing jobs, every action is pinned to a commit, and the stage chain is unbroken."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORKFLOWS = ROOT / '.github/workflows'
ACTION = ROOT / '.github/actions/chromium-stage/action.yml'
sys.path.insert(0, str(ROOT / 'tools/release'))
import assemble  # noqa: E402
import ci_build  # noqa: E402

PLATFORM_WORKFLOWS = {name: WORKFLOWS / f'release-{name}.yml' for name in ('macos', 'windows', 'linux')}


def text(path):
    return Path(path).read_text()


def section(source, key):
    """The lines of a top-level key (`on:`, `jobs:`), up to the next top-level key."""
    match = re.search(rf'^{key}:[^\n]*\n((?:(?:[ #][^\n]*)?\n)*)', source, re.M)
    return match.group(1) if match else ''


def jobs(source):
    """{job id: its text} from the `jobs:` section."""
    found, current = {}, None
    for line in section(source, 'jobs').splitlines():
        header = re.fullmatch(r'  ([A-Za-z0-9_-]+):\s*', line)
        if header:
            current = header.group(1)
            found[current] = ''
        elif current and not re.fullmatch(r'  #.*', line):
            found[current] += line + '\n'
    return found


class Pinning(unittest.TestCase):
    def test_every_action_is_local_or_pinned_to_a_commit(self):
        for path in [*WORKFLOWS.glob('*.yml'), ACTION]:
            for use in re.findall(r'^\s*(?:-\s*)?uses:\s*(\S+)', text(path), re.M):
                with self.subTest(path=path.name, use=use):
                    self.assertRegex(use, r'^(\./\S+|[\w.-]+/[\w./-]+@[0-9a-f]{40})$')


class Orchestrator(unittest.TestCase):
    def setUp(self):
        self.source = text(WORKFLOWS / 'release.yml')
        self.jobs = jobs(self.source)

    def test_triggers(self):
        on = section(self.source, 'on')
        self.assertIn('workflow_dispatch:', on)
        for family in ('android-v*', 'hub-v*'):
            self.assertIn(f"- '{family}'", on)
        self.assertNotIn("- 'ios-v*'", on)  # the iPhone app has its own workflow (release-ios.yml), so a tag starts one run
        self.assertNotIn('pull_request', on)
        # a desktop tag push never starts a release, under the new name or the old one (the release is only dispatched)
        for prefix in ('desktop-v', 'browser-v'):
            self.assertNotIn(prefix, re.sub(r'description:.*', '', on))
        push = re.search(r'(?m)^  push:\n((?:    .*\n|\n)*)', on)
        self.assertEqual(re.findall(r"- '([^']+)'", push.group(1)), ['android-v*', 'hub-v*'])  # the only tags that start a run

    def test_a_new_release_is_dispatched_from_a_desktop_tag_and_the_old_name_is_only_history(self):
        tag_input = re.search(r'(?m)^      tag:\n((?:        .*\n)*)', section(self.source, 'on')).group(1)
        self.assertIn('desktop-vMAJOR.MINOR.PATCH', tag_input)
        self.assertNotIn('browser-v', tag_input)
        header = self.source[:self.source.index('\non:')]
        self.assertIn('Use workflow from: desktop-vX.Y.Z', header)
        self.assertNotIn('Use workflow from: browser-v', header)
        self.assertIn('browser-v0.1.0', header)  # the old name is explained, as history
        # the per-tag concurrency group is made of the tag; the draft group and the environment keep their old label
        self.assertIn("format('desktop-release-{0}', inputs.tag)", self.source)
        self.assertEqual(self.source.count('environment: browser-release'), 1)  # the draft job; the secrets are bound to it

    def test_one_dispatch_calls_each_platform_workflow(self):
        for name in PLATFORM_WORKFLOWS:
            job = self.jobs[name]
            self.assertIn(f'uses: ./.github/workflows/release-{name}.yml', job)
            self.assertIn(f"if: needs.source.outputs.{name} == 'true'", job)
            self.assertIn('secrets: inherit', job)  # a called workflow gets no secret its caller does not pass

    def test_the_release_needs_every_platform(self):
        job = self.jobs['installers']
        self.assertIn('needs: [source, macos, windows, linux]', job)
        self.assertIn("!cancelled() && needs.source.result == 'success'", job)
        self.assertIn('pattern: installer-*', job)
        self.assertIn('assemble.py merge', job)
        self.assertIn('name: release-installers', job)
        self.assertIn('needs: [source, installers]', self.jobs['signatures'])
        self.assertIn('needs: [source, signatures]', self.jobs['draft'])

    def test_a_release_of_some_platforms_still_verifies_and_drafts(self):
        # The platforms left out are skipped jobs, and GitHub skips every job below a skipped one unless the job states
        # its own condition: a macOS-only release built and signed, then made no draft (browser-v0.1.0, build 1).
        # Whole job-level lines, so a commented-out condition does not pass.
        self.assertIn("    if: ${{ !cancelled() && needs.source.result == 'success' && needs.installers.result == 'success' }}",
                      self.jobs['signatures'].splitlines())
        self.assertIn("    if: ${{ !cancelled() && inputs.draft && needs.source.result == 'success' && "
                      "needs.signatures.result == 'success' }}", self.jobs['draft'].splitlines())

    def test_release_runs_compare_the_build_number_with_the_last_release(self):
        self.assertIn('first_release:', section(self.source, 'on'))
        self.assertIn('first_release: ${{ inputs.first_release }}', self.jobs['macos'])
        macos = text(PLATFORM_WORKFLOWS['macos'])
        self.assertIn('first_release:', section(macos, 'on'))
        for name, job, tool in (('signing', jobs(macos)['package'], 'build_release.py'),
                                ('verify', self.jobs['signatures'], 'verify.py release-input')):
            with self.subTest(job=name):
                lookup = 'previous_manifest.py --target macos-arm64'
                self.assertIn(lookup, job)
                self.assertIn('previous_manifest.py --target macos-arm64 --build "$BUILD_NUMBER"', job)  # a stale number stops here, before any secret
                self.assertRegex(job, r'BUILD_NUMBER: \$\{\{ (inputs\.build|needs\.source\.outputs\.build) \}\}')
                self.assertLess(job.index(lookup), job.index(tool))
                self.assertIn('GH_TOKEN: ${{ github.token }}', job)
                self.assertIn('--previous-manifest "$RUNNER_TEMP/previous.update.json"', job)
                self.assertIn('--first-release', job)
        self.assertLess(jobs(macos)['package'].index('previous_manifest.py'), jobs(macos)['package'].index('secrets.'))

    def test_only_the_draft_job_writes(self):
        for name, job in self.jobs.items():
            with self.subTest(job=name):
                if name == 'draft':
                    self.assertIn('contents: write', job)
                    self.assertIn('environment: browser-release', job)
                    self.assertIn('publish.py', job)
                else:
                    self.assertNotIn('contents: write', job)
                    self.assertNotIn('publish.py', job)
        self.assertIn('permissions:\n  contents: read\n', self.source)


class Platforms(unittest.TestCase):
    def test_each_platform_builds_and_never_publishes(self):
        for name, path in PLATFORM_WORKFLOWS.items():
            source = text(path)
            found = jobs(source)
            with self.subTest(platform=name):
                on = section(source, 'on')
                self.assertIn('workflow_call:', on)
                self.assertIn('workflow_dispatch:', on)
                self.assertNotIn('pull_request', on)
                self.assertNotIn('push:', on)
                self.assertNotIn('publish.py', source)
                self.assertNotIn('gh release', source)
                self.assertNotIn('contents: write', source)
                self.assertIn('uses: ./.github/workflows/release-chromium.yml', found['build'])
                self.assertIn(f'platform: {name}', found['build'])
                self.assertIn("release: ${{ inputs.tag != '' }}", found['build'])
                package = found['package']
                self.assertIn("if: inputs.tag != ''", package)
                self.assertIn('environment: browser-release', package)
                self.assertIn('name: chromium-build-' + name, package)
                self.assertIn('name: installer-' + assemble.PLATFORM_TARGETS[name], package)
                for job_name, job in found.items():
                    if job_name != 'package':
                        self.assertNotIn('secrets.', job, job_name)
                        self.assertNotIn('environment:', job, job_name)

    def test_only_jobs_without_secrets_can_leave_github(self):
        for path in WORKFLOWS.glob('*.yml'):
            for job_name, job in jobs(text(path)).items():
                if 'blacksmith-' in job:
                    with self.subTest(workflow=path.name, job=job_name):
                        self.assertNotIn('secrets.', job)
                        self.assertNotIn('environment:', job)

    def test_test_builds_use_no_secret(self):
        for name in ('macos', 'linux'):
            job = jobs(text(PLATFORM_WORKFLOWS[name]))['test-package']
            self.assertIn("if: inputs.tag == ''", job)
            self.assertNotIn('secrets.', job)


class UnsignedWindows(unittest.TestCase):
    """Without a certificate the Windows installer ships unsigned only when the person who starts the release says so."""
    def test_the_choice_is_off_by_default_and_reaches_every_step_that_checks(self):
        source = text(WORKFLOWS / 'release.yml')
        choice = re.search(r'(?m)^      windows_unsigned:\n((?:        .*\n)*)', section(source, 'on')).group(1)
        self.assertIn('default: false', choice)
        found = jobs(source)
        self.assertIn('unsigned: ${{ inputs.windows_unsigned }}', found['windows'])
        for name in ('signatures', 'draft'):
            self.assertIn('WINDOWS_UNSIGNED: ${{ inputs.windows_unsigned }}', found[name])
        self.assertIn('if [[ "$WINDOWS_UNSIGNED" == true ]]; then flags+=(--unsigned-windows); fi', found['signatures'])
        for name in ('macos', 'linux'):
            self.assertNotIn('unsigned', found[name])

    def test_the_installer_is_signed_or_checked_to_be_unsigned(self):
        package = jobs(text(PLATFORM_WORKFLOWS['windows']))['package']
        unsigned = package.split('- name: Leave the installer unsigned', 1)[1].split('- name:', 1)[0]
        self.assertIn('if: inputs.unsigned\n', unsigned)
        self.assertIn("HAS_CERTIFICATE: ${{ secrets.WINDOWS_SIGNING_PFX_BASE64 != '' }}", unsigned)
        self.assertIn('start the release without windows_unsigned', unsigned)
        self.assertIn("-ne 'NotSigned'", unsigned)
        signed = package.split('- name: Sign the installer', 1)[1].split('- name:', 1)[0]
        self.assertIn('if: ${{ !inputs.unsigned }}\n', signed)


class WindowsUpdateManifest(unittest.TestCase):
    """What an installed browser trusts an update by, whether or not the installer carries a Windows signature."""
    def test_it_is_made_of_the_very_file_that_is_released(self):
        package = jobs(text(PLATFORM_WORKFLOWS['windows']))['package']
        step = package.split('- name: Write the signed update manifest', 1)[1].split('- uses:', 1)[0]
        self.assertNotIn('if:', step.split('run: |', 1)[0])  # for a signed installer and for an unsigned one
        self.assertIn('UPDATE_KEY: ${{ secrets.UPDATE_SIGNING_KEY_PEM }}', step)
        self.assertEqual(text(PLATFORM_WORKFLOWS['windows']).count('UPDATE_SIGNING_KEY_PEM'), 2)  # the secret, and the message that it is missing
        for part in ('--dmg "staged/$name"', '--platform windows --arch x64', '--build "$BUILD_NUMBER"', '--keys release/update-signing-keys.json',
                     '--output "staged/$name.update.json"', '--url "$release/download/$TAG/$name"', '--minimum-system-version 10.0'):
            self.assertIn(part, step)
        self.assertIn("trap 'rm -f \"$key\"' EXIT", step)
        self.assertLess(package.index('signtool.FullName sign'), package.index('update_manifest.py create'))  # signing changes the file
        self.assertLess(package.index('assemble.py fragment'), package.index('update_manifest.py create'))
        self.assertLess(package.index('update_manifest.py create'), package.index('path: staged'))

    def test_the_build_number_is_compared_before_any_secret_and_reaches_the_installer(self):
        windows = jobs(text(PLATFORM_WORKFLOWS['windows']))
        lookup = 'previous_manifest.py --target windows-x64 --build "$BUILD_NUMBER"'
        self.assertIn('build: ${{ inputs.build }}', windows['build'])
        self.assertLess(windows['package'].index(lookup), windows['package'].index('secrets.'))
        signatures = jobs(text(WORKFLOWS / 'release.yml'))['signatures']
        self.assertIn(lookup, signatures)
        self.assertIn("matrix.platform == 'windows'", signatures)
        self.assertIn('if [[ -f "$RUNNER_TEMP/previous.update.json" ]]; then flags=(--previous-manifest "$RUNNER_TEMP/previous.update.json"); fi', signatures)


class BuildRecordIsChecked(unittest.TestCase):
    def test_windows_and_linux_check_the_build_before_signing_and_stage_with_its_record(self):
        for name, first_use in (('windows', 'signtool'), ('linux', 'make_appimage.py')):
            package = jobs(text(PLATFORM_WORKFLOWS[name]))['package']
            with self.subTest(platform=name):
                check = f'assemble.py check-build --target {name}-x64 --product-dir build-product'
                self.assertIn(check, package)
                self.assertLess(package.index('download-artifact'), package.index(check))
                self.assertLess(package.index(check), package.index(first_use))
                self.assertLess(package.index(check), package.index('secrets.'))
                step = package[:package.index(check)].rsplit('- name:', 1)[1]
                self.assertIn('TAG: ${{ inputs.tag }}', step)
                self.assertIn('COMMIT: ${{ inputs.commit }}', step)
                self.assertNotIn('continue-on-error', package)
                self.assertIn('--build-record build-product/build.json', package.split('assemble.py fragment', 1)[1])


class MacosBuildRecord(unittest.TestCase):
    def test_the_record_is_checked_before_any_secret_or_signing_and_the_builder_alone_unpacks_the_app(self):
        package = jobs(text(PLATFORM_WORKFLOWS['macos']))['package']
        check = 'assemble.py check-build --target macos-arm64 --product-dir build-product'
        self.assertIn(check, package)
        self.assertLess(package.index('download-artifact'), package.index(check))
        for later in ('secrets.', 'build_release.py', 'security create-keychain', 'security import'):
            with self.subTest(later=later):
                self.assertLess(package.index(check), package.index(later))
        step = package[:package.index(check)].rsplit('- name:', 1)[1]
        self.assertIn('TAG: ${{ inputs.tag }}', step)
        self.assertIn('COMMIT: ${{ inputs.commit }}', step)
        self.assertIn('--tag "$TAG" --commit "$COMMIT"', package)
        self.assertNotIn('continue-on-error', package)
        # The app that is signed is the one the builder extracts from the verified archive: the workflow unpacks nothing and gives
        # the builder no second app that could differ from the archive's.
        self.assertNotIn('tar -x', package)
        self.assertNotIn('RUNNER_TEMP/app', package)
        self.assertNotRegex(package, r'build_release\.py[^\n]*--app\s')
        self.assertNotRegex(package, r'(?m)^\s+--app\s')
        self.assertIn('--app-archive build-product/crescent-macos-arm64-app.tar', package)  # the archive the check read is recorded with the app
        self.assertIn('--build-record build-product/build.json', package)  # and the record, verified again at the builder's first step


class Stages(unittest.TestCase):
    def test_the_build_number_reaches_the_product_command_of_a_release(self):
        chromium, macos, action = text(WORKFLOWS / 'release-chromium.yml'), text(PLATFORM_WORKFLOWS['macos']), text(ACTION)
        self.assertRegex(section(chromium, 'on'), r'(?m)^      build:\n(?:        .*\n)*?        default: \'\'')
        stages = re.findall(r'(?m)^ +version: \$\{\{ inputs\.version \}\}\n +build: \$\{\{ inputs\.build \}\}\n', chromium)
        self.assertEqual(len(stages), chromium.count('uses: ./.github/actions/chromium-stage'), 'every stage passes the build')
        self.assertIn('build: ${{ inputs.build }}', jobs(macos)['build'])
        self.assertIn('build: ${{ needs.source.outputs.build }}', jobs(text(WORKFLOWS / 'release.yml'))['macos'])
        self.assertIn('BUILD: ${{ inputs.build }}', action)
        self.assertIn('[[ "$RELEASE" == true && -n "$BUILD" ]] && flags+=(--update-build "$BUILD")', action)
        # A test build never passes it.
        self.assertNotIn('--update-build', action.replace('[[ "$RELEASE" == true && -n "$BUILD" ]] && flags+=(--update-build "$BUILD")', ''))

    def test_the_chain(self):
        source = text(WORKFLOWS / 'release-chromium.yml')
        found = jobs(source)
        names = list(found)
        self.assertEqual(names, [f'stage-{i}' for i in range(1, len(names) + 1)])
        self.assertGreaterEqual(len(names), 6)
        for i, name in enumerate(names, 1):
            job = found[name]
            with self.subTest(stage=i):
                self.assertIn('timeout-minutes: 360', job)
                self.assertIn('uses: ./.github/actions/chromium-stage', job)
                self.assertIn(f"stage: '{i}'", job)
                self.assertIn(f"previous: '{i - 1 if i > 1 else ''}'", job)
                if i > 1:
                    self.assertIn(f'needs: stage-{i - 1}', job)
                    self.assertIn(f"if: needs.stage-{i - 1}.outputs.done == 'false'", job)
                self.assertEqual("last: 'true'" in job, i == len(names))
                # Every stage hands on the Xcode it built with, and a later one asks for the previous stage's.
                self.assertIn('xcode: ${{ steps.stage.outputs.xcode }}', job)
                self.assertEqual(f'xcode: ${{{{ needs.stage-{i - 1}.outputs.xcode }}}}' in job, i > 1)
        self.assertNotIn('secrets.', source)

    def test_the_action_calls_existing_commands_and_names_artifacts(self):
        action = text(ACTION)
        commands = set(re.findall(r'python tools/release/ci_build\.py ([a-z-]+)', action))
        self.assertEqual(commands, {'free-disk', 'checkout', 'unpack-state', 'prepare', 'build', 'pack-state', 'product'})
        dispatch = text(ROOT / 'tools/release/ci_build.py')
        for command in commands:
            self.assertIn(f"'{command}': command_", dispatch)
        self.assertIn('name: chromium-state-${{ inputs.platform }}-${{ inputs.stage }}', action)
        self.assertIn('name: chromium-state-${{ inputs.platform }}-${{ inputs.previous }}', action)
        self.assertIn('name: chromium-build-${{ inputs.platform }}', action)
        self.assertEqual(action.count('include-hidden-files: true'), 2)  # both uploads are under .cache
        self.assertIn('retention-days: 3', action)  # large, and needed only by the next stage or a re-run of it
        self.assertNotIn('secrets.', action)


def steps(job):
    """The steps of a job's text, each from its `- ` line to the next one."""
    body = job.split('    steps:\n', 1)[1] if '    steps:\n' in job else ''
    return ['      - ' + part for part in re.split(r'^      - ', body, flags=re.M)[1:]]


def block(step, key):
    """The lines under a step's `env:` or `run: |`, without their indentation; a one-line `run:` as it is."""
    inline = re.search(rf'^(?:      - |        ){key}: (?![|>])(.+)$', step, re.M)
    if inline:
        return inline.group(1) + '\n'
    found = re.search(rf'^(?:      - |        ){key}:[^\n]*\n((?:(?:          [^\n]*)?\n)*)', step, re.M)
    return ''.join(line[10:] + '\n' for line in found.group(1).splitlines()) if found else ''


class WhatLaterStepsSee(unittest.TestCase):
    """$GITHUB_ENV and $GITHUB_OUTPUT outlive the step that writes them: what a secret holds is given to the step that
    uses it, in that step's `env:`, and goes nowhere else."""
    NOTARY = {'CRESCENT_NOTARY_API_KEY_ID': 'MACOS_NOTARY_KEY_ID', 'CRESCENT_NOTARY_API_ISSUER': 'MACOS_NOTARY_ISSUER_ID'}

    def test_a_step_that_holds_a_secret_writes_nothing_for_later_steps(self):
        checked = 0
        for path in [*WORKFLOWS.glob('*.yml'), ACTION]:
            for name, job in jobs(text(path)).items():
                for step in steps(job):
                    if 'secrets.' in step:
                        checked += 1
                        with self.subTest(path=path.name, job=name, step=step.splitlines()[0]):
                            self.assertNotRegex(step, r'GITHUB_(ENV|OUTPUT|PATH|STATE)\b')
        self.assertGreaterEqual(checked, 4, 'the test found no steps with secrets (it would pass for nothing)')

    def test_no_job_hands_a_secret_to_all_its_steps(self):
        for path in WORKFLOWS.glob('*.yml'):
            source = text(path)
            self.assertNotIn('secrets.', section(source, 'env'), path.name)
            for name, job in jobs(source).items():
                with self.subTest(path=path.name, job=name):
                    found = re.search(r'^    env:\n((?:(?:      [^\n]*)?\n)*)', job, re.M)
                    self.assertNotIn('secrets.', found.group(1) if found else '')

    def test_only_the_signing_step_gets_the_notary_identifiers(self):
        package = jobs(text(PLATFORM_WORKFLOWS['macos']))['package']
        signing = [step for step in steps(package) if 'build_release.py' in step]
        self.assertEqual(len(signing), 1)
        env = block(signing[0], 'env')
        for variable, secret in self.NOTARY.items():
            self.assertIn(f'{variable}: ${{{{ secrets.{secret} }}}}', env)
        self.assertIn('CRESCENT_NOTARY_API_KEY_PATH: ${{ runner.temp }}/notary.p8', env)
        holders = [step.splitlines()[0] for step in steps(package)
                   if any(secret in step for secret in self.NOTARY.values())]
        self.assertEqual(len(holders), 2, holders)  # the step that checks the secrets are there, and the signing step

    @unittest.skipIf(sys.platform == 'win32' or not shutil.which('bash'), 'runs the step\'s own bash script')
    def test_the_key_step_run_with_stand_ins_leaves_no_identifier_behind(self):
        package = jobs(text(PLATFORM_WORKFLOWS['macos']))['package']
        script = block(next(step for step in steps(package) if 'Write the notarization and update keys' in step), 'run')
        self.assertIn('notary.p8', script)
        with tempfile.TemporaryDirectory() as temp:
            files = {name: Path(temp) / name for name in ('GITHUB_ENV', 'GITHUB_OUTPUT', 'GITHUB_PATH')}
            for path in files.values():
                path.write_text('')
            stand_ins = {'NOTARY_KEY': 'stand-in notary key', 'NOTARY_KEY_ID': 'STANDINKEYID',
                         'NOTARY_ISSUER': 'stand-in-issuer-id', 'UPDATE_KEY': 'stand-in update key'}
            env = {'PATH': os.environ['PATH'], 'RUNNER_TEMP': temp, **stand_ins,
                   **{name: str(path) for name, path in files.items()}}
            result = subprocess.run(['bash', '-eo', 'pipefail', '-c', script], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((Path(temp) / 'notary.p8').read_text(), 'stand-in notary key\n')
            self.assertEqual((Path(temp) / 'update-key.pem').read_text(), 'stand-in update key\n')
            for name, path in files.items():
                for value in stand_ins.values():
                    self.assertNotIn(value, path.read_text(), name)
            for value in stand_ins.values():
                self.assertNotIn(value, result.stdout + result.stderr)
            # A missing secret still stops the job.
            result = subprocess.run(['bash', '-eo', 'pipefail', '-c', script], env={**env, 'NOTARY_ISSUER': ''},
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 1)
            self.assertIn('secret is missing', result.stdout)


def run_scripts(source):
    """The text of every `run:` of a workflow or composite action (a one-line command or a block)."""
    lines, found, index = source.split('\n'), [], 0
    while index < len(lines):
        match = re.match(r'^(\s*)(- )?run:\s*(.*)$', lines[index])
        index += 1
        if not match:
            continue
        indent, script = len(match.group(1)) + len(match.group(2) or ''), [match.group(3)]  # the column of the key `run`
        while index < len(lines) and (not lines[index].strip() or len(lines[index]) - len(lines[index].lstrip()) > indent):
            script.append(lines[index])
            index += 1
        found.append('\n'.join(script))
    return found


class Hardening(unittest.TestCase):
    def test_no_run_script_holds_an_expression(self):
        """`${{ }}` in a script is pasted into it before the shell reads it, so an input holding shell syntax runs. Every
        value reaches a script through `env:` and is read as a variable."""
        scanned = 0
        for path in [*WORKFLOWS.glob('*.yml'), ACTION]:
            for script in run_scripts(text(path)):
                scanned += 1
                with self.subTest(path=path.name, script=script.strip().splitlines()[0][:60]):
                    self.assertNotIn('${{', script)
        self.assertGreater(scanned, 30, 'the scan found too few scripts (it would pass for nothing)')

    def test_every_workflow_is_read_only_and_only_the_draft_job_may_write(self):
        for path in WORKFLOWS.glob('*.yml'):
            source = text(path)
            with self.subTest(path=path.name):
                self.assertIn('\npermissions:\n  contents: read\n', source)  # the workflow's default, for every job
                writers = [name for name, job in jobs(source).items() if re.search(r'(?m)^      (contents|id-token|packages|actions|pull-requests|issues|statuses|checks|deployments): write', job)]
                self.assertEqual(writers, ['draft'] if path.name == 'release.yml' else [])

    def test_the_scan_finds_an_expression(self):
        self.assertTrue(any('${{' in script for script in run_scripts('jobs:\n  a:\n    steps:\n      - run: echo ${{ inputs.x }}\n')))
        self.assertTrue(any('${{' in script for script in run_scripts('    steps:\n      - run: |\n          echo one\n          echo ${{ x }}\n      - run: ok\n')))
        self.assertFalse(any('${{' in script for script in run_scripts('    steps:\n      - run: |\n          echo one\n        env:\n          X: ${{ x }}\n')))


class Tooling(unittest.TestCase):
    def test_ci_runs_these_tests(self):
        ci = text(WORKFLOWS / 'ci.yml')
        for name in ('ci_build_test.py', 'release_assemble_test.py', 'release_workflows_test.py'):
            self.assertIn(f'python3 -B tests/{name}', ci)


if __name__ == '__main__':
    unittest.main()
