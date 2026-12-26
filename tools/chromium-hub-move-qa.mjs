// Copyright 2026 Crescent Authors. MIT License.
// macOS, and Windows with a run of its own (tools/windows-hub-move-checks.mjs, which says what it checks). Moving the Hub to another computer (issue #274; docs/design/hub-switch.md, phase 1) on ONE computer: two real browsers (two user data folders, each a "computer") and a fixture accounts
// service on loopback that follows the real rules of `offer`, `accept` and `cancel` (design 5.1: one row, three conditional writes, `moveSeq`), plus the small /api/link relay a joining Mac uses to get its
// Hub's pairing code. No real account, no real Hub of anyone's, no secret kept: tokens and passwords here are synthetic. Both browsers need a private IPv4 address of this computer (a joining Mac never
// uses loopback). The buttons of Settings are native views no script can press, so the browsers are given --crescent-hub-move-qa=<file>: a line "check", "confirm" or "cancel" written to that file is
// what the buttons do, and every state of the move is appended to <file>.trace (a Mac build that is not released, with --use-mock-keychain).
//
// What it checks (each is asserted; a failure names it):
//   1. The Hub computer (A) is set up and finished; the other (B) signs in to the same account and joins it.
//   2. Cancel: "check" asks A to get ready (A shows a prepared move), "cancel" ends it; the account row is as it was, A is still the Hub and nothing froze.
//   3. The move: "check", "confirm". At the end the account row has the SAME relationship and B's installation as owner, B has `Crescent Sync/` with its Hub's files and `enabled` and one
//      `Crescent Retired Client …` and no client folder, A has a client folder with `replica.sqlite` and one `Crescent Retired Hub …` and no `Crescent Sync/`, neither has `crescent.hub_move`, A's Local State
//      has no `crescent.hub_owner` and B's names the account; at no time did the row name two owners.
//   4. The old Hub never accepted a write after the offer: A's trace shows `frozen` before `offered`, and `offered` before `moved`.
// Usage: node tools/chromium-hub-move-qa.mjs <browser binary> [--out <screenshot folder>]
// Windows: the same arguments; TEMP is where the data folders are made, CRESCENT_QA_KEEP keeps them. The points above are the Mac's run.
// Not a substitute for scenario K of docs/qa/two-mac-hub-setup.md (two real Macs, the signed build, the real network).
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, readdir, rm, stat, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, markTestDataFolder, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {windowsHubMove} from './windows-hub-move-checks.mjs';

const windows = process.platform === 'win32';
if ((process.platform !== 'darwin' && !windows) || !process.argv[2]) throw Error('Run on macOS or Windows with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
// (On Windows the test browsers stay on 127.0.0.1.)
if (!windows && !Object.values(networkInterfaces()).flat().some(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address))) {
  throw Error('This test needs a private IPv4 address on this computer.');
}
const welcome = 'chrome://crescent-welcome/';
const account = {email: 'hub-move@example.invalid', token: 'sessionTokenHubMoveQa1234567890', id: 'acct-hub-move', name: 'Hub Move'};
const password = 'synthetic-hub-move-password';
const sha = text => createHash('sha256').update(text).digest('hex');

// ---- The fixture accounts service: one Hub row for the account, as personal-hub.ts keeps it ----
let origin, failure;
const row = {exists: false, ownerHash: null, relationship: randomUUID(), ready: false, initialized: false, hosting: 'personal', pendingHash: null, moveId: null, moveSeq: 0};
const owners = [];  // every owner the row ever had, in order, for "never two owners"
const links = new Map();  // id -> {name, platform, code}
const linkAsks = [];  // the platform of every computer that asked to be linked
const view = hash => {
  if (!row.exists) return {role: 'none', initialized: false, ready: false, relationship: null, moveSeq: 0, move: null};
  const mine = row.ownerHash === hash;
  const move = row.pendingHash && row.moveId ? {id: row.moveId, to: row.pendingHash === hash ? 'this' : 'other'} : null;
  return {role: mine ? 'host' : 'client', hosting: row.hosting, relationship: row.relationship, ready: row.ready, initialized: row.initialized,
          canRelease: mine && !row.ready && !row.initialized, moveSeq: row.moveSeq, move};
};
const actionLog = [];
function hubSetup(hash, body) {
  actionLog.push({who: hash.slice(0, 8), action: body.action, seq: body.seq});
  const refuse = (status, error) => ({status, body: {error, moveSeq: row.moveSeq}});
  const ok = () => ({status: 200, body: view(hash)});
  switch (body.action) {
    case 'lookup': return ok();
    case 'claim':
      if (!row.exists) { Object.assign(row, {exists: true, ownerHash: hash}); owners.push(hash); }
      return ok();
    case 'ready': if (row.ownerHash === hash) row.ready = true; return ok();
    case 'initialized': if (row.ownerHash === hash) row.initialized = row.ready = true; return ok();
    case 'offer': {
      if (!/^[0-9a-f-]{36}$/.test(body.move ?? '') || !/^[a-f0-9]{64}$/.test(body.to ?? '') || !Number.isInteger(body.seq) || body.seq < 1 || body.to === hash) return refuse(400, 'invalid_request');
      if (body.relationship !== row.relationship || row.ownerHash !== hash) return refuse(409, 'not_owner');
      if (!row.ready) return refuse(409, 'not_ready');
      const fresh = row.moveSeq === body.seq - 1 && row.pendingHash === null;
      const same = row.moveSeq === body.seq && row.moveId === body.move && row.pendingHash === body.to;
      if (!fresh && !same) return refuse(409, 'move_conflict');
      Object.assign(row, {pendingHash: body.to, moveId: body.move, moveSeq: body.seq});
      return ok();
    }
    case 'accept': {
      if (row.pendingHash === hash && row.moveId === body.move) {
        Object.assign(row, {ownerHash: hash, pendingHash: null});
        owners.push(hash);
        return ok();
      }
      if (row.ownerHash === hash && row.moveId === body.move) return ok();  // the same accept again
      return refuse(409, 'move_cancelled');
    }
    case 'cancel': {
      if (row.ownerHash !== hash) return refuse(409, 'not_owner');
      if (row.moveSeq <= body.seq) Object.assign(row, {pendingHash: null, moveId: null, moveSeq: Math.max(row.moveSeq, body.seq)});
      return ok();
    }
    default: return refuse(400, 'invalid_request');
  }
}
const server = createServer(async (req, res) => {
  const json = (body, status = 200) => { res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); res.end(JSON.stringify(body)); };
  try {
    const path = new URL(req.url, origin).pathname;
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {};
    const signedIn = req.headers.authorization === 'Bearer ' + account.token;
    const hash = sha(req.headers['crescent-installation'] ?? '');
    if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
    if (path === '/api/auth/sign-in/email') return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
    if (path === '/api/auth/get-session') { assert.ok(signedIn); return json({session: {id: 'qa'}, user: {id: account.id, name: account.name, email: account.email, emailVerified: true}}); }
    if (path === '/api/auth/sign-out') return json({success: true});
    if (path === '/api/hub-setup') { assert.ok(signedIn, 'hub-setup without the token'); const answer = hubSetup(hash, body); return json(answer.body, answer.status); }
    // The link relay: a joining Mac asks, the Hub's Mac answers with its pairing code (only the row's owner may), the joining Mac reads it.
    if (path === '/api/link' && req.method === 'POST') {
      linkAsks.push(body.platform);
      if (!['ios', 'android', 'macos'].includes(body.platform)) return json({error: 'invalid_request'}, 400);  // (the only ones the real relay knows)
      const id = 'link-' + randomUUID().replace(/-/g, '').slice(0, 20); links.set(id, {name: body.name, platform: body.platform, code: null});
      return json({id}, 201);
    }
    if (path === '/api/link' && req.method === 'GET') {
      if (row.ownerHash !== hash) return json({requests: []});
      return json({requests: [...links].filter(([, v]) => !v.code).map(([id, v]) => ({id, name: v.name, platform: v.platform}))});
    }
    const code = path.match(/^\/api\/link\/([\w-]+)\/code$/);
    if (code && req.method === 'PUT') { if (row.ownerHash !== hash) return json({error: 'forbidden'}, 403); links.get(code[1]).code = body.code; return json({}); }
    const one = path.match(/^\/api\/link\/([\w-]+)$/);
    if (one && req.method === 'GET') { const entry = links.get(one[1]); return entry ? json(entry.code ? {code: entry.code} : {}) : json({}, 404); }
    return json({}, 404);
  } catch (error) {
    failure = error;
    json({}, 500);
  }
});
await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
origin = 'http://127.0.0.1:' + server.address().port;

// ---- Two browsers ----
const dir = await mkdtemp(join(tmpdir(), 'crescent-hub-move-'));
const computers = {};
async function until(read, description, ms = 90000) {
  const deadline = Date.now() + ms;
  for (;;) {
    if (failure) throw failure;
    const value = await Promise.resolve().then(read).catch(() => undefined);
    if (value) return value;
    if (Date.now() > deadline) throw Error('Timed out waiting for ' + description);
    await pause(200);
  }
}
async function launch(name) {
  const root = join(dir, name);
  const profile = join(root, 'profile');
  await mkdir(join(root, 'sources'), {recursive: true});
  // The Recovery Kit step downloads the kit into the Profile's download folder (no panel): this computer's own folder, set before the Profile exists, so nothing lands in a real Downloads folder.
  await mkdir(join(root, 'downloads'), {recursive: true});
  await mkdir(join(profile, 'Default'), {recursive: true});
  await markTestDataFolder(profile);
  await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: join(root, 'downloads'), prompt_for_download: false}}), {flag: 'wx'}).catch(() => {});
  const active = join(profile, 'DevToolsActivePort');
  await rm(active, {force: true});
  const computer = computers[name] ??= {name, root, profile, command: join(root, 'move-command'), trace: join(root, 'move-command.trace')};
  computer.child = spawn(binary, ['--user-data-dir=' + profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--headless=new', '--force-first-run',
    '--no-default-browser-check', '--use-mock-keychain', '--disable-features=SystemNotifications,MacAppCodeSignClone', '--disable-background-networking', ONLY_LOCAL_HOSTS,
    '--crescent-import-source-root=' + join(root, 'sources'), '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa=' + join(root, 'phone-sync.jsonl'),
    '--crescent-mac-sync-qa=' + join(root, 'mac-sync.jsonl'), '--crescent-hub-move-qa=' + computer.command, '--crescent-join-prompt-qa=allow'], {stdio: 'ignore'});
  const [port, path] = (await until(() => readFile(active, 'utf8'), 'the debugging port', 60000)).trim().split('\n');
  computer.cdp = await connectCDP('ws://127.0.0.1:' + port + path);
  const target = await until(async () => (await computer.cdp.send('Target.getTargets')).targetInfos.find(t => t.url === welcome), 'the Welcome window', 60000);
  computer.sessionId = (await computer.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  return computer;
}
const page = (c, expression) => c.cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true}, c.sessionId).then(r => {
  if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description ?? 'page error');
  return r.result.value;
});
const step = c => page(c, 'window.crescentWelcome?.step');
async function quit(c) {
  if (!c?.child) return;
  c.cdp.send('Browser.close').catch(() => {});
  for (let i = 0; i < 100 && c.child.exitCode === null && !c.child.signalCode; i++) await pause(100);
  c.cdp.close();
  if (c.child.exitCode === null && !c.child.signalCode) { const exited = new Promise(done => c.child.once('exit', done)); c.child.kill('SIGTERM'); await exited; }
  c.child = null;
}
async function signIn(c) {
  await until(async () => (await step(c)) === 1 && await page(c, "!document.getElementById('setup-signin').closest('[hidden]')"), c.name + ': the email form');
  await page(c, `(() => {
    document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)};
    document.getElementById('setup-password').value = ${JSON.stringify(password)};
    document.getElementById('setup-email').requestSubmit();
  })()`);
}
const localState = async c => JSON.parse(await readFile(join(c.profile, 'Local State'), 'utf8'));
const trace = async c => (await readFile(c.trace, 'utf8').catch(() => '')).split('\n').filter(Boolean).map(line => JSON.parse(line));
const command = (c, text) => writeFile(c.command, text);
const folders = async c => (await readdir(c.profile)).sort();
const installation = async c => sha((await localState(c)).crescent?.hub_installation ?? '');

if (windows) {
  try {
    await windowsHubMove({binary, dir, origin, account, password, row, owners, linkAsks, sha, failed: () => failure});
  } finally {
    server.closeAllConnections();
    server.close();
    if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true, maxRetries: 5, retryDelay: 500}).catch(e => console.error('left ' + dir + ': ' + e.message));
  }
} else try {
  // ---- 1. A hosts a finished Hub; B joins it ----
  const a = await launch('a');
  await signIn(a);
  await until(async () => (await step(a)) === 9, 'A: the Hub choices');
  // Page 2: this Mac becomes the Hub through "On several devices" and the Free plan's "Continue free".
  await until(() => page(a, "!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled"), 'A: the Continue free button');
  await page(a, "document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  await page(a, "document.getElementById('plan-go-free').click()");
  await until(async () => (await step(a)) === 10, 'A: the Recovery Kit');
  await until(() => page(a, "!document.getElementById('kit-save').disabled && !document.getElementById('kit-continue').disabled"), 'A: the Kit');
  // One click: Continue downloads the kit (no panel), confirms it, and goes on to Import.
  await page(a, "document.getElementById('kit-continue').click()");
  await until(async () => (await step(a)) === 2, 'A: Continue downloaded and confirmed the Kit and went on to Import');
  const kitFiles = (await readdir(join(a.root, 'downloads'))).filter(name => /^Crescent Recovery Kit.*\.txt$/.test(name));
  assert.deepEqual(kitFiles, ['Crescent Recovery Kit.txt'], 'A: the Recovery Kit is in the download folder, once');
  assert.equal((await stat(join(a.root, 'downloads', kitFiles[0]))).mode & 0o777, 0o600, 'A: the Recovery Kit file is private to its owner');
  await until(() => row.ready, 'the account service to hear that the Hub is ready');
  row.initialized = true;  // (the onboarding's last step, which this test does not walk)
  // The Hub publishes what a window of its browser shows: Welcome's own window shows nothing, so one is opened, and the Hub has its Profile before the other computer is asked to join.
  await a.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true});
  await until(async () => (await readFile(join(a.root, 'phone-sync.jsonl'), 'utf8').catch(() => '')).includes('"event":"published"'), 'A: the Hub published its Profile');
  const aHash = await installation(a);
  assert.equal(row.ownerHash, aHash, 'A owns the row');
  const relationship = row.relationship;

  const b = await launch('b');
  await signIn(b);
  await until(async () => (await localState(b)).crescent?.account_replicas && Object.keys((await localState(b)).crescent.account_replicas).length > 0, 'B: a pairing was saved');
  // A linked Profile is read through a window of the browser: Welcome's own window is not one.
  await b.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true});
  await until(async () => (await readFile(join(b.root, 'mac-sync.jsonl'), 'utf8').catch(() => '')).includes('"phase":6'), 'B: up to date with the Hub', 180000);  // MacSync phase kUpToDate
  const bHash = await installation(b);
  assert.notEqual(aHash, bHash);
  assert.ok((await folders(b)).some(name => name.startsWith('Crescent Sync Client')), 'B is a joined computer');

  // ---- 2. Cancel ----
  await command(b, 'check');
  const plan = await until(async () => (await trace(b)).find(e => e.event === 'plan'), 'B: the Hub was asked whether it can be moved');
  assert.equal(plan.ok, true, 'the Hub can be moved: ' + JSON.stringify(plan));
  await until(async () => (await trace(a)).some(e => e.event === 'state' && e.state === 'prepared'), 'A: a prepared move');
  assert.equal(row.ownerHash, aHash, 'nothing changed at the account service for a prepared move');
  await command(b, 'cancel');
  await until(async () => (await localState(a)).crescent?.hub_move === undefined || Object.keys((await localState(a)).crescent.hub_move).length === 0, 'A: the prepared move is gone');
  assert.equal(row.ownerHash, aHash);
  assert.equal(row.moveSeq, 0, 'a cancelled preparation never reached the account service');
  assert.ok(!(await trace(a)).some(e => e.state === 'frozen'), 'A never froze');

  // ---- 3. The move ----
  await rm(b.trace, {force: true});
  await command(b, 'check');
  await until(async () => (await trace(b)).some(e => e.event === 'plan' && e.ok), 'B: the Hub is ready to be moved again');
  await command(b, 'confirm');
  await until(async () => row.ownerHash === bHash, 'the account service to name B the owner', 180000);
  assert.equal(row.relationship, relationship, 'the relationship did not change');
  assert.deepEqual(owners, [aHash, bHash], 'the row named A, then B, never two at once');
  await until(async () => !Object.keys((await localState(b)).crescent?.hub_move ?? {}).length && !Object.keys((await localState(a)).crescent?.hub_move ?? {}).length, 'both computers to finish', 180000);

  const bFolders = await folders(b), aFolders = await folders(a);
  assert.ok(bFolders.includes('Crescent Sync'), 'B has its Hub folder');
  assert.ok(bFolders.some(name => name.startsWith('Crescent Retired Client ')), 'B set its client folder aside');
  assert.ok(!bFolders.some(name => /^Crescent Sync Client/.test(name) || name.startsWith('Crescent Sync.staged-')), 'B has no client folder and no staged folder');
  const bHub = await readdir(join(b.profile, 'Crescent Sync'));
  for (const name of ['hub.sqlite', 'device.sqlite', 'enabled']) assert.ok(bHub.includes(name), 'B\'s Hub has ' + name);
  assert.ok(aFolders.some(name => /^Crescent Sync Client/.test(name)), 'A has a client folder');
  assert.ok((await readdir(join(a.profile, aFolders.find(name => /^Crescent Sync Client/.test(name))))).includes('replica.sqlite'));
  assert.ok(aFolders.some(name => name.startsWith('Crescent Retired Hub ')), 'A set its Hub folder aside');
  assert.ok(!aFolders.includes('Crescent Sync'), 'A has no Hub folder');
  assert.equal((await localState(a)).crescent?.hub_owner ?? '', '', 'A is no longer the owner');
  assert.equal((await localState(b)).crescent?.hub_owner, account.id, 'B is');

  // ---- 3b. Both go on syncing: A as a joined computer through B's Hub, B as the Hub ----
  await until(async () => (await readFile(join(b.root, 'phone-sync.jsonl'), 'utf8').catch(() => '')).includes('"state":"opened"'), 'B: its Hub opened on the staged stores');
  await until(async () => (await readFile(join(a.root, 'mac-sync.jsonl'), 'utf8').catch(() => '')).includes('"phase":6'), 'A: up to date with the Hub that moved', 180000);
  assert.equal((await localState(a)).crescent?.account_replicas?.[Object.keys((await localState(a)).crescent.account_replicas)[0]]?.relationship, relationship, 'A\'s pairing is with the same Hub relationship');

  // ---- 4. Order on the old Hub ----
  const states = (await trace(a)).filter(e => e.event === 'state').map(e => e.state);
  assert.ok(states.indexOf('frozen') >= 0 && states.indexOf('frozen') < states.indexOf('offered') && states.indexOf('offered') < states.indexOf('moved'), 'A froze, offered, then moved: ' + states.join(','));
  console.log('HUB_MOVE_QA_PASS cancel leaves the account row and the Hub as they were; the move changes the owner once with the same relationship, both folders are as the design says, and the old Hub froze before it offered.', JSON.stringify(actionLog.map(x => x.action)));
} finally {
  for (const c of Object.values(computers)) await quit(c).catch(() => {});
  server.closeAllConnections();
  server.close();
  if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
}
