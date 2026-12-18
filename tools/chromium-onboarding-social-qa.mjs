// Copyright 2026 Crescent Authors. MIT License.
// macOS only. Opens one loopback test page in the default browser used by
// Crescent for sign-in. Both the provider and accounts service are fixtures.
// Usage: node tools/chromium-onboarding-social-qa.mjs <browser binary> <apple|google|microsoft> [little-crescent|little-arc|arc|default]
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash, randomBytes} from 'node:crypto';
import {mkdtemp, mkdir, readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const provider = process.argv[3];
const expectedRoute = process.argv[4];
const browserNames = {
  'little-crescent': 'Little Crescent', 'little-arc': 'Little Arc', arc: 'Arc', default: 'your default browser',
};
if (process.platform !== 'darwin' || !process.argv[2] || !['apple', 'google', 'microsoft'].includes(provider)) {
  throw Error('Run on macOS with a browser binary and one provider name. This test opens your default browser.');
}
if (expectedRoute !== undefined && !Object.hasOwn(browserNames, expectedRoute)) throw Error('Invalid expected route');
const binary = await findTestBrowser(process.argv[2]);
const opaque = () => randomBytes(32).toString('base64url');
const bearer = opaque();
const authorizationReady = Promise.withResolvers();
let origin, handoff, code, exchanged = false, checked = false, hubLookups = 0, failure;
const server = createServer(async (req, res) => {
  const json = (body, status = 200) => {
    res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'});
    res.end(JSON.stringify(body));
  };
  try {
    const path = new URL(req.url, origin);
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    if (path.pathname === '/api/config') {
      return json({providers: ['apple', 'google', 'microsoft'], nativeOAuthLoopback: true});
    }
    if (path.pathname === '/api/auth/native/start') {
      const input = JSON.parse(Buffer.concat(chunks));
      assert.equal(input.provider, provider);
      assert.equal(input.client_id, 'crescent-desktop');
      assert.equal(input.code_challenge_method, 'S256');
      assert.match(input.state, /^[A-Za-z0-9_-]{32,128}$/);
      assert.match(input.code_challenge, /^[A-Za-z0-9_-]{43}$/);
      assert.ok(Number.isInteger(input.loopback_port) && input.loopback_port >= 1024 && input.loopback_port <= 65535);
      handoff = {state: input.state, challenge: input.code_challenge, port: input.loopback_port, request: opaque()};
      return json({authorization_url: origin + '/api/auth/native/authorize?request=' + handoff.request});
    }
    if (path.pathname === '/api/auth/native/authorize' && handoff && path.searchParams.get('request') === handoff.request) {
      assert.ok(!code, 'Expected one browser to receive the authorization URL');
      code = opaque();
      if (expectedRoute && !await authorizationReady.promise) return json({}, 410);
      const destination = new URL(`http://127.0.0.1:${handoff.port}/oauth/callback`);
      destination.search = new URLSearchParams({code, state: opaque()});
      const stale = await fetch(destination);
      assert.equal(stale.status, 404, 'An unrelated callback must leave the current sign-in pending');
      await stale.arrayBuffer();
      destination.search = new URLSearchParams({code, state: handoff.state});
      res.writeHead(302, {Location: destination.href, 'Cache-Control': 'no-store', 'Referrer-Policy': 'no-referrer'});
      return res.end();
    }
    if (path.pathname === '/api/auth/native/token') {
      const input = JSON.parse(Buffer.concat(chunks));
      assert.ok(code && !exchanged, 'Expected exactly one completed provider redirect');
      assert.ok(input.code === code, 'Wrong authorization code');
      assert.ok(createHash('sha256').update(input.code_verifier).digest('base64url') === handoff.challenge,
        'Native client did not supply the original verifier');
      exchanged = true;
      return json({access_token: bearer, token_type: 'Bearer'});
    }
    if (path.pathname === '/api/auth/get-session' || path.pathname === '/api/hub-setup') {
      assert.ok(exchanged && req.headers.authorization === 'Bearer ' + bearer, 'Expected the new native session');
      if (path.pathname === '/api/hub-setup') {
        assert.deepEqual(JSON.parse(Buffer.concat(chunks)), {action: 'lookup'}, 'Sign-in must not claim a Hub');
        hubLookups++;
        return json({role: 'none', initialized: false, ready: false});
      }
      checked = true;
      return json({session: {id: 'qa'}, user: {name: 'QA', email: 'test@example.invalid', emailVerified: true}});
    }
    return json({}, 404);
  } catch (error) {
    failure = error;
    json({}, 500);
  }
});
await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
origin = 'http://127.0.0.1:' + server.address().port;
const dir = await mkdtemp(join(tmpdir(), 'crescent-social-'));
const profile = join(dir, 'profile');
let child, cdp;
async function until(read, description) {
  for (let i = 0; i < 200; i++) {
    if (failure) throw failure;
    if (child.exitCode !== null || child.signalCode) throw Error('QA browser exited');
    const value = await read();
    if (value) return value;
    await pause(200);
  }
  throw Error('Timed out waiting for ' + description);
}
try {
  await mkdir(join(dir, 'sources'));
  child = spawn(binary, ['--user-data-dir=' + profile, '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1', '--no-default-browser-check', '--force-first-run',
    '--use-mock-keychain', '--disable-features=SystemNotifications,MacAppCodeSignClone',
    '--disable-background-networking', ONLY_LOCAL_HOSTS, '--crescent-import-source-root=' + join(dir, 'sources'),
    '--crescent-accounts-origin=' + origin], {stdio: 'ignore'});
  const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => ''),
    'the fixture browser')).trim().split('\n');
  cdp = await connectCDP('ws://127.0.0.1:' + port + path);
  const page = await until(async () => (await cdp.send('Target.getTargets')).targetInfos.find(
    t => t.url === 'chrome://crescent-welcome/'), 'the standalone Welcome window');
  const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: page.targetId, flatten: true});
  const evaluate = async expression => (await cdp.send('Runtime.evaluate',
    {expression, returnByValue: true, userGesture: true}, sessionId)).result.value;
  const button = `document.querySelector('[data-social-provider="${provider}"]')`;
  await until(() => evaluate(`${button} && ${button}.getBoundingClientRect().width > 0 && !${button}.disabled`),
    'the configured provider');
  await evaluate(button + '.click()');
  if (expectedRoute) {
    const expectedEnd = JSON.stringify(` in ${browserNames[expectedRoute]}.`);
    await until(() => evaluate(`document.getElementById('setup-social-status').textContent.endsWith(${expectedEnd})`),
      `the ${expectedRoute} launch`);
    await until(() => code, 'the selected browser to request the authorization URL');
    authorizationReady.resolve(true);
  }
  // Signing in is the only thing page 1 does; with no library yet the next page is page 2, "How will you use Crescent?" (Just this Mac, or On several devices).
  await until(() => evaluate("document.body.dataset.step === '9'"), 'return to page 2 (How will you use Crescent?)');
  assert.ok(exchanged && checked && hubLookups > 0, 'Expected a redeemed and verified native session and a Hub lookup');
  assert.equal(await evaluate('document.activeElement.id'), 'title-9', 'Expected focus on page 2');
  assert.equal(await evaluate("document.getElementById('title-9').textContent"), 'How will you use Crescent?');
  assert.equal(await evaluate("!!document.getElementById('setup-continue')"), false, 'Page 1 still has a way on without the account');
  if (expectedRoute === 'little-crescent') {
    await until(async () => (await cdp.send('Target.getTargets')).targetInfos.every(
      t => !t.url.startsWith(origin + '/api/auth/native/authorize') &&
           !t.url.startsWith(`http://127.0.0.1:${handoff.port}/oauth/`)),
    'Little Crescent to close after sign-in');
  }
  await until(async () => {
    try {
      const response = await fetch(`http://127.0.0.1:${handoff.port}/oauth/done`);
      await response.arrayBuffer();
      return false;
    } catch (error) {
      return error.cause?.code === 'ECONNREFUSED';
    }
  }, 'the one-time callback listener to close');
  console.log('DEFAULT_BROWSER_PKCE_ROUND_TRIP_PASS', provider, expectedRoute ?? 'route not asserted');
} finally {
  authorizationReady.resolve(false);
  if (cdp) {
    cdp.send('Browser.close').catch(() => {});
    for (let i = 0; i < 30 && child.exitCode === null && !child.signalCode; i++) await pause(100);
    cdp.close();
  }
  if (child && child.exitCode === null && !child.signalCode) {
    const stopped = new Promise(done => child.once('exit', done));
    child.kill('SIGTERM');
    await stopped;
  }
  server.closeAllConnections();
  server.close();
  await rm(dir, {recursive: true, force: true, maxRetries: 5});
}
