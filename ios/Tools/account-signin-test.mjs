#!/usr/bin/env node
// Runs the phone's account sign-in and account link end to end on this Mac (AccountUITests), against:
//   - a local accounts service: crescent-cloud's Worker under `wrangler dev` (a checkout with /api/link), with its own throwaway D1 database,
//     no provider credentials and no mail provider (verification links are read from its log), so nothing leaves this Mac;
//   - crescent_dev_hub --auto-approve, the desktop's headless Hub.
// The script plays the computer signed in to the desktop account: it answers that account's link requests (GET /api/link) with a fresh pairing
// code from the Hub (PUT /api/link/:id/code), as the desktop browser does. It also approves the phone's sign-in as a person would on the
// approval page, as the desktop account or a second, new account.
//
//   node ios/Tools/account-signin-test.mjs [--cloud <crescent-cloud/apps/accounts>] [--destination 'id=<simulator udid>']
//
// Needs: node 22+, the crescent-cloud checkout with `npm install` done, cmake and ninja (for the Hub), xcodegen, sqlite3.
import { spawn, spawnSync } from 'node:child_process';
import { createServer } from 'node:http';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const arg = (name, fallback) => { const i = process.argv.indexOf(name); return i > 0 ? process.argv[i + 1] : fallback; };
const cloud = resolve(arg('--cloud', join(root, '../crescent-cloud/apps/accounts')));
const destination = arg('--destination', 'platform=iOS Simulator,name=iPhone 17');
const only = arg('--only', 'CrescentMobileUITests/AccountUITests');
const port = 8790, approverPort = 8799;
const base = `http://127.0.0.1:${port}`;
const work = mkdtempSync(join(process.env.TMPDIR || tmpdir(), 'crescent-account-e2e-'));
const children = [];
const log = (s) => console.log(s);

function cleanup() {
  for (const c of children) { try { c.kill('SIGTERM'); } catch {} }
}
process.on('exit', cleanup);
process.on('SIGINT', () => process.exit(130));

async function waitFor(fn, label, ms = 60_000) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    try { const v = await fn(); if (v !== undefined && v !== null && v !== false) return v; } catch {}
    await new Promise((r) => setTimeout(r, 250));
  }
  throw new Error(`timed out waiting for ${label}`);
}

// ---- the accounts service ---------------------------------------------------------------------------------------------------------
const wrangler = join(cloud, '../../node_modules/.bin/wrangler');
if (!existsSync(wrangler)) throw new Error(`no wrangler at ${wrangler}: run npm install in crescent-cloud, or pass --cloud`);
const persist = join(work, 'd1');
const migrate = spawnSync(wrangler, ['d1', 'migrations', 'apply', 'DB', '--local', '--persist-to', persist], { cwd: cloud, encoding: 'utf8', env: { ...process.env, CI: '1' } });
if (migrate.status !== 0) throw new Error(migrate.stderr || migrate.stdout);
const secret = [...crypto.getRandomValues(new Uint8Array(32))].map((b) => b.toString(16).padStart(2, '0')).join('');
// Blank every optional credential so a developer's .dev.vars cannot enable real providers or send real mail.
const blanked = ['GOOGLE_CLIENT_ID', 'GOOGLE_CLIENT_SECRET', 'MICROSOFT_CLIENT_ID', 'MICROSOFT_CLIENT_SECRET', 'MICROSOFT_TENANT_ID', 'APPLE_SERVICE_ID',
  'APPLE_TEAM_ID', 'APPLE_KEY_ID', 'APPLE_PRIVATE_KEY', 'APPLE_APP_BUNDLE_ID', 'SENDER_API_TOKEN'];
const vars = [`BETTER_AUTH_SECRET:${secret}`, ...blanked.map((n) => `${n}:`)].flatMap((v) => ['--var', v]);
let workerLog = '';
const worker = spawn(wrangler, ['dev', '--ip', '127.0.0.1', '--port', String(port), '--persist-to', persist, ...vars, '--show-interactive-dev-session=false'],
  { cwd: cloud, env: { ...process.env, CI: '1' } });
children.push(worker);
worker.stdout.on('data', (d) => (workerLog += d));
worker.stderr.on('data', (d) => (workerLog += d));
await waitFor(async () => (await fetch(`${base}/api/auth/ok`)).ok, 'the local accounts service');
log(`accounts service on ${base}`);

async function call(path, { method = 'GET', json, bearer, cookie } = {}) {
  const headers = {};
  if (json !== undefined) headers['Content-Type'] = 'application/json';
  if (bearer) headers.Authorization = `Bearer ${bearer}`;
  if (cookie) { headers.Cookie = cookie; headers.Origin = base; }
  const res = await fetch(base + path, { method, headers, body: json !== undefined ? JSON.stringify(json) : undefined, redirect: 'manual' });
  const text = await res.text();
  let body = text; try { body = JSON.parse(text); } catch {}
  return { status: res.status, headers: res.headers, body };
}

/** A verified account with a Bearer session, as a signed-in desktop holds one. */
async function account(name, email) {
  const password = `pw-${secret.slice(0, 20)}`;
  const up = await fetch(`${base}/api/auth/sign-up/email`, { method: 'POST', headers: { 'Content-Type': 'application/json', Origin: base },
    body: JSON.stringify({ name, email, password, callbackURL: '/' }) });
  if (!up.ok) throw new Error(`sign-up ${up.status} ${await up.text()}`);
  const link = await waitFor(() => [...workerLog.matchAll(/(http:\/\/(?:localhost|127\.0\.0\.1):\d+\/api\/auth\/verify-email\?token=[^\s"]+)/g)].map((m) => m[1]).find((l) => !used.has(l)), `verification link for ${email}`);
  used.add(link);
  const verified = await fetch(link.replace(/^http:\/\/localhost:8790/, base), { redirect: 'manual' });
  if (verified.status >= 400) throw new Error(`verify ${verified.status}`);
  const signIn = await fetch(`${base}/api/auth/sign-in/email`, { method: 'POST', headers: { 'Content-Type': 'application/json', Origin: base }, body: JSON.stringify({ email, password }) });
  const token = signIn.headers.get('set-auth-token');
  if (!signIn.ok || !token) throw new Error(`sign-in ${signIn.status} ${await signIn.text()}`);
  return { email, token };
}
const used = new Set();
const desktop = await account('Desktop Person', 'desktop.person@example.com');
const phonePerson = await account('Phone Person', 'phone.person@example.com');
log('two local test accounts made (desktop and phone)');

/** What a person does on the approval page for a phone's sign-in code: check it belongs to Crescent Mobile, claim it, approve it. */
async function approveAs(who, userCode) {
  const check = await call(`/api/auth/device?user_code=${encodeURIComponent(userCode)}`, { bearer: who.token });
  if (check.status !== 200 || check.body.client_id !== 'crescent-mobile') return { ok: false, step: 'check', status: check.status, body: check.body };
  const approve = await call('/api/auth/device/approve', { method: 'POST', json: { userCode }, bearer: who.token });
  return { ok: approve.status === 200, step: 'approve', status: approve.status, body: approve.body };
}

// ---- the desktop's Hub ------------------------------------------------------------------------------------------------------------
const build = process.env.CRESCENT_SYNC_BUILD || join(root, 'build/sync');
if (!existsSync(join(build, 'crescent_dev_hub'))) {
  for (const [cmd, args] of [['cmake', ['-S', join(root, 'native/core/sync'), '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release']], ['ninja', ['-C', build, 'crescent_dev_hub']]]) {
    const r = spawnSync(cmd, args, { encoding: 'utf8' });
    if (r.status !== 0) throw new Error(r.stderr || r.stdout);
  }
}
let hubLog = '';
const hub = spawn(join(build, 'crescent_dev_hub'), ['--state', join(work, 'hub'), '--host', '127.0.0.1', '--port', '0', '--no-bonjour', '--auto-approve'], { stdio: ['pipe', 'pipe', 'pipe'] });
children.push(hub);
hub.stdout.on('data', (d) => (hubLog += d));
hub.stderr.on('data', (d) => (hubLog += d));
const code = await waitFor(() => hubLog.match(/(crescent-pair:\/\/v2\?d=[A-Za-z0-9_-]+)/)?.[1], 'the pairing code');
hub.stdin.write('pin https://example.com/ Example\n');
log('dev Hub up with a pairing code');

const results = { answeredLinks: [], pageApprovals: [] };
process.on('exit', () => { try { writeFileSync(join(work, 'results.json'), JSON.stringify(results, null, 1)); } catch {} });
// The computer: answers its account's link requests with a fresh one-time code from the Hub (the Hub approves pairings by itself).
let answering = false;
const answerer = setInterval(async () => {
  if (answering) return;
  answering = true;
  try {
    const open = await call('/api/link', { bearer: desktop.token });
    for (const request of open.body?.requests ?? []) {
      const before = (hubLog.match(/PAIRING CODE/g) || []).length;
      hub.stdin.write('pair\n');
      await waitFor(() => (hubLog.match(/PAIRING CODE/g) || []).length > before, 'a fresh pairing code', 10_000);
      const fresh = [...hubLog.matchAll(/(crescent-pair:\/\/v2\?d=[A-Za-z0-9_-]+)/g)].pop()[1];
      const put = await call(`/api/link/${request.id}/code`, { method: 'PUT', json: { code: fresh }, bearer: desktop.token });
      results.answeredLinks.push({ name: request.name, platform: request.platform, status: put.status });
      log(`computer answered a link request from ${request.name}: ${put.status}`);
    }
  } catch (e) { log(`answerer: ${e}`); } finally { answering = false; }
}, 1000);

// ---- the approver the UI test calls -------------------------------------------------------------------------------------------------
function d1(sql) {
  const dir = join(persist, 'v3/d1/miniflare-D1DatabaseObject');
  const file = readdirSync(dir).find((f) => f.endsWith('.sqlite'));
  const r = spawnSync('sqlite3', ['-json', join(dir, file), sql], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error(r.stderr);
  return r.stdout.trim() ? JSON.parse(r.stdout) : [];
}
const approver = createServer(async (req, res) => {
  const url = new URL(req.url, 'http://x');
  let answer = {};
  try {
    if (url.pathname === '/approve-pending') {
      // As a person would on the page: every pending Crescent Mobile code, as the desktop's account or the new one.
      const who = url.searchParams.get('as') === 'desktop' ? desktop : phonePerson;
      const rows = d1(`select userCode from deviceCode where clientId = 'crescent-mobile' and status = 'pending'`);
      const approved = [];
      for (const { userCode } of rows) { const r = await approveAs(who, userCode); results.pageApprovals.push({ as: who.email, code: userCode, ...r }); if (r.ok) approved.push(userCode); }
      answer = { approved };
    } else if (url.pathname === '/user-exists') {
      const email = url.searchParams.get('which') === 'phone' ? phonePerson.email : desktop.email;
      answer = { exists: d1(`select id from user where email = '${email}'`).length > 0 };
    }
  } catch (e) { answer = { error: String(e) }; }
  log(`approver ${url.pathname}: ${JSON.stringify(answer)}`);
  res.writeHead(200, { 'Content-Type': 'application/json' });
  res.end(JSON.stringify(answer));
});
await new Promise((r) => approver.listen(approverPort, '127.0.0.1', r));
const sessionsOf = (email) => d1(`select s.id from session s join user u on u.id = s.userId where u.email = '${email}'`).length;
const desktopSessionsBefore = sessionsOf(desktop.email);

// The UI tests' page server (the browser's start pages load from it).
const pages = spawn('python3', ['-I', join(root, 'ios/Tools/test-server.py'), '8765'], { stdio: 'ignore' });
children.push(pages);

// ---- the app ----------------------------------------------------------------------------------------------------------------------
spawnSync('xcodegen', ['generate'], { cwd: join(root, 'ios'), stdio: 'ignore' });
const env = { ...process.env, TEST_RUNNER_CRESCENT_ACCOUNTS_ORIGIN: base,
  TEST_RUNNER_CRESCENT_APPROVER: `http://127.0.0.1:${approverPort}`, TEST_RUNNER_CRESCENT_DESKTOP_EMAIL: desktop.email };
const derived = process.env.CRESCENT_DERIVED_DATA ? ['-derivedDataPath', process.env.CRESCENT_DERIVED_DATA] : [];
// Not spawnSync: the approver and the Hub-log watcher above must keep running while the tests do.
const xc = await new Promise((done) => {
  const child = spawn('xcodebuild', ['-project', 'CrescentMobile.xcodeproj', '-scheme', 'CrescentMobile', '-destination', destination, ...derived,
    'test', `-only-testing:${only}`, 'CODE_SIGN_IDENTITY=-', 'CODE_SIGNING_REQUIRED=NO'], { cwd: join(root, 'ios'), env });
  children.push(child);
  let stdout = '', stderr = '';
  child.stdout.on('data', (d) => (stdout += d));
  child.stderr.on('data', (d) => (stderr += d));
  child.on('close', (status) => done({ status, stdout, stderr }));
});
writeFileSync(join(work, 'xcodebuild.log'), xc.stdout + xc.stderr);
writeFileSync(join(work, 'hub.log'), hubLog);
writeFileSync(join(work, 'accounts.log'), workerLog);
clearInterval(answerer);
const summary = (xc.stdout.match(/Executed \d+ tests?, with .*/g) || []).pop();
const failures = (xc.stdout.match(/Test Case .* failed.*/g) || []);

// ---- what the service saw ---------------------------------------------------------------------------------------------------------
const checks = [];
const check = (ok, what) => { checks.push({ ok, what }); log(`${ok ? 'ok  ' : 'FAIL'} ${what}`); };
check(xc.status === 0, `xcodebuild: ${summary || 'no summary'}`);
failures.forEach((f) => log(`     ${f}`));
check(results.answeredLinks.length === 1 && results.answeredLinks[0].status === 200, 'the computer answered exactly one link request, the desktop account\'s phone');
check(/PAIRING REQUEST/.test(hubLog) && /approve: done/.test(hubLog), 'the phone paired with the Hub on the code the account carried');
check(results.pageApprovals.length === 2 && results.pageApprovals.every((r) => r.ok), 'two sign-ins on the page, one per account');
check(d1(`select id from user where email = '${desktop.email}'`).length === 1, 'signing out on the phone left the desktop account alone');
check(sessionsOf(desktop.email) === desktopSessionsBefore,
  'and ended only the phone\'s own session (the desktop\'s sessions are the ones left)');
check(d1(`select id from user where email = '${phonePerson.email}'`).length === 0, 'the phone deleted its account on the service');
check(d1(`select l.id from syncLink l join user u on u.id = l.userId where u.email = '${desktop.email}'`).length === 0, 'the linked phone removed its link request');
check(d1('select id from syncLink').length === 0, 'no link request outlives its account or its pairing');
check(!/Bearer [A-Za-z0-9._-]{20,}/.test(hubLog) && !hubLog.includes(desktop.token), 'no token ever reached the Hub');
const passed = checks.every((c) => c.ok);
if (!passed) log(`logs in ${work}`); else rmSync(work, { recursive: true, force: true });
approver.close();
cleanup();
process.exit(passed ? 0 : 1);
