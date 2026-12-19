// Copyright 2026 Crescent Authors. MIT License.
// Usage: node tools/chromium-checkout-window-qa.mjs <macOS browser binary>
// A packaged build buys a plan in Welcome against a synthetic accounts service and a synthetic payment page, both on loopback: no real account, payment or Stripe page is reached.
// It checks that the payment page opens in a window of the browser for the signed-in account, that only Stripe's address is opened, that closing, cancelling and paying each
// close the window and are said in Welcome, and that Welcome goes on only when the accounts service reports the plan.
import assert from 'node:assert/strict';
import {execFileSync, spawn} from 'node:child_process';
import {createHash, X509Certificate} from 'node:crypto';
import {once} from 'node:events';
import {mkdtemp, mkdir, readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:https';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, onlyLocalHosts} from './chromium-test-process.mjs';

assert.equal(process.platform, 'darwin', 'Checkout from Welcome is macOS only');
const binary = await findTestBrowser(process.argv[2]);
const domain = 'accounts-dev.crescentbrowser.com', origin = 'https://' + domain, stripe = 'checkout.stripe.com';
const user = {id: 'qa-checkout', email: 'checkout@example.invalid', emailVerified: true, name: 'Checkout QA'};
const token = 'synthetic-checkout-session-token';
const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

const folder = await mkdtemp(join(tmpdir(), 'crescent-checkout-'));
const asked = [], stripeRequests = [];
let answer = null, active = false, failure, server, browser, cdp;
try {
  const profile = join(folder, 'profile'), config = join(folder, 'config'), sources = join(folder, 'sources');
  await Promise.all([mkdir(profile), mkdir(config), mkdir(sources)]);
  const keyPath = join(folder, 'key.pem'), certPath = join(folder, 'cert.pem');
  execFileSync('openssl', ['req', '-x509', '-nodes', '-newkey', 'rsa:2048', '-keyout', keyPath, '-out', certPath, '-days', '1', '-subj', '/CN=' + domain], {stdio: 'ignore'});
  const [key, cert] = await Promise.all([readFile(keyPath), readFile(certPath)]);
  const pin = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');
  server = createServer({key, cert}, async (request, response) => {
    const json = (status, body) => response.writeHead(status, {'Content-Type': 'application/json'}).end(JSON.stringify(body));
    const html = text => response.writeHead(200, {'Content-Type': 'text/html; charset=utf-8'}).end(`<!doctype html><title>${text}</title><h1>${text}</h1>`);
    try {
      const chunks = [];
      for await (const chunk of request) chunks.push(chunk);
      if (request.headers.host === stripe) { stripeRequests.push(request); return html('Synthetic payment page'); }
      if (request.headers.host !== domain) return json(404, {});
      if (request.url === '/checkout-complete' || request.url === '/checkout-cancelled') return html('Synthetic return page');
      if (request.url === '/api/config') return json(200, {providers: [], nativeOAuthLoopback: false});
      if (request.url === '/api/auth/sign-in/email') return json(200, {token, user});
      if (request.headers.authorization !== 'Bearer ' + token) return json(401, {});
      if (request.url === '/api/auth/get-session') return json(200, {session: {id: 'qa'}, user: {...user, hostedAccess: active ? 'entitled' : 'none', ...(active ? {plan: 'cloud-plus'} : {})}});
      if (request.url === '/api/billing') return json(200, {plan: active ? 'cloud-plus' : null, state: active ? 'active' : 'none'});
      if (request.url === '/api/hub-setup') return json(200, {role: 'none', hosting: null, relationship: null, ready: false, initialized: false});
      if (request.url === '/api/computers/checkout') {
        assert.equal(request.method, 'POST');
        assert.match(request.headers['crescent-installation'] ?? '', uuid, 'Checkout was asked for without an installation proof');
        assert.equal(request.headers.cookie, undefined, 'Checkout was asked for with cookies');
        asked.push(JSON.parse(Buffer.concat(chunks)));
        return answer ? json(...answer) : json(200, {url: `https://${stripe}/c/pay/cs_synthetic_${asked.length}`});
      }
      return json(404, {});
    } catch (error) {
      failure = error;
      return json(400, {error: 'invalid_request'});
    }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const at = '127.0.0.1:' + server.address().port;
  browser = spawn(binary, ['--user-data-dir=' + profile, '--crescent-config-dir=' + config, '--crescent-import-source-root=' + sources, '--crescent-accounts-origin=' + origin,
    '--crescent-safe-browsing-proxy=off', '--headless=new', '--force-first-run', '--use-mock-keychain', '--no-default-browser-check', '--no-proxy-server',
    '--disable-background-networking', '--disable-features=SystemNotifications,MacAppCodeSignClone', '--ignore-certificate-errors-spki-list=' + pin,
    onlyLocalHosts([`MAP ${domain} ${at}`, `MAP ${stripe} ${at}`]), '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1'], {stdio: 'ignore'});
  browser.on('error', error => { failure = error; });
  async function waitFor(predicate, label, time = 60_000) {
    const deadline = Date.now() + time;
    while (Date.now() < deadline) {
      if (failure) throw failure;
      if (browser.exitCode !== null || browser.signalCode) throw Error('Browser exited before ' + label);
      const value = await predicate();
      if (value) return value;
      await pause(100);
    }
    throw Error('Timed out waiting for ' + label);
  }
  const devtools = await waitFor(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => ''), 'DevTools', 120_000);
  const [port, path] = devtools.trim().split('\n');
  cdp = await connectCDP('ws://127.0.0.1:' + port + path);
  const targets = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(target => target.type === 'page');
  const attach = async target => (await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  const welcome = await attach(await waitFor(async () => (await targets()).find(target => target.url === 'chrome://crescent-welcome/'), 'Welcome', 120_000));
  async function evaluate(expression, sessionId = welcome) {
    const response = await cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}, sessionId);
    assert.ok(!response.exceptionDetails, 'Could not drive the page: ' + expression);
    return response.result.value;
  }
  const title = () => evaluate("document.getElementById('title-15').textContent");
  const titled = text => waitFor(async () => await title() === text, `"${text}"`);
  const press = id => evaluate(`document.getElementById('${id}').click()`);
  const payment = () => targets().then(all => all.filter(target => target.url.startsWith(`https://${stripe}/`)));
  const paymentShows = number => waitFor(async () => (await payment()).find(target => target.url.endsWith('cs_synthetic_' + number)), 'payment page ' + number);
  const windowGone = () => waitFor(async () => !(await targets()).some(target => /^https:/.test(target.url)), 'the payment window to close');

  await waitFor(() => evaluate("window.crescentWelcome?.step === 1 && !document.getElementById('setup-signin').closest('[hidden]')"), 'the sign-in form');
  await evaluate(`document.getElementById('setup-email-address').value = ${JSON.stringify(user.email)};
    document.getElementById('setup-password').value = 'synthetic-password'; document.getElementById('setup-email').requestSubmit();`);
  await waitFor(() => evaluate("window.crescentWelcome?.step === 9 && !document.getElementById('use-devices').disabled"), 'the choice of how to use Crescent');

  // Refusals first: nothing opens for any of them.
  answer = [200, {url: 'https://checkout.stripe.com.example.invalid/c/pay/cs_wrong'}];
  await press('use-devices');
  await waitFor(() => evaluate("document.querySelector('[data-plan-card=cloud-plus] [data-plan-go]') && !document.querySelector('[data-plan-card=cloud-plus] [data-plan-go]').disabled"), 'the plan cards');
  await evaluate("document.querySelector('[data-plan-card=cloud-plus] [data-plan-go]').click()");
  await titled('Checkout couldn’t open.');
  assert.deepEqual(asked, [{plan: 'cloud-plus', interval: 'month'}]);
  answer = [403, {error: 'computer_session_required'}];
  await press('cloud-primary');
  await titled('Sign in another way for Crescent Cloud.');
  assert.equal((await targets()).length, 1, 'A refusal opened a window');
  assert.equal(stripeRequests.length, 0);
  console.log('PASS a wrong address and a sign-in that cannot set up Crescent Cloud open nothing');

  answer = null;
  await evaluate("crescentWelcome.show(9)");
  await evaluate("document.querySelector('[data-plan-card=cloud-plus] [data-plan-go]').click()");
  const first = await paymentShows(3);
  await titled('Finish paying in the checkout window.');
  assert.equal(stripeRequests.length, 1);
  assert.equal(stripeRequests[0].headers.authorization, undefined, 'The session token went to the payment page');
  assert.equal(stripeRequests[0].headers['crescent-installation'], undefined);
  await press('cloud-reopen');
  await titled('Finish paying in the checkout window.');
  assert.deepEqual([asked.length, (await payment()).length], [3, 1], 'An open payment page is brought forward, not opened twice');
  console.log('PASS the payment page opens once, in a window of the browser, with no account token');

  await cdp.send('Target.closeTarget', {targetId: first.targetId});
  await titled('Checkout isn’t finished.');
  assert.match(await evaluate("document.getElementById('cloud-lede').textContent"), /window was closed/);
  await press('cloud-reopen');
  const second = await attach(await paymentShows(4));
  await evaluate(`location.href = '${origin}/checkout-cancelled'`, second);
  await windowGone();
  await titled('Checkout isn’t finished.');
  assert.match(await evaluate("document.getElementById('cloud-lede').textContent"), /weren’t charged/);
  console.log('PASS closing and cancelling are said in Welcome, and checkout opens again');

  await press('cloud-reopen');
  const third = await attach(await paymentShows(5));
  await evaluate(`location.href = '${origin}/checkout-complete'`, third);
  await windowGone();
  await titled('Confirming your payment…');
  assert.equal(await evaluate('crescentWelcome.step'), 15, 'Welcome went on before the account had the plan');
  active = true;
  // (The stand-in accounts server has no sync service, so the library itself may end in its own error. Nothing is asked of the person either way.)
  await waitFor(() => evaluate("['Setting up your library.', 'Your library isn’t set up yet.'].includes(document.getElementById('title-15').textContent)"), 'the library being set up', 15_000);
  console.log('PASS a paid window closes, and Welcome goes on once the account has the plan');
} finally {
  if (cdp) {
    await cdp.send('Browser.close').catch(() => {});
    cdp.close();
  }
  if (browser?.pid && browser.exitCode === null && !browser.signalCode) {
    const exited = once(browser, 'exit');
    browser.kill('SIGTERM');
    if (!await Promise.race([exited.then(() => true), pause(3000, false, {ref: false})])) {
      browser.kill('SIGKILL');
      await exited;
    }
  }
  if (server) await new Promise(resolve => server.close(resolve));
  await rm(folder, {recursive: true, force: true, maxRetries: 5});
}
