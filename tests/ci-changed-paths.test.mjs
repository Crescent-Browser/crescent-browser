// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {classify} from '../tools/ci-changed-paths.mjs';

const tool = join(dirname(fileURLToPath(import.meta.url)), '..', 'tools', 'ci-changed-paths.mjs');
const jobs = paths => classify(paths);

test('a change only to packages/protocol or native/core runs the Node and CMake core tests, the iOS job, and nothing Chromium-related', () => {
  for (const paths of [['packages/protocol/envelope.mjs'], ['native/core/model.cc'], ['native/core/model.cc', 'packages/protocol/envelope.mjs', 'packages/protocol/tests/vectors.json']]) {
    assert.deepEqual(jobs(paths), {core: true, tooling: false, ios: true}, paths.join(' '));
  }
});

test('ios/, native/ and packages/protocol/ are what trigger the iOS job', () => {
  assert.equal(jobs(['ios/CrescentMobile/App.swift']).ios, true);
  assert.equal(jobs(['native/bootstrap/main.cc']).ios, true);
  assert.equal(jobs(['native/core/model.h']).ios, true);
  assert.equal(jobs(['packages/protocol/x.mjs']).ios, true);
  for (const path of ['packages/hub/journal.mjs', 'chromium/crescent/peek.cc', 'tools/release/verify.py', 'CMakeLists.txt', '.github/workflows/ci.yml', 'ios-notes.txt', 'Xios/a.swift']) {
    assert.equal(jobs([path]).ios, false, path);
  }
});

test('an iOS-only change runs only the iOS job', () => {
  assert.deepEqual(jobs(['ios/CrescentMobile/App.swift', 'ios/project.yml']), {core: false, tooling: false, ios: true});
});

test('a Chromium-only change runs the tool tests but neither the core tests nor the iOS job', () => {
  assert.deepEqual(jobs(['chromium/patches/0004-pinned-stash-lifecycle.patch', 'chromium/crescent/peek.cc']), {core: false, tooling: true, ios: false});
  assert.deepEqual(jobs(['release/contract.json']), {core: false, tooling: true, ios: false});
});

test('other code runs core and tooling; unknown paths too', () => {
  for (const path of ['packages/hub/journal.mjs', 'tools/release/verify.py', 'tests/release_gate_test.py', 'CMakeLists.txt', '.github/workflows/ci.yml', 'package.json', 'something/new/file.txt', 'native/bootstrap/main.cc']) {
    const answer = jobs([path]);
    assert.equal(answer.core, true, path);
    assert.equal(answer.tooling, true, path);
  }
});

test('documents, research, design, assets and root pages are read by no job', () => {
  assert.deepEqual(jobs(['docs/releases.md', 'research/steps/x.json', 'design/tokens.json', 'assets/a.png', 'README.md', 'ios/README.md', 'plan.html']), {core: false, tooling: false, ios: false});
  assert.deepEqual(jobs([]), {core: false, tooling: false, ios: false});
  assert.deepEqual(jobs(['docs/releases.md', 'packages/protocol/x.mjs']), {core: true, tooling: false, ios: true}, 'one read path is enough');
});

test('blank lines and Windows separators in the path list are tolerated', () => {
  assert.deepEqual(jobs(['', '  ', 'packages\\protocol\\x.mjs\r']), {core: true, tooling: false, ios: true});
});

test('the command line reads a path list on stdin and prints GITHUB_OUTPUT lines; --all answers true', () => {
  const run = (args, input = '') => spawnSync(process.execPath, [tool, ...args], {input, encoding: 'utf8'});
  const some = run([], 'native/core/model.cc\ndocs/releases.md\n');
  assert.equal(some.status, 0, some.stderr);
  assert.equal(some.stdout, 'core=true\ntooling=false\nios=true\n');
  assert.equal(run([], '').stdout, 'core=false\ntooling=false\nios=false\n');
  assert.equal(run(['--all']).stdout, 'core=true\ntooling=true\nios=true\n');
});

test('shared address policy and its fixture run every consumer, and the portable test runs core', () => {
  for (const path of ['chromium/crescent/address_input_policy.cc', 'chromium/crescent/address_input_policy.h',
                      'tests/fixtures/address-intent.json', 'tests/fixtures/new-case.json']) {
    assert.equal(jobs([path]).core, true, path);
    assert.equal(jobs([path]).ios, true, path);
  }
  assert.equal(jobs(['tests/address_input_test.cc']).core, true);
});
