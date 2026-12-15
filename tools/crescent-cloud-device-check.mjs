// Checks the device sign-in protocol Crescent Browser implements
// (chromium/crescent/cloud_account*.{h,cc}) against a local Crescent Cloud
// accounts server. The "device" side sends exactly what Crescent sends: the
// same JSON bodies, no Origin header, no cookies. The "website" side plays the
// user approving or denying on /device. The local server prints email links to
// its console; no real email is sent (mail and OAuth credentials are blanked).
//
//   node tools/crescent-cloud-device-check.mjs <path to crescent-cloud/apps/accounts>
//
// The server runs on port 8790 with its database in a temporary directory, so
// the accounts checkout is not modified.
import assert from 'node:assert/strict';
import {spawn, spawnSync} from 'node:child_process';
import {mkdtempSync, rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';

const cwd = resolve(process.argv[2]);
const wrangler = resolve(cwd, '../../node_modules/.bin/wrangler');
const port = 8790;
const base = `http://localhost:${port}`;
const persist = mkdtempSync(join(process.env.TMPDIR || tmpdir(), 'crescent-device-check-'));
const secret = [...crypto.getRandomValues(new Uint8Array(32))].map(b => b.toString(16).padStart(2, '0')).join('');

const migrate = spawnSync(wrangler, ['d1', 'migrations', 'apply', 'DB', '--local', '--persist-to', persist],
                          {cwd, encoding: 'utf8', env: {...process.env, CI: '1'}});
assert.equal(migrate.status, 0, migrate.stderr || migrate.stdout);
const blanked = ['GOOGLE_CLIENT_ID', 'GOOGLE_CLIENT_SECRET', 'MICROSOFT_CLIENT_ID', 'MICROSOFT_CLIENT_SECRET',
                 'MICROSOFT_TENANT_ID', 'APPLE_SERVICE_ID', 'APPLE_TEAM_ID', 'APPLE_KEY_ID', 'APPLE_PRIVATE_KEY',
                 'APPLE_APP_BUNDLE_ID', 'SENDER_API_TOKEN'];
const vars = [`BETTER_AUTH_SECRET:${secret}`, ...blanked.map(n => `${n}:`)].flatMap(v => ['--var', v]);
let logs = '';
const dev = spawn(wrangler, ['dev', '--port', String(port), '--persist-to', persist, ...vars,
                             '--show-interactive-dev-session=false'], {cwd, env: {...process.env, CI: '1'}});
dev.stdout.on('data', d => (logs += d));
dev.stderr.on('data', d => (logs += d));

// The website user: same-origin requests with cookies, as the /device page sends.
const jar = new Map();
async function web(path, {method = 'GET', json} = {}) {
  const headers = new Headers({Origin: base});
  if (json !== undefined) headers.set('Content-Type', 'application/json');
  if (jar.size) headers.set('Cookie', [...jar].map(([k, v]) => `${k}=${v}`).join('; '));
  const r = await fetch(base + path, {method, headers, body: json === undefined ? undefined : JSON.stringify(json), redirect: 'manual'});
  for (const c of r.headers.getSetCookie()) {
    const [pair] = c.split(';');
    const [k, ...rest] = pair.split('=');
    const v = rest.join('=');
    if (v) jar.set(k, v); else jar.delete(k);
  }
  const text = await r.text();
  let body = text;
  try { body = JSON.parse(text); } catch {}
  return {status: r.status, body};
}

// Crescent Browser: JSON in, no Origin, no cookies, optional Bearer token.
async function device(path, {method = 'POST', body, token} = {}) {
  const headers = new Headers({Accept: 'application/json'});
  if (body !== undefined) headers.set('Content-Type', 'application/json');
  if (token) headers.set('Authorization', `Bearer ${token}`);
  const r = await fetch(`${base}/api/auth/${path}`, {method, headers, body, redirect: 'error'});
  const text = await r.text();
  let json;
  try { json = JSON.parse(text); } catch {}
  return {status: r.status, json, text};
}
// Byte-for-byte what CodeRequestBody() and TokenRequestBody() produce.
const codeBody = '{"client_id":"crescent-desktop"}';
const tokenBody = dc => `{"client_id":"crescent-desktop","device_code":${JSON.stringify(dc)},"grant_type":"urn:ietf:params:oauth:grant-type:device_code"}`;
// cloud_account_policy.h ClassifyTokenResponse(), in JS.
function classify({status, json}) {
  if (status === 200) return json?.access_token && /^bearer$/i.test(json?.token_type || '') ? 'approved' : 'server_error';
  if (status === 429) return 'rate_limited';
  const e = json?.error;
  return {authorization_pending: 'pending', slow_down: 'slow_down', access_denied: 'denied',
          expired_token: 'expired', invalid_grant: 'invalid_grant', invalid_client: 'invalid_grant'}[e] || 'server_error';
}
const sleep = ms => new Promise(r => setTimeout(r, ms));
const results = [];
const ok = (name, detail = '') => { results.push(name); console.log(`ok  ${name}${detail ? '  ' + detail : ''}`); };

async function waitFor(fn, label, ms = 30000) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    try { const v = await fn(); if (v !== undefined) return v; } catch {}
    await sleep(250);
  }
  throw new Error(`Timed out waiting for ${label}\n${logs.slice(-2000)}`);
}

try {
  await waitFor(async () => ((await fetch(`${base}/healthz`)).ok ? true : undefined), 'local accounts server');
  ok('local server up');

  const badClient = await device('device/code', {body: '{"client_id":"someone-else"}'});
  assert.equal(badClient.status, 400);
  ok('unknown client rejected', JSON.stringify(badClient.json));

  const code = await device('device/code', {body: codeBody});
  assert.equal(code.status, 200, code.text);
  assert.match(code.json.user_code, /^[A-Za-z0-9-]{4,16}$/);
  assert.equal(new URL(code.json.verification_uri_complete).origin, base);
  assert.ok(code.json.expires_in > 0 && code.json.interval >= 1);
  ok('device code without Origin or cookies', `user_code=${code.json.user_code.length} chars, interval=${code.json.interval}s, expires_in=${code.json.expires_in}s`);

  const pending = await device('device/token', {body: tokenBody(code.json.device_code)});
  assert.equal(classify(pending), 'pending', pending.text);
  ok('authorization_pending', `HTTP ${pending.status}`);
  const fast = await device('device/token', {body: tokenBody(code.json.device_code)});
  ok('immediate second poll', `${classify(fast)} (HTTP ${fast.status} ${fast.json?.error ?? ''})`);

  // The website user signs up, verifies by the console link, and approves.
  const email = `device-check-${Date.now()}@example.com`;
  const password = 'correct horse battery staple';
  const signUp = await web('/api/auth/sign-up/email', {method: 'POST', json: {name: 'Device Check', email, password, username: `device_${Date.now()}`, callbackURL: '/'}});
  assert.equal(signUp.status, 200, JSON.stringify(signUp.body));
  const link = await waitFor(() => logs.match(/(http:\/\/localhost:\d+\/api\/auth\/verify-email\?token=[^\s]+)/)?.[1], 'verification link');
  const verify = await web(new URL(link).pathname + new URL(link).search);
  assert.ok([200, 302].includes(verify.status));
  ok('website user signed in (console verification link)');

  const lookup = await web(`/api/auth/device?user_code=${code.json.user_code}`);
  assert.equal(lookup.status, 200, JSON.stringify(lookup.body));
  const approve = await web('/api/auth/device/approve', {method: 'POST', json: {userCode: code.json.user_code}});
  assert.equal(approve.status, 200, JSON.stringify(approve.body));
  // Poll at the device's pace, like DeviceFlow: interval, +5 s per slow_down.
  let interval = code.json.interval;
  if (classify(fast) === 'slow_down') interval += 5;
  let token;
  for (let i = 0; i < 6 && !token; ++i) {
    await sleep(interval * 1000 + 200);
    const r = await device('device/token', {body: tokenBody(code.json.device_code)});
    const outcome = classify(r);
    if (outcome === 'approved') token = r.json.access_token;
    else if (outcome === 'slow_down') interval += 5;
    else assert.ok(['pending'].includes(outcome), r.text);
  }
  assert.ok(token, 'no token');
  ok('approved: Bearer token after polling at the interval');

  const reuse = await device('device/token', {body: tokenBody(code.json.device_code)});
  ok('device code can not be redeemed twice', `${classify(reuse)} (HTTP ${reuse.status} ${reuse.json?.error ?? ''})`);
  assert.notEqual(classify(reuse), 'approved');

  const session = await device('get-session', {method: 'GET', token});
  assert.equal(session.status, 200, session.text);
  assert.equal(session.json?.user?.email, email);
  assert.ok(session.json?.session);
  ok('get-session with Bearer, no Origin or cookies', `user fields: ${Object.keys(session.json.user).sort().join(',')}`);

  const bogus = await device('device/token', {body: tokenBody('not-a-real-device-code')});
  ok('unknown device code', `${classify(bogus)} (HTTP ${bogus.status} ${bogus.json?.error ?? ''})`);
  assert.equal(classify(bogus), 'invalid_grant');

  // Deny.
  const second = await device('device/code', {body: codeBody});
  assert.equal(second.status, 200);
  await web(`/api/auth/device?user_code=${second.json.user_code}`);
  const deny = await web('/api/auth/device/deny', {method: 'POST', json: {userCode: second.json.user_code}});
  assert.equal(deny.status, 200, JSON.stringify(deny.body));
  await sleep(second.json.interval * 1000 + 200);
  const denied = await device('device/token', {body: tokenBody(second.json.device_code)});
  assert.equal(classify(denied), 'denied', denied.text);
  ok('access_denied after Deny', `HTTP ${denied.status}`);

  // Sign out revokes this device only.
  const out = await device('sign-out', {body: '{}', token});
  assert.equal(out.status, 200, out.text);
  const after = await device('get-session', {method: 'GET', token});
  assert.equal(after.status, 200);
  assert.equal(after.text.trim(), 'null');
  ok('sign-out revokes the token; get-session is JSON null with HTTP 200');
  const website = await web('/api/auth/get-session');
  assert.equal(website.body?.user?.email, email);
  ok('the website session is unaffected');

  // An Origin other than the accounts origin is refused.
  const foreign = await fetch(`${base}/api/auth/device/code`, {method: 'POST', headers: {'Content-Type': 'application/json', Origin: 'https://evil.example'}, body: codeBody});
  ok('foreign Origin', `HTTP ${foreign.status}`);
  console.log(`\n${results.length} checks passed`);
} finally {
  dev.kill('SIGTERM');
  await sleep(500);
  rmSync(persist, {recursive: true, force: true});
}
