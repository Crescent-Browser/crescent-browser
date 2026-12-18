// Copyright 2026 Crescent Authors. MIT License.
// Usage: node tools/chromium-hosted-lookup-qa.mjs <macOS browser binary>
// A packaged build against a synthetic accounts service on loopback; no real account, Hub or sync service is reached.
// 1. An account with no library yet is looked up at hub-setup with an installation proof, is not asked about Crescent Cloud, and Welcome shows the choice.
// 2. An account whose library is on Crescent Cloud goes on to the hosted vault route, and when that route is not serving Welcome says so in plain words.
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

assert.equal(process.platform, 'darwin', 'This test exercises macOS account setup');
const binary = await findTestBrowser(process.argv[2]);
const domain = 'accounts-dev.crescentbrowser.com';
const origin = 'https://' + domain;
const user = {id: 'qa-hosted-lookup', email: 'hosted-lookup@example.invalid', emailVerified: true, name: 'Hosted Lookup QA'};
const token = 'synthetic-hosted-lookup-session-token';
const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

async function run(cloudLibrary) {
  const folder = await mkdtemp(join(tmpdir(), 'crescent-hosted-lookup-'));
  let server, browser, cdp, failure;
  const requests = [];
  try {
    const profile = join(folder, 'profile');
    const config = join(folder, 'config');
    const sources = join(folder, 'sources');
    await Promise.all([mkdir(profile), mkdir(config), mkdir(sources)]);
    const keyPath = join(folder, 'key.pem');
    const certPath = join(folder, 'cert.pem');
    execFileSync('openssl', ['req', '-x509', '-nodes', '-newkey', 'rsa:2048', '-keyout', keyPath,
      '-out', certPath, '-days', '1', '-subj', '/CN=' + domain], {stdio: 'ignore'});
    const [key, cert] = await Promise.all([readFile(keyPath), readFile(certPath)]);
    const pin = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');
    server = createServer({key, cert}, async (request, response) => {
      const json = (status, body) => response.writeHead(status, {'Content-Type': 'application/json'}).end(JSON.stringify(body));
      try {
        if (request.headers.host !== domain) return json(404, {});
        if (request.url === '/api/config') return json(200, {providers: [], nativeOAuthLoopback: false});
        if (request.url === '/api/auth/sign-in/email') {
          request.resume();
          return json(200, {token, user});
        }
        if (request.headers.authorization !== 'Bearer ' + token) return json(401, {});
        if (request.url === '/api/auth/get-session') return json(200, {session: {id: 'qa'}, user});
        if (request.url === '/api/hosted-hub') {
          assert.equal(request.method, 'GET', 'Nothing may be claimed for a library that already exists');
          assert.match(request.headers['crescent-installation'] ?? '', uuid, 'The hosted lookup lacked an installation proof');
          requests.push('hosted-hub');
          return json(503, {error: 'hosted_unavailable'});
        }
        if (request.url === '/api/hub-setup') {
          const chunks = [];
          for await (const chunk of request) chunks.push(chunk);
          assert.equal(JSON.parse(Buffer.concat(chunks)).action, 'lookup');
          assert.match(request.headers['crescent-installation'] ?? '', uuid, 'The hub-setup lookup lacked an installation proof');
          requests.push('hub-setup');
          return json(200, cloudLibrary
            ? {role: 'client', hosting: 'cloud', relationship: 'qa-cloud-relationship', ready: true, initialized: true}
            : {role: 'none', hosting: null, relationship: null, ready: false, initialized: false});
        }
        return json(404, {});
      } catch (error) {
        failure = error;
        return json(400, {error: 'invalid_request'});
      }
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    browser = spawn(binary, ['--user-data-dir=' + profile, '--crescent-config-dir=' + config,
      '--crescent-import-source-root=' + sources, '--crescent-accounts-origin=' + origin,
      '--headless=new', '--force-first-run', '--use-mock-keychain', '--no-default-browser-check',
      '--no-proxy-server', '--disable-background-networking', '--disable-features=SystemNotifications,MacAppCodeSignClone',
      '--ignore-certificate-errors-spki-list=' + pin, onlyLocalHosts(['MAP ' + domain + ' 127.0.0.1:' + server.address().port]),
      '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1'], {stdio: 'ignore'});
    browser.on('error', error => { failure = error; });
    async function waitFor(predicate, label) {
      const deadline = Date.now() + 120_000;
      while (Date.now() < deadline) {
        if (failure) throw failure;
        if (browser.exitCode !== null || browser.signalCode) throw Error('Browser exited before ' + label);
        const value = await predicate();
        if (value) return value;
        await pause(125);
      }
      throw Error('Timed out waiting for ' + label);
    }
    const active = await waitFor(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => ''), 'DevTools');
    const [port, path] = active.trim().split('\n');
    cdp = await connectCDP('ws://127.0.0.1:' + port + path);
    const target = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos
      .find(candidate => candidate.url === 'chrome://crescent-welcome/'), 'Welcome');
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
    async function evaluate(expression) {
      const response = await cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}, sessionId);
      assert.ok(!response.exceptionDetails, 'Could not drive Welcome');
      return response.result.value;
    }
    await waitFor(() => evaluate("window.crescentWelcome?.step === 1 && !document.getElementById('setup-signin').closest('[hidden]')"), 'the sign-in form');
    await evaluate(`document.getElementById('setup-email-address').value = ${JSON.stringify(user.email)};
      document.getElementById('setup-password').value = 'synthetic-password';
      document.getElementById('setup-email').requestSubmit();`);
    if (cloudLibrary) {
      await waitFor(() => evaluate("window.crescentWelcome?.step === 11 && document.getElementById('client-message').textContent.includes('Crescent Cloud isn\\u2019t available')"),
        'the Crescent Cloud refusal');
      assert.ok(requests.indexOf('hub-setup') >= 0 && requests.indexOf('hosted-hub') > requests.indexOf('hub-setup'),
        'The hosted route must be asked only after hub-setup says the library is on Cloud');
      console.log('PASS an account on Crescent Cloud is taken to the hosted route with an installation proof, and a refusal is said plainly');
    } else {
      await waitFor(() => evaluate("window.crescentWelcome?.step === 9 && !document.getElementById('use-local').disabled && !document.getElementById('plan-go-free').disabled"), 'the choice of how to use Crescent (page 2)');
      assert.ok(requests.includes('hub-setup'), 'The browser never asked hub-setup');
      assert.ok(!requests.includes('hosted-hub'), 'An account with no library was asked about Crescent Cloud before any choice');
      console.log('PASS a fresh Profile is offered the choice after one hub-setup lookup with an installation proof');
    }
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
}

await run(false);
await run(true);
