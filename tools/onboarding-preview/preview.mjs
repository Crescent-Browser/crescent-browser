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
for (const old of readdirSync(outDir)) if (old.endsWith('.png')) await rm(join(outDir, old));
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
  // A string as a JavaScript literal for the page's code: JSON plus escapes for the characters that could end a script or a line.
  const literal = value => JSON.stringify(String(value)).replace(/[<>\/\u2028\u2029]/g, c => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0'));
  const page = async expression => {
    const result = await cdp('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true});
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description || result.exceptionDetails.text);
    return result.result.value;
  };
  const until = async (expression, label, ms = 8000) => {
    for (let waited = 0; waited < ms; waited += 100, await pause(100)) if (await page(`Boolean(${expression})`)) return;
    throw new Error('Timed out: ' + label);
  };
  const center = async selector => page(`(() => { const r = document.querySelector(${literal(selector)}).getBoundingClientRect();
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
  const visible = selector => page(`(() => { const e = document.querySelector(${literal(selector)});
    return !!e && !e.closest('[hidden]') && !!e.getClientRects().length; })()`);
  const text = selector => page(`(document.querySelector(${literal(selector)})?.textContent ?? '').replace(/\\s+/g, ' ').trim()`);
  const step = () => page('crescentWelcome.step');
  const overflowing = () => page(`[...document.querySelectorAll('.step:not([hidden]) *, .cloud-pricing *')].filter(e => e.getClientRects().length &&
    e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).overflowX === 'visible' && e.children.length === 0 && e.clientWidth > 0)
    .map(e => e.className + ':' + e.textContent.slice(0, 30))`);

  await cdp('Page.navigate', {url: `${origin}/welcome.html`});
  await until('document.body.dataset.ready === "true" && crescentWelcome.step === 9', 'the Hub step');
  const calls = name => page(`__scenario.calls.filter(c => c[0] === ${literal(name)})`);
  const pill = row => text(`[data-row=${row}] .pill`);
  const rows = () => page("[...document.querySelectorAll('#checklist [data-row]')].map(r => r.dataset.row)");

  // 01: nothing selected, the gate off (as in a build without hosted sync).
  assert.ok(await visible('#setup-cloud') && !(await page("document.getElementById('setup-cloud').disabled")), 'Crescent Cloud is a real option');
  assert.equal(await text('#setup-host-tag'), 'Free');
  assert.equal(await text('#setup-cloud-tag'), 'Paid');
  assert.equal(await text('#setup-cloud-soon'), 'Coming soon');
  assert.equal(await text('#setup-host-line'), 'Runs on your own Mac · end-to-end encrypted · no subscription');
  assert.equal(await text('#setup-cloud-line'), 'We host your Hub · from $1.99/month');
  assert.ok(!(await visible('#cloud-pricing')), 'No plans before Cloud is looked at');
  assert.ok(!(await visible('#setup-cloud-cta')), 'No call to action before Cloud is chosen');
  await shot('01-hub-step-gate-off');
  await page("document.documentElement.dataset.mode = 'mono'");
  await shot('02-hub-step-mono');
  await page("document.documentElement.dataset.mode = 'spectrum'");

  // The gate on from here (a build with hosted sync). 03: hovering Crescent Cloud shows the plans, Monthly.
  await page("__scenario.server.cloudCheckoutAvailable = true; crescentWelcome.show(9)");
  await until('crescentWelcome.step === 9', 'the Hub step');
  assert.ok(!(await visible('#setup-cloud-soon')), 'No coming-soon tag when checkout is available');
  await hover('#setup-cloud');
  assert.ok(await visible('#cloud-pricing'), 'Hover shows the plans');
  assert.equal(await page("document.querySelector('#sync-tour [aria-pressed=true]').dataset.slide"), 'cloud', 'The picture behind the plans is the cloud one');
  assert.equal(await page("document.querySelector('[data-interval][aria-checked=true]').dataset.interval"), 'month');
  assert.match(await text('#pricing-plans'), /\$1\.99/);
  assert.equal(await page("getComputedStyle(document.querySelector('.sync-tour figcaption')).visibility"), 'hidden', 'The tour caption hides under the plans');
  assert.match(await text('.cloud-pricing'), /Prices in US dollars, before tax\. Stripe shows your currency and tax at checkout\. Cancel any time\./);
  await shot('03-cloud-hover-monthly', {keepPointer: true});
  // Hovering an own-Mac option takes the plans away from its picture.
  await hover('#setup-host');
  assert.ok(!(await visible('#cloud-pricing')), 'The plans do not sit over the Personal Hub picture');

  // 04: the card is chosen and a plan picked: it is the pay button.
  await click('#setup-cloud');
  assert.equal(await text('#setup-cloud-cta'), 'Pick a plan on the right');
  assert.equal(await page("document.querySelectorAll('[data-primary]:not([hidden])').length && document.querySelector('#setup-cloud').hasAttribute('data-primary')"), false);
  await click('[data-plan="cloud"]');
  assert.equal(await text('#setup-cloud-line'), '$1.99 / month');
  assert.equal(await text('#setup-cloud-cta'), 'Continue to payment →');
  assert.equal(await page("document.querySelectorAll('section.step[data-step=\"9\"] [data-primary]:not([hidden])').length"), 1, 'One primary on the Hub step');
  assert.equal(await visible('#cloud-pick'), false);
  await shot('04-cloud-card-monthly-cloud');
  await click('[data-interval="year"]');
  await click('[data-plan="cloud-plus"]');
  assert.equal(await text('#setup-cloud-line'), 'Cloud Plus · $48.99 / year');
  assert.match(await text('[data-plan="cloud-plus"]'), /\$69\.99.*\$48\.99/);
  assert.match(await page("document.querySelector('[data-plan=cloud-plus]').getAttribute('aria-label')"), /Crescent Cloud Plus, \$48\.99 per year, launch offer · 30% off, regular \$69\.99, 6 devices, 25 GB storage/);
  assert.equal(await page("document.querySelectorAll('#pricing-plans ul').length"), 0);
  assert.deepEqual(await overflowing(), []);
  await shot('05-cloud-card-yearly-plus');
  // The gate off: the plan stays visible, the call to action says what is true.
  await page("__scenario.server.cloudCheckoutAvailable = false; crescentWelcome.show(9)");
  await until('crescentWelcome.step === 9', 'the Hub step with the gate off');
  assert.equal(await text('#setup-cloud-cta'), 'Coming soon');
  assert.match(await text('#setup-cloud-note'), /Crescent Cloud comes to Crescent Browser in a later update\./);
  assert.ok(!/accounts\.crescentbrowser\.com/.test(await text('body')), 'No website is named');
  await page('__scenario.calls.length = 0');
  await click('#setup-cloud');
  assert.equal(await step(), 9, 'Pressing the card does nothing while the gate is off');
  assert.deepEqual(await page("__scenario.calls.filter(c => ['cloudEntitlement', 'openCloudCheckout'].includes(c[0]))"), [], 'No Cloud message is sent while the gate is off');
  await shot('06-cloud-card-gate-off');

  // 07: gate on, signed out: one press goes to sign-in, and comes back to checkout by itself.
  await page("__scenario.server.cloudCheckoutAvailable = true; crescentWelcome.show(9)");
  await until('crescentWelcome.step === 9', 'the Hub step');
  await pause(300);
  await page("__scenario.account = 'guest'; __scenario.calls.length = 0");
  await click('#setup-cloud');
  await until("crescentWelcome.step === 1 && crescentWelcome.cloud.resume === true", 'the account step');
  await shot('07-cloud-sign-in');
  await page("__scenario.account = 'choose'; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'waiting'", 'checkout opened by itself after signing in');
  assert.deepEqual(await page("__scenario.calls.find(c => c[0] === 'openCloudCheckout').slice(1)"), [{plan: 'cloud-plus', interval: 'year'}]);
  assert.equal((await calls('openCloudCheckout')).length, 1);
  // 08: waiting; three buttons sit in a tidy grid. Escape does not leave a payment.
  assert.deepEqual(await overflowing(), []);
  await shot('08-cloud-waiting');
  await page("document.dispatchEvent(new KeyboardEvent('keydown', {key: 'Escape'}))");
  assert.equal(await step(), 15, 'Escape does not leave a waiting payment');
  await until("__scenario.calls.filter(c => c[0] === 'cloudEntitlement').length >= 2", 'a poll of the entitlement', 9000);

  // 09: "I prefer free self-hosting" goes back to the Hub choices with Crescent Cloud let go and this Mac's own Hub in focus.
  assert.equal(await text('#cloud-self-host'), 'I prefer free self-hosting');
  await click('#cloud-self-host');
  await until("crescentWelcome.step === 9 && crescentWelcome.cloud.chosen === false && document.activeElement.id === 'setup-host'", 'the free Hub choice in focus');
  assert.ok(!(await visible('#cloud-pricing')), 'The plans are gone');
  await shot('09-self-hosting-chosen');
  // A payment that went through all the same is not lost: the Hub step says so.
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9}; crescentWelcome.show(9)");
  await until("document.getElementById('setup-cloud-line').textContent === 'Crescent Cloud Plus is active on your account'", 'the paid plan on the Hub step');
  await page("__scenario.entitlement = {state: 'none'}");
  // Checkout opened before is offered again rather than opened by itself.
  await click('#setup-cloud');
  await click('#setup-cloud');
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'ready'", 'checkout offered again');
  await click('#cloud-primary');
  await until("crescentWelcome.cloud.phase === 'waiting'", 'waiting again');
  // 10: checkout cannot be reopened because the Mac is offline.
  await page("__scenario.checkout = {error: 'offline'}");
  await click('#cloud-reopen');
  await until("crescentWelcome.cloud.phase === 'error' && crescentWelcome.cloud.error === 'offline'", 'the offline state');
  await shot('10-cloud-offline');
  // The payment went through after all: Try again reads the subscription first and does not open checkout again.
  await page("__scenario.calls.length = 0; __scenario.checkout = {opened: true}; __scenario.entitlement = {state: 'pending'}");
  await click('#cloud-primary');
  await until("crescentWelcome.cloud.phase === 'waiting'", 'waiting after reading a pending payment');
  assert.equal((await calls('openCloudCheckout')).length, 0, 'Try again read the subscription before opening checkout');

  // 11: payment goes through: straight to the checklist, with no page in between.
  await page(`globalThis.__titles = []; new MutationObserver(() => __titles.push(document.getElementById('title-15').textContent))
    .observe(document.getElementById('title-15'), {childList: true, characterData: true, subtree: true})`);
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9}");
  await until("crescentWelcome.step === 16 && crescentWelcome.checklist.kind === 'cloud'", 'the checklist after paying', 9000);
  assert.deepEqual(await page('__titles'), [], 'No payment page shows in between');
  await hover('#title-16');  // the pointer was left where the pay button stood

  // 11a-11c: the library is made while the checklist shows, and its Recovery Kit is the Needed row until it is saved.
  await until("document.querySelector('[data-row=cloudKit] .pill')?.textContent === 'Not saved'", 'the Recovery Kit row');
  assert.deepEqual(await rows(), ['defaultBrowser', 'cloudKit', 'login', 'notifications']);
  assert.ok(await page("document.getElementById('check-back').hidden"), 'No way back once the library exists');
  assert.equal(await page("[...document.querySelectorAll('[data-row=cloudKit] [data-check]')].map(b => b.textContent).join('|')"), 'Save…|Copy');
  assert.match(await text('#check-lede'), /Needed for sync: save your recovery kit\./);
  await shot('11a-checklist-cloud-kit');
  await click('#check-continue');
  assert.match(await text('#check-warning'), /^Without this, your library isn’t synced yet/);
  await click('[data-check="saveCloudKit"]');
  await until("document.querySelector('[data-check=confirmCloudKit]')", 'the confirm button after saving');
  assert.match(await text('[data-row=cloudKit] .check-why'), /Recovery Kit file saved\./);
  assert.deepEqual((await calls('accountSetup')).map(c => c[1]).filter(a => ['cloud', 'saveKit'].includes(a)), ['cloud', 'saveKit']);
  assert.deepEqual(await overflowing(), []);
  await shot('11b-checklist-cloud-kit-saved');
  await click('[data-check="confirmCloudKit"]');
  await until("document.querySelector('[data-row=cloudHub] .pill')", 'the library is set up');
  await page('document.activeElement?.blur()');
  await hover('#title-16');

  // 12-14: the checklist for Cloud: the default browser is the hero row, in each of its states.
  assert.equal(await page('crescentWelcome.checklist.kind'), 'cloud');
  assert.deepEqual(await rows(), ['defaultBrowser', 'cloudHub', 'login', 'notifications']);
  assert.equal(await pill('defaultBrowser'), 'Not default');
  assert.equal(await page('[...document.querySelectorAll(".check-hero [data-check]")].map(b => b.textContent).join("|")'), 'Make Crescent my default browser|Try it for 7 days');
  assert.equal(await page('crescentWelcome.checklist.scene'), 'defaultBrowser');
  assert.ok(await page('document.getElementById("showcase").getBoundingClientRect().width > 100'), 'The showcase is on the right');
  assert.ok((await calls('localNetworkStatus')).length === 0, 'Local network is not asked for on a Cloud checklist');
  assert.deepEqual(await overflowing(), []);
  await shot('12-checklist-cloud-hero-not-default');
  // Open at login and Notifications are switches: they slide at once, go both ways and keep the keyboard.
  const isOn = action => page(`document.querySelector('[data-check=${action}]').getAttribute('aria-checked')`);
  for (const [action, message] of [['toggleLogin', 'setOpenAtLogin'], ['toggleNotifications', 'setNotifications']]) {
    assert.equal(await isOn(action), 'false', action + ' starts off');
    for (const on of [true, false, true]) {
      await page(`__scenario.calls.length = 0; document.querySelector('[data-check=${action}]').focus(); document.activeElement.click()`);
      assert.equal(await isOn(action), String(on), action + ' moves at once');
      await pause(350);
      assert.equal(await isOn(action), String(on), action + ' stays');
      assert.deepEqual((await calls(message)).map(c => c[1]), [on]);
      assert.equal(await page('document.activeElement.dataset.check'), action, 'the switch keeps the keyboard');
    }
  }
  assert.equal(await page("document.querySelectorAll('[data-row=login] .pill, [data-row=notifications] .pill').length"), 0);
  await shot('12b-checklist-switches-on');
  await page('__scenario.calls.length = 0');
  await click('[data-check="tryDefault"]');
  await until("document.querySelector('[data-row=defaultBrowser] .pill').textContent === 'Trying · 7 days left'", 'the trial');
  assert.deepEqual(await page("__scenario.calls.find(c => c[0] === 'setDefaultBrowser').slice(1)"), [{mode: 'trial', days: 7}]);
  await shot('13-checklist-hero-trying');
  await click('[data-check="makeDefault"]');
  await until("document.querySelector('[data-row=defaultBrowser] .pill').textContent === 'Default'", 'the default');
  assert.deepEqual(await page("__scenario.calls.filter(c => c[0] === 'setDefaultBrowser').pop().slice(1)"), [{mode: 'always'}]);
  await shot('14-checklist-hero-default');
  // A browser without the trial gets the plain request and no trial button.
  await page("__scenario.server.defaultBrowserTrialAvailable = false; __scenario.defaultBrowser = {state: 'other', detail: '', offer: true}; __scenario.calls.length = 0; crescentWelcome.openChecklist('cloud')");
  await until("document.querySelector('[data-row=defaultBrowser] .pill')?.textContent === 'Not default'", 'the plain checklist');
  assert.equal(await page('document.querySelectorAll("[data-check=tryDefault]").length'), 0);
  await click('[data-check="makeDefault"]');
  assert.deepEqual(await page("__scenario.calls.find(c => c[0] === 'setDefaultBrowser')"), ['setDefaultBrowser']);
  await page("__scenario.server.defaultBrowserTrialAvailable = true; __scenario.defaultBrowser = {state: 'other', detail: '', offer: true}");
  // 15: the Cloud row's picture.
  await page('crescentWelcome.openChecklist("cloud")');
  await until("document.querySelector('[data-row=defaultBrowser] .pill')?.textContent === 'Not default'", 'the Cloud checklist again');
  await hover('[data-row="cloudHub"]');
  assert.equal(await page('crescentWelcome.checklist.scene'), 'cloudHub');
  assert.equal(await pill('cloudHub'), 'Included');
  await shot('15-scene-cloud-hub', {keepPointer: true});

  // 15b-15d: what stops Crescent Cloud is said in its row, with Try again.
  await page("__scenario.cloudSetup.cloud = 'cloudError'; __scenario.accountExtra = {hostedProblem: 'Your Crescent Cloud plan is not active.'}");
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud', devices: 2, storageBytes: 1e9}; __scenario.account = 'choose'; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'the Hub step');
  await click('#setup-cloud');
  await page("document.querySelector('[data-plan=cloud]').click()");
  await click('#setup-cloud');
  await until("crescentWelcome.step === 16 && document.querySelector('[data-row=cloudKit] .pill')?.textContent === 'Not set up'", 'the refusal in the row');
  assert.match(await text('[data-row=cloudKit] .check-why'), /Your Crescent Cloud plan is not active\./);
  assert.equal(await text('[data-row=cloudKit] [data-check]'), 'Try again');
  assert.ok(!(await page("document.getElementById('check-back').hidden")), 'Back is offered while nothing exists');
  await shot('15b-checklist-cloud-error');
  await click('#check-back');
  await until("crescentWelcome.step === 9 && !document.getElementById('setup-host').disabled", 'the Hub choices again after going back');
  await page("__scenario.cloudSetup.cloud = 'cloudKit'; __scenario.accountExtra = {}");

  // 15e: a second Mac: the account's library is on Crescent Cloud, and this Mac waits with its code.
  await page("__scenario.account = 'cloudWaiting'; __scenario.accountExtra = {hosted: true, hostedRequestCode: '1A2B-3C4D-5E6F'}; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 11 && document.getElementById('title-11').textContent === 'Approve this Mac.'", 'the waiting Mac');
  assert.match(await text('#client-message'), /Settings › Account and approve this Mac\. Check that it shows the code 1A2B-3C4D-5E6F\./);
  assert.ok(!(await visible('#client-network')), 'No Personal Hub notice on Crescent Cloud');
  assert.ok(!(await visible('#route-panel-client')), 'No VPN route on Crescent Cloud');
  assert.deepEqual(await overflowing(), []);
  assert.equal(await page("document.querySelector('#sync-tour [data-slide=cloud]').getAttribute('aria-pressed')"), 'true', 'The picture is the cloud one');
  assert.ok(!/Paid/.test(await text('#tour-copy')), 'A Mac that waits to join is not told a price');
  await shot('15e-cloud-waiting-for-approval');
  await page("__scenario.account = 'connected'; __scenario.accountExtra = {hosted: true, joined: true}");
  await until("document.getElementById('title-11').textContent === 'Your library is here.'", 'approved and connected', 9000);
  await shot('15f-cloud-joined');

  // 15g: an account with a Personal Hub is told, before anything is paid, that moving comes later.
  await page("__scenario.account = 'choose'; __scenario.accountExtra = {}; __scenario.entitlement = {state: 'none'}; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'the Hub step again');
  await page("__scenario.account = 'hubOffline'; __scenario.accountExtra = {personalHub: true}; __scenario.calls.length = 0; crescentWelcome.show(15)");
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.error === 'personalHub'", 'the Personal Hub answer');
  assert.equal(await text('#cloud-primary'), 'Keep my Personal Hub');
  assert.equal((await calls('openCloudCheckout')).length + (await calls('cloudEntitlement')).length, 0, 'Nothing is read or opened for payment');
  assert.ok(!(await visible('#cloud-pricing')), 'No prices beside "there is nothing to pay"');
  await shot('15g-cloud-personal-hub');

  // 15h: a sign-in that could not set up the vault is told so before the checkout page is opened, and can sign out.
  await page("__scenario.account = 'choose'; __scenario.accountExtra = {}; __scenario.entitlement = {state: 'none'}; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'the Hub step before the sign-in refusal');
  await page("__scenario.checkout = {error: 'computerSession'}; __scenario.calls.length = 0; crescentWelcome.show(15)");
  await until("crescentWelcome.step === 15 && ['ready', 'error'].includes(crescentWelcome.cloud.phase)", 'the offer to pay');
  await page("if (crescentWelcome.cloud.phase === 'ready') document.querySelector('#cloud-primary').click()");
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.error === 'computerSession'", 'the sign-in refusal');
  assert.equal(await text('#cloud-primary'), 'Sign out');
  await shot('15h-cloud-sign-in-again');
  await page("__scenario.calls.length = 0; document.querySelector('#cloud-primary').click()");
  await until("crescentWelcome.step === 1", 'the account step after signing out');
  assert.ok((await calls('accountSetup')).some(call => call[1] === 'signOut'), 'Sign out signs out');
  await page("__scenario.checkout = {opened: true}; __scenario.account = 'choose'; __scenario.accountExtra = {}");

  // 16-18: the Hub Mac's checklist. Local network is asked for only by pressing its button.
  await page("__scenario.localNetwork = 'denied'; __scenario.server.macSettings.login = 'disabled'; __scenario.calls.length = 0; crescentWelcome.openChecklist('host')");
  await until("document.querySelectorAll('#checklist [data-row]').length === 4 && document.querySelector('[data-row=localNetwork] .pill')", 'the host checklist');
  await pause(600);
  assert.deepEqual(await rows(), ['defaultBrowser', 'localNetwork', 'login', 'notifications']);
  assert.equal(await pill('localNetwork'), 'Not asked yet');
  assert.match(await text('[data-row=localNetwork] .check-why'), /Lets your other devices on this Wi-Fi reach this Mac’s Hub\./);
  assert.equal((await calls('localNetworkStatus')).length, 0, 'Nothing is probed on entry');
  await page("window.dispatchEvent(new Event('focus'))");
  await pause(400);
  assert.equal((await calls('localNetworkStatus')).length, 0, 'Nothing is probed on focus before the first press');
  assert.deepEqual(await overflowing(), []);
  await shot('16-checklist-host-not-asked');
  await click('[data-check="checkLocalNetwork"]');
  await until("document.querySelector('[data-row=localNetwork] .pill').textContent === 'Not allowed'", 'the denied answer');
  assert.equal((await calls('localNetworkStatus')).length, 1);
  assert.match(await text('.check-hint'), /Tailscale and Crescent Cloud work without it\./);
  await shot('17-checklist-host-denied');
  await click('#check-continue');
  assert.ok(await visible('#check-warning'), 'Continuing with a needed row off warns');
  assert.match(await text('#check-warning'), /^Without these, your other devices can’t reach this Mac’s Hub on your Wi-Fi \(Tailscale still works\), and sync stops whenever Crescent is closed on this Mac\.$/);
  assert.equal(await text('#check-continue'), 'Continue anyway');
  assert.ok(await page("document.querySelector('#title-16').getBoundingClientRect().top >= 0 && document.querySelector('#check-continue').getBoundingClientRect().bottom <= 550"), 'The heading and Continue anyway stay in view');
  await shot('18-checklist-host-warning');
  // 19-22: one picture per setting, following the hovered row.
  await page("__scenario.localNetwork = 'allowed'; __scenario.server.macSettings.login = 'enabled'");
  await click('[data-check="checkLocalNetwork"]');
  await hover('[data-row="defaultBrowser"]');
  await shot('19-scene-default-browser', {keepPointer: true});
  await hover('[data-row="localNetwork"]');
  assert.equal(await page('crescentWelcome.checklist.scene'), 'localNetwork');
  await shot('20-scene-local-network', {keepPointer: true});
  await hover('[data-row="login"]');
  await shot('21-scene-open-at-login', {keepPointer: true});
  await hover('[data-row="notifications"]');
  assert.equal(await page('crescentWelcome.checklist.scene'), 'notifications');
  await shot('22-scene-notifications', {keepPointer: true});

  // 23: the checklist of a Mac that joins another Mac's Hub.
  await page("crescentWelcome.openChecklist('other')");
  await until("document.querySelectorAll('#checklist [data-row]').length === 4", 'the other-Mac checklist');
  assert.deepEqual(await rows(), ['defaultBrowser', 'localNetwork', 'login', 'notifications']);
  assert.match(await text('[data-row=localNetwork] .check-why'), /Lets Crescent find your Hub on the same Wi-Fi\./);
  await shot('23-checklist-other-mac');
  // Without the local-network answer in this browser, the row is not shown.
  await page("__scenario.server.localNetworkStatusAvailable = false; crescentWelcome.openChecklist('host')");
  await until("document.querySelectorAll('#checklist [data-row]').length === 3", 'the checklist without local network');
  assert.ok(!(await visible('[data-row=localNetwork]')));
  await page("__scenario.server.localNetworkStatusAvailable = true");

  // 24: without multi-device sync still passes the checklist: default browser and notifications only.
  await page("__scenario.account = 'guest'; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 1", 'the account step');
  await page("document.querySelector('[data-action=browse-local]').click()");
  await until("crescentWelcome.step === 16 && crescentWelcome.checklist.kind === 'local'", 'the local checklist');
  assert.deepEqual(await rows(), ['defaultBrowser', 'notifications']);
  await shot('24-checklist-local-path');
  await click('#check-continue');
  await until('crescentWelcome.step === 2', 'import after the local checklist');

  // 25: Mono keeps the badges and pills in greys.
  await page("crescentWelcome.openChecklist('host'); document.documentElement.dataset.mode = 'mono'");
  await until("document.querySelectorAll('#checklist [data-row]').length === 4", 'the mono checklist');
  await shot('25-checklist-host-mono');
  await page("document.documentElement.dataset.mode = 'spectrum'");

  // The Mac settings and Privacy steps no longer carry the settings the checklist owns.
  for (const id of ['notifications-detail', 'default-browser', 'open-at-login', 'open-login-settings'])
    assert.ok(!(await page(`!!document.querySelector('.step:not([data-step="16"]) #${id}')`)), id + ' is not on an earlier step');
  console.log('preview checks passed');
} finally {
  browser?.close();
  chrome.kill();
  server.close();
  await rm(profile, {recursive: true, force: true}).catch(() => {});
}
