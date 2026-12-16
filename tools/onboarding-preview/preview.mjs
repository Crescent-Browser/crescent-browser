// Copyright 2026 Crescent Authors. MIT License.
// Opens the real onboarding page (chromium/crescent/onboarding/welcome.*) from disk in Chrome for Testing, with the browser's
// side answered by native-stub.js, and takes screenshots of the Hub choice, Crescent Cloud checkout and sync checklist.
// It builds nothing and touches no profile: the browser runs headless with a throwaway --user-data-dir.
//
//   node tools/onboarding-preview/preview.mjs [output-directory]     (default: build/onboarding-shots)
//
// Chrome for Testing is found through CRESCENT_PREVIEW_CHROME (the executable), else in ~/.cache/puppeteer/chrome.
// While it runs it also checks what each screen shows and exits non-zero when a check fails.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createServer} from 'node:http';
import {existsSync, readdirSync, readFileSync} from 'node:fs';
import {mkdir, mkdtemp, rm} from 'node:fs/promises';
import {homedir, tmpdir} from 'node:os';
import {basename, dirname, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {connectCDP} from '../chromium-cdp-client.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const outDir = resolve(process.argv[2] || join(root, 'build/onboarding-shots'));
const pause = ms => new Promise(r => setTimeout(r, ms));

function findChrome() {
  if (process.env.CRESCENT_PREVIEW_CHROME) return process.env.CRESCENT_PREVIEW_CHROME;
  const base = join(homedir(), '.cache/puppeteer/chrome');
  for (const version of existsSync(base) ? readdirSync(base).sort().reverse() : []) {
    for (const app of ['chrome-mac-arm64', 'chrome-mac-x64', 'chrome-mac']) {
      const path = join(base, version, app, 'Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing');
      if (existsSync(path)) return path;
    }
  }
  throw new Error('Chrome for Testing not found: set CRESCENT_PREVIEW_CHROME to its executable');
}

// The page is served the way the browser serves it: every resource at its basename.
function resourceMap() {
  const files = new Map();
  const add = directory => {
    for (const entry of readdirSync(directory, {withFileTypes: true})) {
      if (entry.isDirectory()) add(join(directory, entry.name));
      else if (!files.has(entry.name)) files.set(entry.name, join(directory, entry.name));
    }
  };
  add(join(root, 'chromium/crescent/onboarding'));
  files.set('prism-engine.js', join(root, 'design/prism-engine.js'));
  return files;
}
const types = {'.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.png': 'image/png',
  '.woff2': 'font/woff2', '.webp': 'image/webp', '.jpg': 'image/jpeg', '.ttf': 'font/ttf'};

const files = resourceMap();
const server = createServer((request, response) => {
  const name = basename(new URL(request.url, 'http://x').pathname) || 'welcome.html';
  const path = files.get(name);
  if (!path) { response.writeHead(404).end(); return; }
  response.writeHead(200, {'content-type': types[name.slice(name.lastIndexOf('.'))] || 'application/octet-stream'});
  response.end(readFileSync(path));
});
await new Promise(ok => server.listen(0, '127.0.0.1', ok));
const origin = `http://127.0.0.1:${server.address().port}`;

const profile = await mkdtemp(join(tmpdir(), 'crescent-onboarding-preview-'));
await mkdir(outDir, {recursive: true});
const chrome = spawn(findChrome(), ['--headless=new', `--user-data-dir=${profile}`, '--remote-debugging-port=0', '--no-first-run',
  '--no-default-browser-check', '--hide-scrollbars', '--force-color-profile=srgb', 'about:blank'], {stdio: 'ignore'});
let browser;
try {
  let endpoint = '';
  for (let i = 0; i < 200 && !endpoint; i++, await pause(100)) {
    try {
      const [port, path] = readFileSync(join(profile, 'DevToolsActivePort'), 'utf8').trim().split('\n');
      if (path) endpoint = `ws://127.0.0.1:${port}${path}`;
    } catch {}
  }
  assert.ok(endpoint, 'Chrome for Testing did not open its debugger');
  browser = await connectCDP(endpoint);
  const {targetId} = await browser.send('Target.createTarget', {url: 'about:blank'});
  const {sessionId} = await browser.send('Target.attachToTarget', {targetId, flatten: true});
  const cdp = (method, params) => browser.send(method, params, sessionId);
  // The onboarding window: about 950 x 560 CSS pixels. The page is driven at density 1 (headless Chrome mislocates synthetic
  // pointer moves when the emulated density is 2); the screenshots are taken at twice the pixel density with a clip scale.
  await cdp('Emulation.setDeviceMetricsOverride', {width: 950, height: 560, deviceScaleFactor: 1, mobile: false});
  await cdp('Page.enable');
  await cdp('Page.addScriptToEvaluateOnNewDocument', {source: readFileSync(join(dirname(fileURLToPath(import.meta.url)), 'native-stub.js'), 'utf8')});
  const page = async expression => {
    const result = await cdp('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true});
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description || result.exceptionDetails.text);
    return result.result.value;
  };
  const until = async (expression, label, ms = 8000) => {
    for (let waited = 0; waited < ms; waited += 100, await pause(100)) if (await page(`Boolean(${expression})`)) return;
    throw new Error('Timed out: ' + label);
  };
  const center = async selector => page(`(() => { const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect();
    return {x: r.x + r.width / 2, y: r.y + r.height / 2}; })()`);
  const move = async (x, y) => cdp('Input.dispatchMouseEvent', {type: 'mouseMoved', x, y});
  const hover = async selector => { const p = await center(selector); await move(p.x, p.y); await pause(500); };
  const click = async selector => {
    const p = await center(selector);
    await move(p.x, p.y);
    await cdp('Input.dispatchMouseEvent', {type: 'mousePressed', x: p.x, y: p.y, button: 'left', clickCount: 1});
    await cdp('Input.dispatchMouseEvent', {type: 'mouseReleased', x: p.x, y: p.y, button: 'left', clickCount: 1});
    await pause(350);
  };
  const shot = async (name, {keepPointer = false} = {}) => {
    if (!keepPointer) await move(2, 2);
    await pause(450);  // let the transitions finish
    const {data} = await cdp('Page.captureScreenshot', {format: 'png', clip: {x: 0, y: 0, width: 950, height: 560, scale: 2}});
    const path = join(outDir, name + '.png');
    await (await import('node:fs/promises')).writeFile(path, Buffer.from(data, 'base64'));
    console.log('shot', path);
  };
  const visible = selector => page(`(() => { const e = document.querySelector(${JSON.stringify(selector)});
    return !!e && !e.closest('[hidden]') && !!e.getClientRects().length; })()`);
  const text = selector => page(`(document.querySelector(${JSON.stringify(selector)})?.textContent ?? '').replace(/\\s+/g, ' ').trim()`);
  const step = () => page('crescentWelcome.step');
  const overflowing = () => page(`[...document.querySelectorAll('.step:not([hidden]) *, .cloud-pricing *')].filter(e => e.getClientRects().length &&
    e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).overflowX === 'visible' && e.children.length === 0 && e.clientWidth > 0)
    .map(e => e.className + ':' + e.textContent.slice(0, 30))`);

  await cdp('Page.navigate', {url: `${origin}/welcome.html`});
  await until('document.body.dataset.ready === "true" && crescentWelcome.step === 9', 'the Hub step');

  // 01: nothing selected.
  assert.ok(await visible('#setup-cloud') && !(await page("document.getElementById('setup-cloud').disabled")), 'Crescent Cloud is a real option');
  assert.equal(await text('#setup-host-tag'), 'Free');
  assert.equal(await text('#setup-cloud-tag'), 'Paid');
  assert.equal(await text('#setup-cloud-line'), 'We host your Hub · from $1.99/month');
  assert.ok(!(await visible('#cloud-pricing')), 'No plans before Cloud is looked at');
  await shot('01-hub-step');
  await page("document.documentElement.dataset.mode = 'mono'");
  await shot('14-hub-step-mono');
  await page("document.documentElement.dataset.mode = 'spectrum'");

  // 02: hovering Crescent Cloud shows the plans, Monthly.
  await hover('#setup-cloud');
  assert.ok(await visible('#cloud-pricing'), 'Hover shows the plans');
  assert.equal(await page("document.querySelector('#sync-tour [aria-pressed=true]').dataset.slide"), 'cloud', 'The picture behind the plans is the cloud one');
  assert.equal(await page("document.querySelector('[data-interval][aria-checked=true]').dataset.interval"), 'month');
  assert.match(await text('#pricing-plans'), /\$1\.99/);
  assert.match(await text('.cloud-pricing'), /Prices in US dollars, before tax\. Stripe shows your currency and tax at checkout\. Cancel any time\./);
  await shot('02-cloud-hover-monthly', {keepPointer: true});

  // 03: selected, Yearly, Plus card.
  await click('#setup-cloud');
  await click('[data-interval="year"]');
  await click('[data-plan="plus"]');
  assert.equal(await page("document.querySelector('[data-plan][aria-checked=true]').dataset.plan"), 'plus');
  assert.match(await text('[data-plan="plus"]'), /\$69\.99.*\$48\.99/);
  assert.equal(await page("document.getElementById('cloud-pick-continue').disabled"), false);
  assert.deepEqual(await overflowing(), []);
  await shot('03-cloud-selected-yearly-plus');

  // 04: signed out: the checkout step asks for an account.
  await page("__scenario.account = 'guest'");
  await click('#cloud-pick-continue');
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'signIn'", 'the sign-in prompt');
  assert.equal(await text('#title-15'), 'Crescent Cloud needs an account.');
  await shot('04-cloud-needs-account');

  // 05: signing in comes back to the checkout with the plan kept; the gate is on.
  await page("__scenario.account = 'choose'; __scenario.server.cloudCheckoutAvailable = true");
  await click('#cloud-primary');
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'ready'", 'the checkout after signing in');
  assert.equal(await page('crescentWelcome.cloud.plan'), 'plus');
  assert.equal(await text('#cloud-primary'), 'Continue to secure checkout');
  assert.match(await text('#cloud-note'), /Checkout opens in your web browser\. Payments are handled by Stripe\./);
  await shot('05-cloud-ready-gate-on');

  // 06: waiting for the payment; the page polls the entitlement.
  await page('__scenario.calls.length = 0');
  await click('#cloud-primary');
  await until("crescentWelcome.cloud.phase === 'waiting'", 'waiting');
  assert.deepEqual(await page("__scenario.calls.find(c => c[0] === 'openCloudCheckout').slice(1)"), [{plan: 'plus', interval: 'year'}]);
  await shot('06-cloud-waiting');
  await until("__scenario.calls.filter(c => c[0] === 'cloudEntitlement').length >= 2", 'a poll of the entitlement', 9000);

  // 12: the person closes checkout without paying.
  await click('#cloud-closed');
  await until("crescentWelcome.cloud.phase === 'error' && crescentWelcome.cloud.error === 'cancelled'", 'the cancelled state');
  assert.equal(await text('#title-15'), 'No payment yet.');
  await shot('12-cloud-payment-cancelled');
  // 13: checkout cannot open because the Mac is offline.
  await page("__scenario.checkout = {error: 'offline'}");
  await click('#cloud-primary');
  await until("crescentWelcome.cloud.phase === 'error' && crescentWelcome.cloud.error === 'offline'", 'the offline state');
  await shot('13-cloud-offline');

  // 07: payment goes through: the poll sees the entitlement and the page says so.
  await page("__scenario.checkout = {opened: true}");
  await click('#cloud-primary');
  await until("crescentWelcome.cloud.phase === 'waiting'", 'waiting again');
  await page("__scenario.entitlement = {state: 'active', plan: 'plus', devices: 6, storageBytes: 25e9}");
  await until("crescentWelcome.cloud.phase === 'active'", 'the active state', 9000);
  assert.equal(await text('#title-15'), 'Crescent Cloud is ready.');
  assert.match(await text('#cloud-summary'), /Cloud Plus.*6 devices · 25 GB storage/);
  await shot('07-cloud-ready');

  // 08: the gate off: everything is visible and selectable, only the button is not available.
  await page("__scenario.entitlement = {state: 'none'}; __scenario.server.cloudCheckoutAvailable = false; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'the Hub step again');
  assert.equal(await page('crescentWelcome.cloud.chosen'), true, 'The choice is kept when coming back');
  await page('__scenario.calls.length = 0');
  await click('#cloud-pick-continue');
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'ready'", 'the gate-off checkout');
  assert.equal(await text('#cloud-primary'), 'Coming soon to this Mac');
  assert.ok(await page("document.getElementById('cloud-primary').disabled"));
  assert.match(await text('#cloud-note'), /accounts\.crescentbrowser\.com/);
  assert.deepEqual(await page("__scenario.calls.filter(c => ['cloudEntitlement', 'openCloudCheckout'].includes(c[0]))"), [], 'No Cloud message is sent while the gate is off');
  await shot('08-cloud-gate-off');

  // 09-11: the checklist.
  await page("__scenario.localNetwork = 'denied'; __scenario.server.macSettings.login = 'disabled'; crescentWelcome.openChecklist('host')");
  await until("document.querySelectorAll('#checklist .check-row').length === 4 && document.querySelector('[data-row=localNetwork] .pill').textContent === 'Not allowed'", 'the host checklist');
  assert.match(await text('.check-hint'), /Tailscale and Crescent Cloud work without it\./);
  assert.deepEqual(await overflowing(), []);
  await shot('09-checklist-host-denied');
  await click('#check-continue');
  assert.ok(await visible('#check-warning'), 'Continuing with a needed row off warns');
  assert.equal(await text('#check-continue'), 'Continue anyway');
  await shot('15-checklist-host-warning');

  await page("__scenario.localNetwork = 'allowed'; __scenario.server.macSettings.login = 'enabled'; crescentWelcome.openChecklist('other')");
  await until("document.querySelectorAll('#checklist .check-row').length === 3 && document.querySelector('[data-row=localNetwork] .pill').textContent === 'Allowed'", 'the other-Mac checklist');
  assert.ok(!(await visible('[data-row=login]')), 'Open at login is for the Hub Mac only');
  await shot('10-checklist-other-allowed');

  await page("crescentWelcome.openChecklist('cloud')");
  await until("document.querySelectorAll('#checklist .check-row').length === 2", 'the Cloud checklist');
  await shot('11-checklist-cloud');
  console.log('preview checks passed');
} finally {
  browser?.close();
  chrome.kill();
  server.close();
  await rm(profile, {recursive: true, force: true}).catch(() => {});
}
