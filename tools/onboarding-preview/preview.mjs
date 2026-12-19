// Copyright 2026 Crescent Authors. MIT License.
// Opens the real onboarding page (chromium/crescent/onboarding/welcome.*) from disk in Chrome for Testing, with the browser's
// side answered by native-stub.js, and takes screenshots of the Hub choice, Crescent Cloud checkout, the Cloud step, the Recovery Kit step and Privacy.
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

  // The left half scrolls, so a control is brought into view before it is pressed.
  const press = async selector => { await page(`document.querySelector(${literal(selector)}).scrollIntoView({block: 'center'})`); await pause(150); await click(selector); };
  const setDevices = async n => {
    await page(`(() => { const r = document.getElementById('device-count'); r.value = '${n}'; r.dispatchEvent(new Event('input', {bubbles: true})); })()`);
    await pause(150);
  };
  const cards = () => page("[...document.querySelectorAll('#plan-cards [data-plan-card]')].filter(c => !c.hidden).map(c => c.dataset.planCard)");

  // 01: the two ways, the gate off (as in a build without hosted sync).
  assert.equal(await text('#title-9'), 'How will you use Crescent?');
  assert.equal(await text('#use-local .use-title'), 'Just this Mac');
  assert.equal(await text('#use-local-detail'), 'Everything stays on this computer. You can add devices later in Settings.');
  assert.equal(await text('#use-devices .use-title'), 'On several devices — sync pages and pins');
  assert.ok(!(await visible('#devices-panel')), 'The slider waits for On several devices');
  assert.ok(!(await visible('#cloud-pricing')), 'No plans panel on this page');
  await shot('01-two-ways');
  await page("document.documentElement.dataset.mode = 'mono'");
  await shot('02-two-ways-mono');
  await page("document.documentElement.dataset.mode = 'spectrum'");
  // The smallest window the browser QA checks (930 × 540): page 2 fits with the slider closed, nothing scrolls and the foot is in view.
  await cdp('Emulation.setDeviceMetricsOverride', {width: 930, height: 540, deviceScaleFactor: 1, mobile: false});
  await pause(250);
  assert.deepEqual(await page(`(() => { const panel = document.querySelector('.left'), footer = document.querySelector('.step:not([hidden]) .foot');
    return [panel.scrollHeight <= panel.clientHeight, !footer || footer.getBoundingClientRect().bottom <= innerHeight]; })()`), [true, true], 'Page 2 must fit at 930 × 540');
  await cdp('Emulation.setDeviceMetricsOverride', {width: 950, height: 560, deviceScaleFactor: 1, mobile: false});
  await pause(250);

  // 03: On several devices, with no hosted sync on this accounts server (cloudCheckoutAvailable false): the slider, the three cards in one list, and the Cloud cards disabled with a plain note.
  await page("document.querySelector('.left').scrollTop = 0");
  await click('#use-devices');
  assert.ok(await visible('#devices-panel'));
  // Opening it scrolls the option to the top of the scroll area, never past it (smooth scrolling: wait for it to stop).
  await pause(900);
  const offset = await page(`document.getElementById('use-devices').getBoundingClientRect().top - document.querySelector('.left').getBoundingClientRect().top`);
  assert.ok(offset >= -2, 'The page scrolled past On several devices: ' + offset);
  assert.equal(await text('#device-count-label'), 'How many devices? (computers, tablets and phones)');
  assert.equal(await text('#device-count-text'), '2 devices');
  assert.deepEqual(await cards(), ['free', 'cloud', 'cloud-plus']);
  assert.deepEqual(await page("[...document.querySelectorAll('#plan-cards [data-plan-card] .plan-card-name')].map(e => e.textContent)"), ['Self-host (free)', 'Cloud', 'Cloud Plus']);
  // Tall cards side by side: one row, left to right, the same width and top.
  const boxes = await page(`[...document.querySelectorAll('#plan-cards [data-plan-card]')].map(c => { const r = c.getBoundingClientRect(); return [Math.round(r.left), Math.round(r.width), Math.round(r.top), Math.round(r.bottom)]; })`);
  const list = await page(`(() => { const r = document.getElementById('plan-cards').getBoundingClientRect(); return [Math.round(r.left), Math.round(r.width)]; })()`);
  boxes.forEach(([left, width, top], i) => {
    assert.ok(left >= list[0] - 1 && left + width <= list[0] + list[1] + 1, 'A plan card is outside the list: ' + JSON.stringify(boxes));
    if (i > 0) assert.ok(top === boxes[i - 1][2] && left >= boxes[i - 1][0] + boxes[i - 1][1] - 1, 'The plan cards are not side by side: ' + JSON.stringify(boxes));
  });
  assert.equal(await text('[data-plan-card="free"] [data-plan-go]'), 'Continue free');
  assert.equal(await text('[data-plan-card="cloud"] [data-plan-go]'), 'See plan →');
  assert.ok(await page("document.querySelector('[data-plan-card=cloud] [data-plan-go]').disabled && document.querySelector('[data-plan-card=cloud-plus] [data-plan-go]').disabled"), 'The Cloud buttons are disabled without hosted sync');
  assert.equal(await text('[data-plan-card="cloud"] .plan-card-note'), 'This accounts server doesn’t offer Crescent Cloud.');
  assert.equal(await text('[data-plan-card="cloud-plus"] .plan-card-note'), 'This accounts server doesn’t offer Crescent Cloud.');
  assert.ok(!/coming soon|later update/i.test(await text('body')), 'Nothing says Coming soon');
  assert.ok(!/accounts\.crescentbrowser\.com/.test(await text('body')), 'No website is named');
  await page('__scenario.calls.length = 0');
  await page("document.querySelector('[data-plan-card=cloud] [data-plan-go]').click()");
  assert.equal(await step(), 9, 'Pressing a Cloud card does nothing without hosted sync');
  assert.deepEqual(await page("__scenario.calls.filter(c => ['cloudEntitlement', 'openCloudCheckout'].includes(c[0]))"), [], 'No Cloud message is sent without hosted sync');
  await shot('03-several-gate-off');

  // 03b: an email-and-password sign-in cannot make a Hub: Continue free is answered in its own words, with Sign out and Just this Mac and no Check again.
  assert.equal(await page("document.querySelectorAll('[data-plan-card] .hub-tag').length"), 0, 'No badge beside a card’s title');
  await page("__scenario.account = 'computerSession'; __scenario.calls.length = 0");
  await press('[data-plan-card="free"] [data-plan-go]');
  await until("crescentWelcome.step === 9 && document.getElementById('hub-status').textContent.startsWith('This sign-in')", 'the email sign-in words');
  assert.equal(await text('#hub-status'), 'This sign-in can’t set up sync on this Mac yet. Sign out, then sign in with Apple, Google or Microsoft — or choose Just this Mac.');
  assert.ok(await visible('#use-local') && await visible('#hub-signout'), 'Just this Mac and Sign out are offered');
  assert.ok(!(await visible('#hub-retry')) && !(await visible('#devices-panel')) && !(await visible('#use-devices')), 'No Check again, no slider');
  await shot('03b-email-sign-in');
  await page("__scenario.account = 'choose'");

  // The gate on from here (a build with hosted sync). 04: the plans that fit each number of devices, from the plans' own data.
  await page("__scenario.server.cloudCheckoutAvailable = true; crescentWelcome.show(9)");
  await until('crescentWelcome.step === 9', 'page 2');
  await pause(300);
  assert.ok(await visible('#devices-panel'), 'On several devices stays open');
  assert.equal(await text('[data-plan-card="cloud"] [data-plan-go]'), 'See plan →');
  assert.equal(await text('[data-plan-card="cloud"] .plan-card-line'), 'Up to 2 devices · 1 GB');
  assert.equal(await text('[data-plan-card="cloud-plus"] .plan-card-line'), 'Up to 6 devices · 25 GB');
  assert.equal(await text('[data-plan-card="cloud-plus"] .plan-card-was'), '$6.99');
  assert.equal(await text('[data-plan-card="cloud-plus"] .plan-card-now'), '$4.89');
  assert.equal(await text('[data-plan-card="cloud-plus"] .plan-card-offer'), 'Launch offer · 30% off');
  await setDevices(3);
  assert.deepEqual(await cards(), ['free', 'cloud-plus']);
  await shot('04-three-devices');
  const sliderTop = () => page("document.getElementById('device-count').offsetTop");
  const before = await sliderTop();
  await setDevices(7);
  assert.equal(await sliderTop(), before, 'The slider moved under the pointer');
  assert.deepEqual(await cards(), ['free']);
  assert.equal(await text('#plan-limit'), 'Crescent Cloud plans cover up to 6 devices.');
  assert.equal(await text('#device-count-text'), '7 or more devices');
  assert.equal(await text('#tour-title'), '7 or more devices, in step');
  assert.equal(await page("document.querySelectorAll('#tour-devices .tour-more').length"), 1, 'The picture has a + place');
  await shot('05-seven-or-more-devices-only-free');
  await setDevices(5);
  // Hovering Cloud Plus draws a cloud in the middle of the picture; Self-host (free) draws this Mac.
  await page("document.querySelector('[data-plan-card=cloud-plus]').scrollIntoView({block: 'center'})");
  await hover('[data-plan-card="cloud-plus"] .plan-card-name');
  assert.match(await text('#tour-copy'), /Crescent Cloud keeps your encrypted library/);
  assert.deepEqual(await overflowing(), []);
  await shot('06-cloud-plus-hover', {keepPointer: true});
  await hover('[data-plan-card="free"] .plan-card-name');
  assert.match(await text('#tour-copy'), /This Mac keeps your devices in sync/);

  // 07: gate on, signed out: one press goes to sign-in, and comes back to checkout by itself.
  await page("__scenario.account = 'guest'; __scenario.calls.length = 0");
  await press('[data-plan-card="cloud-plus"] [data-plan-go]');
  await until("crescentWelcome.step === 1 && crescentWelcome.cloud.resume === true", 'the account step');
  assert.ok(!(await visible('#setup-continue')) && !(await visible('#source-notice')), 'Page 1 only signs in');
  await shot('07-cloud-sign-in');
  await page("__scenario.account = 'choose'; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.phase === 'waiting'", 'checkout opened by itself after signing in');
  assert.deepEqual(await page("__scenario.calls.find(c => c[0] === 'openCloudCheckout').slice(1)"), [{plan: 'cloud-plus', interval: 'month'}]);
  assert.equal((await calls('openCloudCheckout')).length, 1);
  // 08: waiting; three buttons sit in a tidy grid. Escape does not leave a payment.
  assert.deepEqual(await overflowing(), []);
  await shot('08-cloud-waiting');
  await page("document.dispatchEvent(new KeyboardEvent('keydown', {key: 'Escape'}))");
  assert.equal(await step(), 15, 'Escape does not leave a waiting payment');
  await until("__scenario.calls.filter(c => c[0] === 'cloudEntitlement').length >= 2", 'a poll of the entitlement', 9000);

  // 09: "I prefer free self-hosting" goes back to page 2 with On several devices open and Continue free in focus.
  assert.equal(await text('#cloud-self-host'), 'I prefer free self-hosting');
  await click('#cloud-self-host');
  await until("crescentWelcome.step === 9 && crescentWelcome.several.open && document.activeElement.id === 'plan-go-free'", 'Continue free in focus');
  assert.ok(!(await visible('#cloud-pricing')), 'The plans panel is gone');
  await shot('09-self-hosting-chosen');
  // A payment that went through all the same is not lost: page 2 says so.
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9}; crescentWelcome.show(9)");
  await until("document.querySelector('[data-plan-card=cloud-plus] .plan-card-note').textContent === 'Cloud Plus is active on your account'", 'the paid plan on page 2');
  assert.equal(await text('[data-plan-card="cloud-plus"] [data-plan-go]'), 'Continue with Cloud →');
  await page("__scenario.entitlement = {state: 'none'}");
  // Checkout opened before is offered again rather than opened by itself.
  await press('[data-plan-card="cloud-plus"] [data-plan-go]');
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

  // 11: payment goes through: straight to the Cloud step, with no page in between.
  await page(`globalThis.__titles = []; new MutationObserver(() => __titles.push(document.getElementById('title-15').textContent))
    .observe(document.getElementById('title-15'), {childList: true, characterData: true, subtree: true})`);
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9}");
  await until("crescentWelcome.step === 16", 'the Cloud step after paying', 9000);
  assert.deepEqual(await page('__titles'), [], 'No payment page shows in between');
  await hover('#title-16');  // the pointer was left where the pay button stood

  // 11a-11c: the library is made while the step shows, and its Recovery Kit is the Needed row until it is saved. There is no default-browser, Local Network or notifications row.
  await until("document.querySelector('[data-row=cloudKit] .pill')?.textContent === 'Not saved'", 'the Recovery Kit row');
  assert.deepEqual(await rows(), ['cloudKit', 'login']);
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

  // 12: the Cloud step once the library is made: the Included row and Open at login. Open at login is a switch: it slides at once, goes both ways and keeps the keyboard.
  assert.deepEqual(await rows(), ['cloudHub', 'login']);
  assert.equal(await page('document.querySelectorAll("#checklist [data-row=defaultBrowser], #checklist [data-row=notifications], #checklist [data-row=localNetwork], .check-hero").length'), 0, 'No default-browser, notifications or Local Network row');
  assert.ok(await page('document.getElementById("showcase").getBoundingClientRect().width > 100'), 'The showcase is on the right');
  assert.deepEqual(await overflowing(), []);
  await shot('12-checklist-cloud');
  const isOn = action => page(`document.querySelector('[data-check=${action}]').getAttribute('aria-checked')`);
  assert.equal(await isOn('toggleLogin'), 'false', 'toggleLogin starts off');
  for (const on of [true, false, true]) {
    await page(`__scenario.calls.length = 0; document.querySelector('[data-check=toggleLogin]').focus(); document.activeElement.click()`);
    assert.equal(await isOn('toggleLogin'), String(on), 'toggleLogin moves at once');
    await pause(350);
    assert.equal(await isOn('toggleLogin'), String(on), 'toggleLogin stays');
    assert.deepEqual((await calls('setOpenAtLogin')).map(c => c[1]), [on]);
    assert.equal(await page('document.activeElement.dataset.check'), 'toggleLogin', 'the switch keeps the keyboard');
  }
  assert.equal(await page("document.querySelectorAll('[data-row=login] .pill').length"), 0);
  await shot('12b-checklist-switch-on');
  // The pictures: the Cloud row's.
  await hover('[data-row="cloudHub"]');
  assert.equal(await page('crescentWelcome.checklist.scene'), 'cloudHub');
  assert.equal(await pill('cloudHub'), 'Included');
  await shot('15-scene-cloud-hub', {keepPointer: true});

  // 15b-15d: what stops Crescent Cloud is said in its row, with Try again.
  await page("__scenario.cloudSetup.cloud = 'cloudError'; __scenario.accountExtra = {hostedProblem: 'Your Crescent Cloud plan is not active.'}");
  await page("__scenario.entitlement = {state: 'active', plan: 'cloud', devices: 2, storageBytes: 1e9}; __scenario.account = 'choose'; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'page 2');
  await setDevices(2);
  await press('[data-plan-card="cloud"] [data-plan-go]');
  await until("crescentWelcome.step === 16 && document.querySelector('[data-row=cloudKit] .pill')?.textContent === 'Not set up'", 'the refusal in the row');
  assert.match(await text('[data-row=cloudKit] .check-why'), /Your Crescent Cloud plan is not active\./);
  assert.equal(await text('[data-row=cloudKit] [data-check]'), 'Try again');
  assert.ok(!(await page("document.getElementById('check-back').hidden")), 'Back is offered while nothing exists');
  await shot('15b-checklist-cloud-error');
  await click('#check-back');
  await until("crescentWelcome.step === 9 && !document.getElementById('plan-go-free').disabled", 'page 2 again after going back');
  await page("__scenario.cloudSetup.cloud = 'cloudKit'; __scenario.accountExtra = {}");

  // 15e: a second Mac: the account's library is on Crescent Cloud, and this Mac waits with its code.
  await page("__scenario.account = 'cloudWaiting'; __scenario.accountExtra = {hosted: true, hostedRequestCode: '1A2B-3C4D-5E6F'}; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 11 && document.getElementById('title-11').textContent === 'Approve this Mac.'", 'the waiting Mac');
  assert.match(await text('#client-message'), /Settings › Account and approve this Mac\. Check that it shows the code 1A2B-3C4D-5E6F\./);
  assert.ok(!(await visible('#client-network')), 'No Personal Hub notice on Crescent Cloud');
  assert.ok(!(await visible('#route-panel-client')), 'No VPN route on Crescent Cloud');
  assert.deepEqual(await overflowing(), []);
  assert.equal(await text('#tour-title'), 'Crescent Cloud', 'The picture is the cloud one');
  assert.ok(!/Paid/.test(await text('#tour-copy')), 'A Mac that waits to join is not told a price');
  await shot('15e-cloud-waiting-for-approval');
  await page("__scenario.account = 'connected'; __scenario.accountExtra = {hosted: true, joined: true}");
  await until("document.getElementById('title-11').textContent === 'Your library is here.'", 'approved and connected', 9000);
  await shot('15f-cloud-joined');

  // 15g: an account with a Personal Hub is told, before anything is paid, that moving comes later.
  await page("__scenario.account = 'choose'; __scenario.accountExtra = {}; __scenario.entitlement = {state: 'none'}; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'page 2 again');
  await page("__scenario.account = 'hubOffline'; __scenario.accountExtra = {personalHub: true}; __scenario.calls.length = 0; crescentWelcome.show(15)");
  await until("crescentWelcome.step === 15 && crescentWelcome.cloud.error === 'personalHub'", 'the Personal Hub answer');
  assert.equal(await text('#cloud-primary'), 'Keep my Personal Hub');
  assert.equal((await calls('openCloudCheckout')).length + (await calls('cloudEntitlement')).length, 0, 'Nothing is read or opened for payment');
  assert.ok(!(await visible('#cloud-pricing')), 'No prices beside "there is nothing to pay"');
  await shot('15g-cloud-personal-hub');

  // 15h: a sign-in that could not set up the vault is told so before the checkout page is opened, and can sign out.
  await page("__scenario.account = 'choose'; __scenario.accountExtra = {}; __scenario.entitlement = {state: 'none'}; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9", 'page 2 before the sign-in refusal');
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

  // 16-20: the Recovery Kit step of a Mac that made the Hub: one Download Recovery Kit button, where the file went, Continue, and the way out.
  await page("__scenario.cloudSetup.cloud = 'cloudKit'; __scenario.account = 'choose'; __scenario.accountExtra = {}; __scenario.server.cloudCheckoutAvailable = true; __scenario.calls.length = 0; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9 && !document.getElementById('plan-go-free').disabled", 'page 2 before the claim');
  await page("__scenario.hostKit = true");
  await press('[data-plan-card="free"] [data-plan-go]');
  await until("crescentWelcome.step === 10", 'the Recovery Kit step');
  assert.equal(await text('#title-10'), 'Choose how your other devices sync securely.');
  assert.deepEqual(await page("[...document.querySelectorAll('.step[data-step=\"10\"] .foot button')].filter(b => !b.hidden).map(b => b.textContent.trim())"), ['← Back', 'I changed my mind — just use this Mac (no sync)', 'Download Recovery Kit', 'Continue']);
  assert.equal(await page("!!document.getElementById('kit-copy')"), false, 'No copy button');
  assert.ok(await visible('[data-route=lan]') && (await text('#route-switch-host')) === 'Reach this Hub away from home', 'The Wi-Fi row and the away-from-home switch stay');
  assert.ok(!(await visible('#kit-saved')), 'Nothing is saved yet');
  await shot('16-kit-step');
  assert.deepEqual(await overflowing(), []);
  // Continue with a download that cannot be written says why, stays, and never confirms the kit (and the way out stays).
  await page("__scenario.kit.fail = true; __scenario.calls.length = 0");
  await click('#kit-continue');
  await until("/couldn’t save the Recovery Kit to your download folder/.test(document.getElementById('kit-status').textContent)", 'the failed download');
  assert.equal(await step(), 10, 'Continue went on although the kit could not be written');
  assert.deepEqual((await calls('accountSetup')).map(c => c[1]).filter(a => a !== 'lookup'), ['downloadKit'], 'A kit that was not written was confirmed');
  assert.ok(!(await visible('#kit-saved')), 'A kit that was not written is shown as saved');
  assert.ok(await visible('#kit-undo') && !(await page("document.getElementById('kit-continue').disabled")), 'A failed download keeps Continue and the way out');
  await shot('17-kit-download-failed');
  // Download Recovery Kit writes the file and says where it went, with Show in Finder.
  await page("__scenario.kit.fail = false; __scenario.calls.length = 0");
  await click('#kit-save');
  await until("!document.getElementById('kit-saved').hidden", 'where the file went');
  assert.equal(await text('#kit-saved-text'), 'Saved to Downloads › Crescent Recovery Kit.txt');
  assert.equal(await text('#kit-show'), 'Show in Finder');
  assert.deepEqual((await calls('accountSetup')).map(c => c[1]).filter(a => a !== 'lookup'), ['downloadKit'], 'Downloading only downloads (no confirm, no release)');
  assert.ok(await visible('#kit-undo') && (await text('#kit-undo')) === 'I changed my mind — just use this Mac (no sync)', 'The way out stays after downloading');
  assert.ok(await page("document.getElementById('kit-continue').dataset.saved === 'false'"), 'Downloading did not confirm the kit');
  assert.deepEqual(await overflowing(), []);
  await shot('18-kit-downloaded');
  await click('#kit-show');
  assert.equal((await calls('accountSetup')).filter(c => c[1] === 'showKit').length, 1, 'Show in Finder is sent');
  // Back goes to page 2 (never to a "This Mac hosts your Hub" page): the two ways, with Just this Mac giving the setup back.
  await click('#kit-back');
  await until("crescentWelcome.step === 9", 'page 2 after Back');
  assert.equal(await text('#title-9'), 'How will you use Crescent?');
  assert.ok(await visible('#use-choices') && !(await visible('#hub-resume')) && !(await page("document.getElementById('use-local').disabled")), 'The two ways are there, Just this Mac enabled');
  assert.ok(!/Continue to Recovery Kit|This Mac hosts your Hub/.test(await text('.step[data-step="9"]')), 'No host page');
  await shot('19-two-ways-hub-held');
  // Self-host (free) goes back to the kit with no new claim.
  await page("__scenario.calls.length = 0");
  await press('[data-plan-card="free"] [data-plan-go]');
  await until("crescentWelcome.step === 10", 'the kit again');
  assert.equal((await calls('accountSetup')).filter(c => c[1] === 'claim').length, 0, 'A second claim was sent');
  // "I changed my mind — just use this Mac (no sync)": release, then local, then Import — one click.
  await page("__scenario.calls.length = 0");
  await click('#kit-undo');
  await until("crescentWelcome.step === 2", 'Import after “I changed my mind”');
  assert.deepEqual((await calls('accountSetup')).map(c => c[1]).filter(a => a !== 'lookup'), ['release', 'local']);
  // Continue: downloads, confirms, then Import — one click.
  await page("__scenario.account = 'choose'; __scenario.hostKit = false; __scenario.calls.length = 0; crescentWelcome.show(9)");
  await until("crescentWelcome.step === 9 && !document.getElementById('plan-go-free').disabled", 'page 2 again');
  await page("__scenario.hostKit = true");
  await press('[data-plan-card="free"] [data-plan-go]');
  await until("crescentWelcome.step === 10", 'the kit step again');
  await page("__scenario.calls.length = 0");
  await click('#kit-continue');
  await until("crescentWelcome.step === 2", 'Import after Continue');
  assert.deepEqual((await calls('accountSetup')).map(c => c[1]).filter(a => a !== 'lookup'), ['downloadKit', 'confirmKit']);

  // 24: Just this Mac goes straight to Import in one press (no checklist page between).
  await page("__scenario.hostKit = false; __scenario.account = 'choose'; __scenario.calls.length = 0; crescentWelcome.show(1)");
  await until("crescentWelcome.step === 9", 'page 2');
  await click('#use-local');
  await until('crescentWelcome.step === 2', 'import straight after Just this Mac');
  assert.ok(!(await page("[...document.querySelectorAll('.step')].some(s => !s.hidden && s.dataset.step === '16')")), 'no checklist page');
  // Import: the browsers found on this Mac can be chosen; the others are greyed out as "Not on this Mac" and cannot be focused.
  await page("__scenario.server.importAvailable = true; __scenario.sources = [{id: 'arc', name: 'Arc', found: true, letter: 'A', color: '#f4c'}, {id: 'firefox', name: 'Firefox', found: false, letter: 'F', color: '#e66'}]; crescentWelcome.show(2)");
  await until("document.querySelectorAll('#sources [data-source]').length === 2", 'the browsers');
  assert.equal(await page("[...document.querySelectorAll('#sources [data-source]')].map(b => b.dataset.source + ':' + b.disabled).join()"), 'arc:false,firefox:true');
  assert.equal(await text('#sources [data-source=firefox] .badge-missing'), 'Not on this Mac');
  await shot('24b-import-found-and-missing');

  // 24c: Privacy's first switch is "Make Crescent your default browser", on. Finish asks macOS once (before the window is asked to close), and plays "You're all set.".
  await page("__scenario.calls.length = 0; __scenario.defaultBrowser = {state: 'not-default', daysLeft: 0, detail: '', offer: true, waiting: false}; crescentWelcome.show(7)");
  await until("crescentWelcome.step === 7 && !document.getElementById('default-rule').hidden", 'Privacy with the default-browser switch');
  assert.equal(await page("document.querySelector('.step[data-step=\"7\"] .rules').firstElementChild.id"), 'default-rule', 'The default browser is the first switch');
  assert.equal(await page("document.getElementById('default-label').firstChild.textContent"), 'Make Crescent your default browser');
  assert.equal(await page("document.getElementById('default-browser').getAttribute('aria-checked')"), 'true', 'The switch starts on');
  assert.equal((await calls('setDefaultBrowser')).length, 0, 'Nothing is asked while the person reads');
  await shot('24c-privacy-default-browser');
  await page("document.querySelector('.step[data-step=\"7\"] [data-primary]').click()");
  await pause(300);
  assert.ok(await visible('#all-set') && (await text('#all-set-title')) === 'You’re all set.', 'the all-set moment shows');
  assert.equal((await calls('finish')).length, 0, 'the window is not closed before the moment has had its time');
  assert.equal((await calls('setDefaultBrowser')).length, 1, 'Finish asks macOS once');
  await shot('24d-all-set', {keepPointer: true});
  await until("__scenario.calls.filter(c => c[0] === 'finish').length === 1", 'finish after the moment', 3000);
  assert.ok(await page("__scenario.calls.findIndex(c => c[0] === 'setDefaultBrowser') < __scenario.calls.findIndex(c => c[0] === 'finish')"), 'macOS is asked before the window is closed');
  // With the switch off, or Crescent the default already, Finish asks nothing (a fresh page each time).
  for (const [label, info, turnOff] of [['off', {state: 'not-default', daysLeft: 0, detail: '', offer: true, waiting: false}, true], ['already the default', {state: 'default', daysLeft: 0, detail: '', offer: false, waiting: false}, false]]) {
    await cdp('Page.navigate', {url: `${origin}/welcome.html`});
    await until('document.body.dataset.ready === "true" && crescentWelcome.step === 9', 'a fresh page (' + label + ')');
    await page(`__scenario.defaultBrowser = ${JSON.stringify(info)}; __scenario.calls.length = 0; crescentWelcome.show(7)`);
    await until("crescentWelcome.step === 7 && !document.getElementById('default-rule').hidden", 'Privacy (' + label + ')');
    if (turnOff) {
      await click('#default-browser');
      assert.equal(await page("document.getElementById('default-browser').getAttribute('aria-checked')"), 'false');
      await shot('24e-privacy-default-browser-off');
    } else {
      assert.ok(await page("document.getElementById('default-browser').disabled"), 'The switch is off-limits when Crescent is the default');
      assert.equal(await text('#default-sub'), 'Crescent is already your default browser.');
      await shot('24f-privacy-already-default');
    }
    await page("document.querySelector('.step[data-step=\"7\"] [data-primary]').click()");
    await until("__scenario.calls.filter(c => c[0] === 'finish').length === 1", 'finish (' + label + ')', 4000);
    assert.equal((await calls('setDefaultBrowser')).length, 0, 'Finish asked macOS with the switch ' + label);
  }

  // 25: Mono keeps the badges and pills in greys (the Cloud step).
  await cdp('Page.navigate', {url: `${origin}/welcome.html`});
  await until('document.body.dataset.ready === "true" && crescentWelcome.step === 9', 'a fresh page');
  await page("crescentWelcome.openChecklist(); document.documentElement.dataset.mode = 'mono'");
  await until("document.querySelectorAll('#checklist [data-row]').length === 2", 'the mono Cloud step');
  await shot('25-checklist-cloud-mono');
  await page("document.documentElement.dataset.mode = 'spectrum'");

  // The Mac settings and Privacy steps carry no setting the Cloud step owns, and no Local Network or notifications control is anywhere.
  for (const id of ['notifications-detail', 'open-at-login', 'open-login-settings', 'notifications'])
    assert.ok(!(await page(`!!document.querySelector('.step:not([data-step="16"]) #${id}')`)), id + ' is not on an earlier step');
  console.log('preview checks passed');
} finally {
  browser?.close();
  chrome.kill();
  server.close();
  await rm(profile, {recursive: true, force: true}).catch(() => {});
}
