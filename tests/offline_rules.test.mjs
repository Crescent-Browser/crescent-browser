// The offline guard of every test browser: Chromium's host-resolver rules only recognise "^NOTFOUND" as "no such
// host" (net/base/host_mapping_rules.cc). "~NOTFOUND" is read as a host name and passed on to the real resolver,
// so a test that meant to stay on this computer could ask the network. This fails on the wrong spelling anywhere a
// rule is written (scripts, tests, docs, plans), and on a rule list that has no catch-all.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';
import {NOT_FOUND, ONLY_LOCAL_HOSTS, onlyLocalHosts} from '../tools/chromium-test-process.mjs';
import {resolverRules} from '../research/content-blocking/dnr-measurement/harness.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const self = 'tests/offline_rules.test.mjs';
// Writes the wrong spelling on purpose, to show what the live check sees when the rule is wrong (--misspelt).
const deliberate = ['tools/chromium-offline-rules-check.mjs'];
// Dated receipts of runs made before the fix state the flags they ran with; they are evidence and stay as written.
const receipts = [/^research\/(?!content-blocking\/dnr-measurement\/harness\.mjs).*\.(json|md)$/, /^build\//];
const sentinelSpelling = /[~^!]NOTFOUND/g;

function trackedFiles() {
  return execFileSync('git', ['ls-files', '-z'], {cwd: root, encoding: 'utf8', maxBuffer: 1 << 28})
    .split('\0').filter(Boolean);
}

test('the sentinel is the one Chromium recognises', () => {
  assert.equal(NOT_FOUND, '^NOTFOUND');
  assert.equal(ONLY_LOCAL_HOSTS, '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost');
  assert.equal(onlyLocalHosts(['MAP *.test 127.0.0.1']),
    '--host-resolver-rules=MAP *.test 127.0.0.1, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost');
});

test('no script, test or document spells the sentinel any other way', () => {
  const wrong = [];
  for (const file of trackedFiles()) {
    if (file === self || deliberate.includes(file) || receipts.some(pattern => pattern.test(file))) continue;
    if (!/\.(mjs|cjs|js|py|sh|md|json|html|gn|yml|yaml)$/.test(file)) continue;
    let text;
    try { text = readFileSync(resolve(root, file), 'utf8'); } catch { continue; }
    for (const spelling of text.match(sentinelSpelling) ?? []) {
      if (spelling !== '^NOTFOUND') wrong.push(`${file}: ${spelling}`);
    }
  }
  assert.deepEqual(wrong, [], 'use ^NOTFOUND (tools/chromium-test-process.mjs onlyLocalHosts)');
});

test('every place that writes the catch-all rule writes the right one', () => {
  const writers = trackedFiles().filter(file => file !== self && /\.(mjs|py)$/.test(file)).filter(file => {
    try { return /MAP \* /.test(readFileSync(resolve(root, file), 'utf8')); } catch { return false; }
  });
  assert.ok(writers.length >= 3, `expected the known writers, found ${writers.join(', ')}`);
  for (const file of writers) {
    const text = readFileSync(resolve(root, file), 'utf8');
    for (const [, target] of text.matchAll(/MAP \* (\S+?)['"`,)\s]/g)) {
      // The shared helper writes it through NOT_FOUND, which the first test pins.
      if (target === '${NOT_FOUND}' && file === 'tools/chromium-test-process.mjs') continue;
      assert.equal(target, '^NOTFOUND', `${file}: MAP * ${target}`);
    }
  }
});

// A rule list without its catch-all reaches the network: every builder of one is run, and every literal flag is read, for the catch-all
// (the scan above only sees a wrong spelling, not a rule left out).
test('the measurement harness builds its rules with the catch-all after the mapped names and the exclusions', () => {
  for (const options of [{port: 8123}, {port: 8123, testHosts: ['a.test', 'b.test']}, {port: 8123, testHosts: ['a.test'], allow: ['c.example']}]) {
    const rules = resolverRules(options).split(', ');
    assert.ok(rules.includes('MAP * ^NOTFOUND'), 'no catch-all in: ' + rules.join(', '));
    const catchAll = rules.indexOf('MAP * ^NOTFOUND');
    for (const host of options.testHosts ?? []) assert.ok(rules.indexOf(`MAP ${host} 127.0.0.1:8123`) >= 0 && rules.indexOf(`MAP ${host} 127.0.0.1:8123`) < catchAll, host);
    assert.ok(rules.includes('EXCLUDE localhost') && rules.includes('EXCLUDE 127.0.0.1'));
    for (const host of options.allow ?? []) assert.ok(rules.includes(`EXCLUDE ${host}`), host);
  }
});

test('every literal --host-resolver-rules flag in a script has the catch-all', () => {
  const literal = /host-resolver-rules=([^'"`\n]*)/g;
  let seen = 0;
  for (const file of trackedFiles()) {
    if (file === self || !/\.(mjs|cjs|js|py|sh)$/.test(file) || receipts.some(pattern => pattern.test(file))) continue;
    let text;
    try { text = readFileSync(resolve(root, file), 'utf8'); } catch { continue; }
    for (const [, rules] of text.matchAll(literal)) {
      if (/^\$\{|^\{/.test(rules)) continue;  // a variable: its builder is run above, or it is the shared helper
      ++seen;
      assert.ok(/MAP \* \^NOTFOUND/.test(rules), `${file}: --host-resolver-rules=${rules} has no catch-all`);
    }
  }
  assert.ok(seen >= 1, 'no literal flag was found');
});
