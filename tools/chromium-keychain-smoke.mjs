// Integration checks for the keychain namespace decision (port plan PR 3;
// crescent/keychain_startup_mac.mm) on throwaway user-data directories.
// Every launch uses the mock keychain, so no real keychain item is read or
// written; --crescent-keychain-test-records runs the decision anyway.
// Usage: node tools/chromium-keychain-smoke.mjs [browser] [report.json]
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {chmod, mkdir, mkdtemp, readFile, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {findTestBrowser} from './chromium-test-process.mjs';

const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] ?? 'build/keychain-smoke-result.json';
const root = await mkdtemp(resolve(tmpdir(), 'crescent-keychain-'));
const checks = [];
const RESULT = {conflict: 43, unrecorded: 44, unknownBuild: 45, writeFailed: 46};
const DEV = {service: 'Crescent Dev Safe Storage', account: 'Crescent Dev'};

// Runs the browser on `dir` until it exits on its own (a stop) or for
// `settle` ms (it started), then quits it. Headless: no dialog, ever.
function launch(dir, extra = [], settle = 6000) {
  return new Promise(done => {
    const child = spawn(app, [`--user-data-dir=${dir}`, '--use-mock-keychain', '--crescent-keychain-test-records',
      '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
      '--disable-features=SystemNotifications', '--enable-logging=stderr', '--v=0', ...extra, 'about:blank'],
      {stdio: ['ignore', 'pipe', 'pipe']});
    let output = '';
    child.stdout.on('data', d => { output += d; });
    child.stderr.on('data', d => { output += d; });
    let stopped = false;
    const timer = setTimeout(() => { stopped = true; child.kill('SIGTERM'); }, settle);
    child.once('exit', (code, signal) => { clearTimeout(timer); done({code, signal, started: stopped, output}); });
  });
}

async function exists(path) {
  try { await stat(path); return true; } catch { return false; }
}
async function record(dir, name) {
  return JSON.parse(await readFile(resolve(dir, name), 'utf8'));
}
// A file's identity: an atomic rewrite replaces the inode.
async function identity(path) {
  const info = await stat(path);
  return `${info.ino}:${info.mtimeMs}:${await readFile(path, 'utf8')}`;
}
const PRIMARIES = ['Crescent Keychain', 'Crescent Keychain Backup'];
async function check(name, body) {
  try { await body(); checks.push({name, pass: true}); }
  catch (error) { checks.push({name, pass: false, error: String(error.message ?? error)}); }
}
const fresh = async name => { const dir = resolve(root, name); await mkdir(dir); return dir; };

let dir = await fresh('first');
await check('first launch mints the dev item, writes both primaries and logs it', async () => {
  const run = await launch(dir);
  assert.ok(run.started, `exited early with ${run.code}`);
  for (const file of ['Crescent Keychain', 'Crescent Keychain Backup'])
    assert.deepEqual(await record(dir, file), {account: DEV.account, namespace: 'crescent', service: DEV.service, version: 1});
  assert.match(run.output, /Keychain item: Crescent Dev Safe Storage \/ Crescent Dev/);
});
await check('second launch takes the fast path: neither primary is rewritten', async () => {
  const before = await Promise.all(PRIMARIES.map(file => identity(resolve(dir, file))));
  const run = await launch(dir);
  assert.ok(run.started);
  assert.match(run.output, /Keychain item: Crescent Dev Safe Storage/);
  assert.deepEqual(await Promise.all(PRIMARIES.map(file => identity(resolve(dir, file)))), before);
});
await check('Local State keeps the backup record', async () => {
  const state = JSON.parse(await readFile(resolve(dir, 'Local State'), 'utf8'));
  assert.equal(JSON.parse(state.crescent.keychain).service, DEV.service);
});
await check('a deleted primary is rewritten', async () => {
  await rm(resolve(dir, 'Crescent Keychain'));
  assert.ok((await launch(dir)).started);
  assert.equal((await record(dir, 'Crescent Keychain')).service, DEV.service);
});
await check('a corrupt primary stops with "conflict" and creates nothing', async () => {
  const other = await fresh('corrupt');
  await writeFile(resolve(other, 'Crescent Keychain'), '{not json');
  const run = await launch(other);
  assert.equal(run.code, RESULT.conflict, run.output.slice(-2000));
  assert.equal(await readFile(resolve(other, 'Crescent Keychain'), 'utf8'), '{not json');
  assert.ok(!(await exists(resolve(other, 'Crescent Keychain Backup'))));
  assert.ok(!(await exists(resolve(other, 'Default'))));
  assert.ok(!(await exists(resolve(other, 'NativeMessagingHosts'))));
  // A stop saves nothing: a Local State it left would make this folder "used".
  assert.ok(!(await exists(resolve(other, 'Local State'))));
});
await check('a used folder without records stops with "unrecorded"; the switch chooses legacy', async () => {
  const used = await fresh('used');
  await mkdir(resolve(used, 'Default'));
  await writeFile(resolve(used, 'Default/Preferences'), '{}');
  await writeFile(resolve(used, 'Local State'), '{}');
  const run = await launch(used);
  assert.equal(run.code, RESULT.unrecorded, run.output.slice(-2000));
  assert.ok(!(await exists(resolve(used, 'Crescent Keychain'))));
  assert.ok((await launch(used, ['--crescent-keychain-namespace=legacy'])).started);
  const legacy = await record(used, 'Crescent Keychain');
  assert.equal(legacy.service, 'Chromium Safe Storage');
  assert.equal(legacy.namespace, 'legacy');
});
// The used folder now records the legacy item, which a mint by this build
// would never write: getting it back proves the backups were read.
await check('both primaries lost: both rewritten from the backups, not minted', async () => {
  const used = resolve(root, 'used');
  for (const file of PRIMARIES) await rm(resolve(used, file));
  const run = await launch(used);
  assert.ok(run.started, `exited early with ${run.code}`);
  for (const file of PRIMARIES) assert.equal((await record(used, file)).service, 'Chromium Safe Storage');
  assert.match(run.output, /Keychain item: Chromium Safe Storage \/ Chromium/);
});
await check('a user-data directory that doesn\'t exist yet is fresh: it mints', async () => {
  const absent = resolve(root, 'absent');
  assert.ok((await launch(absent)).started);
  assert.equal((await record(absent, 'Crescent Keychain')).service, DEV.service);
});
// An unreadable folder might be a Profile with its own record, so it reads as
// an unknown backup: "conflict". (The listing failures themselves are locked by
// the Files group in keychain_namespace_smoke: a browser can't start on a
// user-data directory it can't list.)
await check('an unreadable folder is an unknown backup: "conflict"', async () => {
  const unlisted = await fresh('unlisted');
  await mkdir(resolve(unlisted, 'BrowserMetrics'));
  await chmod(resolve(unlisted, 'BrowserMetrics'), 0);
  try {
    const run = await launch(unlisted);
    assert.equal(run.code, RESULT.conflict, run.output.slice(-2000));
    assert.ok(!(await exists(resolve(unlisted, 'Crescent Keychain'))));
  } finally {
    await chmod(resolve(unlisted, 'BrowserMetrics'), 0o755);
  }
});
await check('a directory where a record belongs is unreadable: "conflict"', async () => {
  const blocked = await fresh('blocked');
  await mkdir(resolve(blocked, 'Crescent Keychain Backup', 'x'), {recursive: true});
  const run = await launch(blocked);
  assert.equal(run.code, RESULT.conflict, run.output.slice(-2000));
  assert.ok(!(await exists(resolve(blocked, 'Crescent Keychain'))));
  assert.ok(!(await exists(resolve(blocked, 'Local State'))));
});
await check('without the test switch, the mock keychain skips the decision', async () => {
  const used = await fresh('mock');
  await mkdir(resolve(used, 'Default'));
  await writeFile(resolve(used, 'Default/Preferences'), '{}');
  await writeFile(resolve(used, 'Local State'), '{}');
  const run = await new Promise(done => {
    const child = spawn(app, [`--user-data-dir=${used}`, '--use-mock-keychain', '--headless=new', '--no-first-run',
      '--disable-features=SystemNotifications', 'about:blank'], {stdio: 'ignore'});
    let started = false;
    const timer = setTimeout(() => { started = true; child.kill('SIGTERM'); }, 6000);
    child.once('exit', code => { clearTimeout(timer); done({code, started}); });
  });
  assert.ok(run.started, `exited with ${run.code}`);
  assert.ok(!(await exists(resolve(used, 'Crescent Keychain'))));
});

const failed = checks.filter(c => !c.pass);
const report = {pass: failed.length === 0, passed: checks.length - failed.length, total: checks.length, checks};
await mkdir(resolve(reportPath, '..'), {recursive: true});
await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify({pass: report.pass, passed: report.passed, total: report.total,
  failed: failed.map(f => `${f.name}: ${f.error}`)}, null, 2));
await rm(root, {recursive: true, force: true});
process.exit(report.pass ? 0 : 1);
