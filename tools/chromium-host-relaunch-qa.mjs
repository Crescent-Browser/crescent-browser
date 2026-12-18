// Copyright 2026 Crescent Authors. MIT License.
// macOS only. The real browser and a fixture accounts service on loopback (no real account, no real Hub of anyone's).
// A Mac that hosts a Personal Hub is quit during onboarding and opened again on the same Profile:
//   - the Hub is FINISHED (the Recovery Kit was saved here, the service says setup is done): the Hub starts by itself, Welcome never shows the
//     Hub choices or the Recovery Kit again and resumes at Import, and nothing but a lookup is sent (no claim, no "start" from a click);
//   - the Hub is NOT finished (the kit was never confirmed): Welcome shows the Hub choices with "Start my Personal Hub" and "I changed my mind — just use this Mac (no sync)", and the Hub is
//     NOT started by itself.
//   - F4/F6: the account's reservation is removed while Welcome is on Import (a notice, nothing moved); this Mac uses its earlier Hub again (the same Hub files, said once),
//     or, with another Mac hosting now, retires it (parked whole, never deleted) before connecting;
//   - one pairing per account (crescent/replica_slots.h): each account's pairing is its own slot (a record in Local State and a client folder), only the signed-in account's is open,
//     another account's is kept untouched, only its owner's answer deletes it, a pairing saved before slots moves into its owner's slot (or is adopted by the account whose Hub it is),
//     two accounts can each be paired on one Mac and switching accounts (in one run, with Sign out) closes one and opens the other; a Mac is a Hub OR a joining Mac, never both:
//     another account's pairing or Hub on this Mac refuses hosting or joining with its own reason, and the refusal's way out is signing out, never "Check again".
//   - F9: a Hub Mac whose Hub is not running says so in its route rows (hubRunning false, a "silent" pill).
//   - F7: the retire choice shows the other Mac's Hub picture on the right (nothing to press, no rotation); F8: a Hub Mac that reopens Welcome with its finished Hub gets host
//     wording and the host picture, not the joining Mac's page; F3: the native `joined` fact (first full pull done) is kept in Local State per relationship and read back.
// The Hub choices are page 2, "How will you use Crescent?" (2026-12-18): this Mac becomes the Hub through "On several devices" and the Free plan's "Continue free" (claimFree below); there is no
// "Use another Mac as my Hub" and no "Use without multi-device sync". An account with no Hub that this Mac cannot host for (another account's pairing here) is answered on page 2, where
// "Just this Mac" is the way on; every other refusal stays on page 1 with Check again / Sign out only.
// Usage: node tools/chromium-host-relaunch-qa.mjs <browser binary> [--out <screenshot folder>]
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, readdir, rm, stat, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {networkInterfaces, tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {CONFLICT_WORDS} from './welcome-hub-checks.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const outIndex = process.argv.indexOf('--out');
const welcome = 'chrome://crescent-welcome/';
// Two synthetic accounts, each with its own Hub row on the fixture service (the account switch cases use the second).
const accounts = {
  a: {email: 'host-relaunch@example.invalid', token: 'sessionTokenHostRelaunch123456', id: 'acct-host-relaunch-a', name: 'Host Relaunch'},
  b: {email: 'switch-b@example.invalid', token: 'sessionTokenSwitchBsecond123456', id: 'acct-switch-b', name: 'Switch B'},
};
const password = 'synthetic-host-relaunch-password';
const email = accounts.a.email;
// The slot key the browser derives from an account id (replica_slots.h), written independently here: letters, digits, "-" and "_" as they are, every other byte as ~XX.
const slotKey = id => [...Buffer.from(id)].map(b => /[A-Za-z0-9_-]/.test(String.fromCharCode(b)) ? String.fromCharCode(b) : '~' + b.toString(16).toUpperCase().padStart(2, '0')).join('');
const accountOf = {byEmail: Object.fromEntries(Object.values(accounts).map(a => [a.email, a])), byToken: Object.fromEntries(Object.values(accounts).map(a => ['Bearer ' + a.token, a]))};

// The fixture account service: the accounts' Hub rows, and a log of what this browser asked of it.
let origin, failure;
const newRow = () => ({role: 'none', initialized: false, ready: false, relationship: randomUUID(), hosting: 'personal'});
const hubs = {a: newRow(), b: newRow()};
const hub = hubs.a;
let actions = [];
const actionsOf = {a: [], b: []};
const linkPosts = {a: 0, b: 0};  // a joining Mac asking the service for a link to its Hub: one per account whose pairing was opened
const row = h => h.role === 'none' ? {role: 'none', initialized: false, ready: false}
  : {role: h.role, initialized: h.initialized, ready: h.ready, relationship: h.relationship, hosting: h.hosting,
     canRelease: h.role === 'host' && !h.ready && !h.initialized};
const server = createServer(async (req, res) => {
  const json = (body, status = 200) => {
    res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'});
    res.end(JSON.stringify(body));
  };
  try {
    const path = new URL(req.url, origin).pathname;
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {};
    const who = accountOf.byToken[req.headers.authorization];
    if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
    if (path === '/api/auth/sign-in/email') {
      const account = accountOf.byEmail[body.email];
      assert.ok(account, 'Unknown synthetic account ' + body.email);
      return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
    }
    if (path === '/api/auth/get-session') {
      assert.ok(who, 'get-session with an unknown token');
      return json({session: {id: 'qa'}, user: {id: who.id, name: who.name, email: who.email, emailVerified: true}});
    }
    if (path === '/api/hub-setup') {
      assert.ok(who, 'hub-setup with an unknown token');
      const mine = hubs[who === accounts.a ? 'a' : 'b'];
      actions.push(body.action);
      actionsOf[who === accounts.a ? 'a' : 'b'].push(body.action);
      if (body.action === 'claim' && mine.role === 'none') mine.role = 'host';
      else if (body.action === 'ready' && mine.role === 'host') mine.ready = true;
      else if (body.action === 'initialized' && mine.role === 'host') mine.initialized = mine.ready = true;
      else if (!['lookup', 'claim', 'ready', 'initialized'].includes(body.action)) return json({}, 400);
      return json(row(mine));
    }
    // A joining Mac asks for a link to the Hub it was told about; nothing is on the other end, so it waits.
    if (path === '/api/auth/sign-out') return json({success: true});
    if (path === '/api/link' && req.method === 'POST') {
      linkPosts[who === accounts.b ? 'b' : 'a']++;
      return json({id: 'link-0123456789abcdef'}, 201);
    }
    if (path === '/api/link' && req.method === 'GET') return json({requests: []});
    return json({}, 404);
  } catch (error) {
    failure = error;
    json({}, 500);
  }
});
await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
origin = 'http://127.0.0.1:' + server.address().port;

const dir = await mkdtemp(join(tmpdir(), 'crescent-host-relaunch-'));
let child, cdp, sessionId;
async function until(read, description, tries = 300) {
  for (let i = 0; i < tries; i++) {
    if (failure) throw failure;
    if (child?.exitCode != null || child?.signalCode) throw Error('QA browser exited while waiting for ' + description);
    const value = await Promise.resolve().then(read).catch(error => {
      if (!/Inspected target navigated or closed|Cannot find (default execution context|context with specified id)|Execution context was destroyed/.test(error.message)) throw error;
    });
    if (value) return value;
    await pause(100);
  }
  throw Error('Timed out waiting for ' + description);
}
async function launch(profile) {
  const active = join(profile, 'DevToolsActivePort');
  await rm(active, {force: true});
  await mkdir(join(profile, '..', 'sources'), {recursive: true});
  // The Recovery Kit step downloads the kit into the Profile's download folder, with no panel: a folder of this run's own, set before the Profile exists (a Profile that is opened again keeps its own).
  await mkdir(join(profile, '..', 'downloads'), {recursive: true});
  await mkdir(join(profile, 'Default'), {recursive: true});
  await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: join(profile, '..', 'downloads'), prompt_for_download: false}}), {flag: 'wx'}).catch(() => {});
  child = spawn(binary, ['--user-data-dir=' + profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
    '--headless=new', '--force-first-run', '--no-default-browser-check', '--use-mock-keychain',
    '--disable-features=SystemNotifications,MacAppCodeSignClone', '--disable-background-networking', ONLY_LOCAL_HOSTS,
    '--crescent-import-source-root=' + join(profile, '..', 'sources'), '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa=' + join(dir, 'phone-sync-trace.jsonl')], {stdio: 'ignore'});
  const [port, path] = (await until(() => readFile(active, 'utf8').catch(() => ''), 'the debugging port', 600)).trim().split('\n');
  cdp = await connectCDP('ws://127.0.0.1:' + port + path);
  const page = await until(async () => (await cdp.send('Target.getTargets')).targetInfos.find(t => t.url === welcome), 'the Welcome window', 600);
  ({sessionId} = await cdp.send('Target.attachToTarget', {targetId: page.targetId, flatten: true}));
}
const page = async expression => {
  const r = await cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true}, sessionId);
  if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description ?? 'page error');
  return r.result.value;
};
const step = () => page('window.crescentWelcome?.step');
const click = id => page(`document.getElementById(${JSON.stringify(id)}).click()`);
// Continue on the Recovery Kit step downloads the kit (no panel), confirms it and goes on to Import in one click: there is no checklist page between them.
async function continueFromKit() {
  await click('kit-continue');
  await until(async () => (await step()) === 2, 'Import after the Recovery Kit');
}
async function shot(name) {
  if (outIndex === -1) return;
  const out = resolve(process.argv[outIndex + 1]);
  await mkdir(out, {recursive: true});
  const {data} = await cdp.send('Page.captureScreenshot', {format: 'png'}, sessionId);
  await writeFile(join(out, name + '.png'), Buffer.from(data, 'base64'));
}
async function quit() {
  if (!child) return;
  cdp.send('Browser.close').catch(() => {});
  for (let i = 0; i < 100 && child.exitCode === null && !child.signalCode; i++) await pause(100);
  cdp.close();
  if (child.exitCode === null && !child.signalCode) {
    const exited = new Promise(done => child.once('exit', done));
    child.kill('SIGTERM');
    await exited;
  }
  child = null;
}
// Watches Welcome's step every 25 ms until `done` is true; returns every distinct step it showed, in order.
async function watchSteps(done, description) {
  const seen = [];
  for (let i = 0; i < 1200; i++) {
    if (failure) throw failure;
    const now = await step().catch(() => undefined);
    if (now !== undefined && seen.at(-1) !== now) seen.push(now);
    if (await Promise.resolve(done(seen)).catch(() => false)) return seen;
    await pause(25);
  }
  throw Error('Timed out waiting for ' + description + '; steps seen: ' + JSON.stringify(seen));
}
async function signIn(account = accounts.a) {
  await until(async () => (await step()) === 1 && await page("!document.getElementById('setup-signin').closest('[hidden]')"), 'the email form');
  await page(`(() => {
    document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)};
    document.getElementById('setup-password').value = ${JSON.stringify(password)};
    document.getElementById('setup-email').requestSubmit();
  })()`);
}
// "Continue free" on page 2 (under "On several devices") claims this Mac as the account's Hub.
const claimReady = () => until(() => page("!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled"), 'the Continue free button');
async function claimFree() {
  await claimReady();
  await page("document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  await click('plan-go-free');
}
async function signInAndClaim() {
  await signIn();
  await until(async () => (await step()) === 9, 'the Hub choices after signing in');
  await claimFree();
  await until(async () => (await step()) === 10, 'the Recovery Kit');
  await until(() => page("!document.getElementById('kit-save').disabled"), 'the kit to be ready');
}

// The optional VPN route against the REAL Hub that runs here (Recovery Kit step): the page's own calls, through the real native side
// (crescent/hub_routes.cc), with nothing faked but the absence of a VPN on this Mac.
const rawRoute = (action, provider = '', typed = '') => page(`new Promise(resolve => {
  const id = 'qa-raw-' + Math.random();
  const original = cr.webUIResponse;
  cr.webUIResponse = (rid, ok, value) => { if (rid === id) { cr.webUIResponse = original; resolve(value); } else original(rid, ok, value); };
  chrome.send('hubRoutes', [id, ${JSON.stringify(action)}, ${JSON.stringify(provider)}, ${JSON.stringify(typed)}]);
})`);
// The page's own account check, through the real native side: what native answers (state, joined, role ...).
const rawSetup = (action = 'lookup') => page(`new Promise(resolve => {
  const id = 'qa-setup-' + Math.random();
  const original = cr.webUIResponse;
  cr.webUIResponse = (rid, ok, value) => { if (rid === id) { cr.webUIResponse = original; resolve(value); } else original(rid, ok, value); };
  chrome.send('accountSetup', [id, ${JSON.stringify(action)}]);
})`);
// The right-hand picture of Welcome's Hub steps: [on screen, nothing in it to press, title, label of the Hub, label of this Mac].
const hubPicture = () => page(`(() => {
  const tour = document.getElementById('sync-tour');
  return [!tour.hidden, !tour.querySelector('button, [data-slide]'), document.getElementById('tour-title').textContent,
    document.getElementById('tour-label-desktop').textContent, document.getElementById('tour-label-notebook').textContent].join('|');
})()`);
const cgnat = address => { const [a, b] = address.split('.').map(Number); return a === 100 && b >= 64 && b <= 127; };
const tunnelAddress = pattern => Object.entries(networkInterfaces()).filter(([name]) => pattern.test(name))
  .flatMap(([, list]) => list).find(a => a.family === 'IPv4' && cgnat(a.address))?.address;
async function realRouteChecks() {
  await until(() => page("!document.getElementById('route-panel-host').hidden && !!document.querySelector('#route-panel-host .route-row[data-route=lan]')"), 'the route rows on the Recovery Kit step');
  const described = await rawRoute('describe');
  assert.equal(described.role, 'host');
  assert.equal(described.hubRunning, true, 'The running Hub was described as stopped');
  assert.equal(described.lan.pill, 'ready');
  assert.ok(['wifi', 'wired'].includes(described.lan.kind), 'This Mac has no home network to test with: ' + JSON.stringify(described.lan));
  assert.match(described.lan.address, /^\d+\.\d+\.\d+\.\d+$/);
  assert.ok(Object.values(networkInterfaces()).flat().some(a => a.address === described.lan.address), 'The home network address is not one of this Mac’s own');
  // The network name is shown exactly when Location Services already allows it; this QA build never asks for it.
  assert.equal(described.lan.label, described.lan.ssid ? 'Same Wi-Fi · ' + described.lan.ssid : described.lan.kind === 'wifi' ? 'Same Wi-Fi' : 'Same network');
  assert.equal(described.vpn.saved, false);
  assert.equal(await page("document.querySelector('#route-panel-host .route-row[data-route=lan] .route-name').textContent"), described.lan.label);
  assert.match(await page("document.querySelector('#route-panel-host .route-row[data-route=lan] small').textContent"), new RegExp('^' + described.lan.address.replaceAll('.', '\\.') + ' · this Mac hosts your Hub$'));
  assert.equal(await page("document.getElementById('route-stage').hidden"), true);
  // A typed address that is not this Mac's own, or not private, is refused; nothing is recorded.
  for (const typed of ['8.8.8.8', '10.254.254.254', 'not an address', '']) {
    const refused = await rawRoute('check', 'wireguard', typed);
    assert.equal(refused.vpn.detail, 'badAddress', 'Accepted ' + JSON.stringify(typed));
    assert.equal(refused.vpn.pill, 'unreachable');
    assert.equal(refused.vpn.saved, false);
  }
  // A provider found from this Mac's interfaces: found when its tunnel is here, "not on it yet" when not (the rules are written independently here).
  const tailscale = tunnelAddress(/^(utun|tailscale)/);
  const found = await rawRoute('check', 'tailscale');
  if (tailscale) {
    assert.equal(found.vpn.detail, 'ready', 'This Mac is on Tailscale at ' + tailscale + ' but the check said ' + found.vpn.detail);
    assert.equal(found.vpn.address, tailscale);
    await rawRoute('off');
  } else {
    assert.equal(found.vpn.detail, 'noAddress');
    assert.equal(found.vpn.pill, 'setUp');
    assert.equal(found.vpn.saved, false);
  }
  // F5: picking a provider reads this Mac's own address at once, with no probe of the Hub (that is Check connection).
  {
    const described = await rawRoute('describe', 'tailscale');
    if (tailscale) {
      assert.equal(described.vpn.thisMac, tailscale, 'Describe did not find this Mac on Tailscale at ' + tailscale);
      assert.equal(described.vpn.pill, 'setUp', 'A found address is not a verified route');
      assert.equal(described.vpn.detail, 'none');
      assert.equal(described.vpn.saved, false);
    } else {
      assert.equal(described.vpn.thisMac, undefined);
      assert.equal(described.vpn.detail, 'noAddress');
    }
    // Through the page: the tile shows it before anything is checked.
    await click('route-switch-host');
    await until(() => page("document.querySelectorAll('#route-panel-host .route-tile').length === 6"), 'the provider tiles');
    await page("document.querySelector('.route-tile[data-provider=tailscale]').click()");
    if (tailscale) {
      // This Mac is on Tailscale, so the page checks by itself as soon as the provider is picked (nothing to press): the Hub answers on this Mac's own address.
      // A route that is ready shows its diagram ("Home and away"); the guide is a tab away.
      await until(() => page("document.querySelector('#route-panel-host .route-row[data-route=vpn] .pill')?.textContent === 'Ready'"), 'the automatic check of this Mac’s own Tailscale address');
      assert.match(await page("document.getElementById('route-stage').textContent"), /Home and away.*at home and on Tailscale everywhere else/);
      assert.equal((await rawRoute('describe')).vpn.address, tailscale);
      await shot('route-host-detected-checked-by-itself');
    } else {
      await until(() => page("document.getElementById('route-result')?.textContent.includes('isn’t on Tailscale yet')"), 'the missing-VPN words');
    }
    await click('route-switch-host');
    await until(async () => (await rawRoute('describe')).vpn.saved === false, 'the switch to be off again');
  }
  assert.equal((await rawRoute('check', 'zerotier')).vpn.detail, Object.keys(networkInterfaces()).some(name => /^(feth|zt)/.test(name)) ? 'ready' : 'noAddress');
  await rawRoute('off');
  assert.equal((await rawRoute('check', 'bogus')).vpn.saved, false, 'An unknown provider must record nothing');
  // The whole path through the page: switch, tile, typed address, Check. This Mac's own home network address is a real address of this Mac that
  // the running Hub answers on, as the same Hub it answers as on loopback, so the Hub accepts it and records it in the vault.
  await click('route-switch-host');
  await until(() => page("document.querySelectorAll('#route-panel-host .route-tile').length === 6"), 'the provider tiles');
  await page("document.querySelector('.route-tile[data-provider=other]').click()");
  await until(() => page("!!document.getElementById('route-typed')"), 'the typed address field');
  await page(`(() => { const i = document.getElementById('route-typed'); i.value = ${JSON.stringify(described.lan.address)}; i.dispatchEvent(new Event('input', {bubbles: true})); })()`);
  await shot('route-host-typed');
  await click('route-check');
  await until(() => page("document.querySelector('#route-panel-host .route-row[data-route=vpn] .pill')?.textContent === 'Ready'"), 'the Hub to accept its own address', 200);
  assert.match(await page("document.getElementById('route-stage').textContent"), /Home and away/);
  await shot('route-host-ready');
  const saved = await rawRoute('describe', 'other');
  assert.equal(saved.vpn.saved, true);
  assert.equal(saved.vpn.provider, 'other');
  assert.equal(saved.vpn.address, described.lan.address);
  assert.equal(saved.vpn.pill, 'ready');
  // Turning the switch off takes it out again, and the Recovery Kit controls never moved.
  await click('route-switch-host');
  await until(async () => (await rawRoute('describe')).vpn.saved === false, 'the route to be given back');
  assert.equal(await page("!document.getElementById('kit-save').disabled && !!document.getElementById('kit-continue')"), true);
}

try {
  // ---- A. A finished Hub ----
  const finished = join(dir, 'finished', 'profile');
  await launch(finished);
  await signInAndClaim();
  assert.equal(hub.role, 'host');
  assert.equal(hub.ready, false, 'The Hub was finished before the kit was saved');
  await realRouteChecks();
  // Download Recovery Kit writes the file and says where; it does not confirm the kit (the Hub is not finished until Continue), and "I changed my mind" stays.
  await click('kit-save');
  await until(() => page("!document.getElementById('kit-saved').hidden"), 'the kit to be downloaded');
  assert.match(await page("document.getElementById('kit-saved-text').textContent"), /^Saved to [^›]+ › Crescent Recovery Kit( \(\d+\))?\.txt$/);
  assert.equal(hub.ready, false, 'Downloading the kit finished the Hub');
  assert.equal(await page("document.getElementById('kit-undo').hidden"), false, 'Downloading the kit took the way out away');
  assert.deepEqual((await readdir(join(finished, '..', 'downloads'))).filter(name => name.startsWith('Crescent Recovery Kit')), ['Crescent Recovery Kit.txt']);
  await continueFromKit();
  await until(() => hub.ready, 'the account service to hear that the Hub is ready');
  await shot('host-before-quit');
  await quit();
  // Quit during onboarding (Welcome had moved on to Import), then open the same Profile again.
  actions = [];
  await launch(finished);
  const seen = await watchSteps(steps => steps.at(-1) === 2, 'Welcome to resume at Import');
  await shot('finished-host-reopened');
  // Mac to Mac sync: a Hub Mac whose Hub runs says which Profile hosts it and what this Mac is called (the vault's `hub.mac` record), so that a joining Mac can link its own Profile to it.
  await until(async () => (await readFile(join(dir, 'phone-sync-trace.jsonl'), 'utf8').catch(() => '')).split('\n').some(line => line.includes('"event":"hub-mac"') && line.includes('"state":"written"')), 'the Hub Mac to write hub.mac', 200);
  assert.ok(!seen.includes(9), 'Welcome showed the Hub choices again: ' + JSON.stringify(seen));
  assert.ok(!seen.includes(10), 'Welcome asked for the Recovery Kit again: ' + JSON.stringify(seen));
  assert.ok(actions.length > 0 && actions.every(action => ['lookup', 'ready', 'initialized'].includes(action)),
    'The browser sent more than a lookup for a finished Hub: ' + JSON.stringify(actions));
  assert.ok(!actions.includes('claim'));
  assert.equal(await page("document.querySelector('.step[data-step=\"2\"]').hidden"), false);
  await quit();

  // ---- B. A Hub that was never finished ----
  Object.assign(hub, {role: 'none', initialized: false, ready: false, relationship: randomUUID()});
  const unfinished = join(dir, 'unfinished', 'profile');
  await launch(unfinished);
  await signInAndClaim();
  assert.equal(hub.role, 'host');
  await quit();  // the kit is on screen and was never confirmed
  actions = [];
  await launch(unfinished);
  await until(async () => (await step()) === 9, 'the Hub choices for an unfinished host');
  await until(() => page("document.getElementById('setup-host-label').textContent === 'Start my Personal Hub' && !document.getElementById('hub-undo').hidden"),
    'Start my Personal Hub and “I changed my mind — just use this Mac (no sync)”');
  assert.equal(await page("document.getElementById('setup-host').dataset.accountAction"), 'resumeHost');
  await pause(3000);  // a start would reach the loader by itself within a second or two
  assert.equal(await step(), 9, 'An unfinished Hub was started without a click');
  assert.ok(actions.length > 0 && actions.every(action => action === 'lookup'), 'Unexpected requests for an unfinished host: ' + JSON.stringify(actions));
  await shot('unfinished-host-reopened');
  // F9: this Mac's Hub is not running (never started this run): the Hub Mac's rows say so instead of Ready, and nothing is contacted.
  {
    const stopped = await rawRoute('describe');
    assert.equal(stopped.role, 'host', 'A Hub Mac whose Hub is not running stopped being the Hub Mac');
    assert.equal(stopped.hubRunning, false);
    assert.equal(stopped.lan.pill, 'silent', 'A stopped Hub still said Ready on the home network');
    assert.equal(stopped.vpn.pill, 'silent');
    assert.equal(stopped.vpn.detail, 'hubOff');
  }
  await quit();  // this browser was left running for the rest of the test, and the run never ended by itself
  // ---- C. The reservation is removed while this Hub Mac is on Import (F4), and it uses its earlier Hub again (F6) ----
  const finishHub = async () => {
    await signInAndClaim();
    await continueFromKit();
    await until(() => hub.ready, 'the account service to hear that the Hub is ready');
  };
  const reset = account => Object.assign(hubs[account], newRow());
  const exists = path => stat(path).then(() => true, () => false);
  const sync = profile => join(profile, 'Crescent Sync');
  const retired = async profile => (await readdir(profile)).filter(name => name.startsWith('Crescent Retired Hub '));
  const localState = async profile => JSON.parse(await readFile(join(profile, 'Local State'), 'utf8')).crescent ?? {};
  const reused = join(dir, 'reused', 'profile');
  reset('a');
  await launch(reused);
  await finishHub();
  const hubFile = await stat(join(sync(reused), 'hub.sqlite'));
  // The account service loses the reservation (its row was removed). Welcome is on Import and the Hub keeps running.
  Object.assign(hub, {role: 'none', initialized: false, ready: false});
  await page('crescentWelcome.watchHubNow()');
  await until(async () => (await page('crescentWelcome.hubLost')) === 'choose', 'the notice that the account no longer has a Hub');
  assert.equal(await step(), 2, 'The person was moved off Import');
  assert.equal(await page("document.getElementById('hub-lost-title').textContent"), 'Your account no longer has a Hub.');
  assert.equal(await page("document.querySelector('.step[data-step=\"2\"]').hidden"), false);
  assert.ok(await exists(join(sync(reused), 'hub.sqlite')), 'The notice must not touch the Hub');
  await shot('f4-notice-on-import');
  // Set it up again: the Hub choices say what happens to the Hub that is still here, before the click.
  await click('hub-lost-again');
  await until(async () => (await step()) === 9, 'the Hub choices');
  await claimReady();
  await page("document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  assert.match(await page("document.querySelector('[data-plan-card=\"free\"] .plan-card-note').textContent"), /Your earlier Hub is still on this Mac.*reconnects that same Hub to your account.*paired phones stay/);
  await shot('f6-use-this-mac-again');
  actions = [];
  await claimFree();
  const seenAgain = await watchSteps(steps => steps.at(-1) === 2, 'Import after using the earlier Hub again');
  assert.ok(!seenAgain.includes(10), 'The Recovery Kit was asked for again for a Hub whose kit was saved: ' + JSON.stringify(seenAgain));
  assert.ok(actions.includes('claim') && hub.role === 'host');
  await until(() => page("!document.getElementById('hub-reused-note').hidden"), 'the note that the earlier Hub is connected again');
  assert.equal(await page("document.getElementById('hub-reused-note').textContent"), 'Your earlier Personal Hub on this Mac is connected to your account again. Its Recovery Kit and paired phones are unchanged.');
  assert.equal((await stat(join(sync(reused), 'hub.sqlite'))).ino, hubFile.ino, 'A new Hub was made instead of using the earlier one');
  assert.deepEqual(await retired(reused), [], 'Nothing is retired when this Mac hosts again');
  await shot('f6-earlier-hub-again-import');
  await quit();
  // The same, after a restart: the Hub is off at launch, the account has no reservation.
  Object.assign(hub, {role: 'none', initialized: false, ready: false});
  await launch(reused);
  await until(async () => (await step()) === 9, 'the Hub choices after a restart');
  await claimReady();
  assert.match(await page("document.querySelector('[data-plan-card=\"free\"] .plan-card-note').textContent"), /Your earlier Hub is still on this Mac/);
  assert.equal(await page("!!document.getElementById('setup-other') || !!document.getElementById('setup-other-detail')"), false, 'The other-Mac choice is back');
  await shot('f6-choices-after-restart');
  await claimFree();
  await until(async () => (await step()) === 2, 'Import after a restart');
  assert.equal((await stat(join(sync(reused), 'hub.sqlite'))).ino, hubFile.ino);
  await quit();

  // ---- D. Another Mac hosts now: this Mac retires its earlier Hub (never deletes it), then connects (F6) ----
  const joining = join(dir, 'joining', 'profile');
  reset('a');
  await launch(joining);
  await finishHub();
  const joiningFile = await stat(join(sync(joining), 'hub.sqlite'));
  await quit();
  const otherMacs = randomUUID();
  Object.assign(hub, {role: 'client', initialized: false, ready: true, relationship: otherMacs});
  actions = [];
  await launch(joining);
  await until(async () => (await step()) === 9 && await page("!document.getElementById('old-hub').hidden"), 'the old-Hub choice');
  assert.equal(await page("document.getElementById('title-9').textContent"), 'Your Hub is on another Mac now.');
  assert.match(await page("document.getElementById('old-hub').textContent"), /Nothing is deleted:[\s\S]*Crescent Retired Hub[\s\S]*Phones paired to the old Hub stop syncing[\s\S]*old Recovery Kit belongs to the old Hub/);
  await pause(1500);
  assert.ok(await exists(join(sync(joining), 'hub.sqlite')), 'The old Hub was touched before the person chose');
  assert.ok(actions.length > 0 && actions.every(action => action === 'lookup'), 'Unexpected requests before the choice: ' + JSON.stringify(actions));
  assert.deepEqual(await retired(joining), []);
  assert.equal(await exists(join(joining, 'Crescent Sync Client')), false, 'Joining started before the choice');
  await shot('f6-old-hub-choice');
  // F7: the right side is the other Mac hosting the Hub, with nothing to press, and it does not rotate to the Cloud picture.
  assert.equal(await hubPicture(), 'true|true|Your other Mac hosts the Hub|Other Mac · Hub|This Mac', 'The retire choice showed the wrong picture');
  await pause(5600);
  assert.equal(await hubPicture(), 'true|true|Your other Mac hosts the Hub|Other Mac · Hub|This Mac', 'The retire choice’s picture rotated');
  await shot('f7-retire-choice-other-mac-right-panel');
  await click('old-hub-retire');
  await until(async () => (await step()) === 11, 'connecting to the other Mac’s Hub after retiring');
  const parked = await retired(joining);
  assert.equal(parked.length, 1, 'Expected one retired Hub folder: ' + JSON.stringify(parked));
  assert.equal(await exists(sync(joining)), false, 'The old Hub is still at its place');
  assert.equal((await stat(join(joining, parked[0], 'hub.sqlite'))).ino, joiningFile.ino, 'The retired folder does not hold the old Hub');
  assert.ok(!actions.includes('release') && !actions.includes('claim'), 'The retire sent a release or a claim: ' + JSON.stringify(actions));
  await shot('f6-connecting-after-retire');
  await quit();
  // Reopened: the old Hub stays retired (no choice again), this Mac keeps connecting.
  await launch(joining);
  await watchSteps(steps => steps.at(-1) === 11, 'connecting after a restart');
  assert.deepEqual(await retired(joining), parked);
  await quit();

  // ---- E. One pairing per account: switching accounts keeps every account's pairing ----
  // These Profiles start with a pairing already saved, as pairing writes it. A pairing saved before slots is the LEGACY one (the three older prefs, folder "Crescent Sync Client"): it
  // moves into its owner's slot (a record, not a folder move) when the owner's own answer shows it is theirs. A slot is Local State `account_replicas[<slot key>]` with its folder.
  const R = randomUUID();
  const legacyFolder = 'Crescent Sync Client';
  const seedFolder = async (profile, folder, relationship) => {
    await mkdir(join(profile, folder), {recursive: true});
    await writeFile(join(profile, folder, 'account'), relationship);
    await writeFile(join(profile, folder, 'join-role'), 'join\n');
    await writeFile(join(profile, folder, 'enabled'), 'enabled\n');
  };
  const seed = async (name, owner, joined = false) => {
    const profile = join(dir, name, 'profile');
    await seedFolder(profile, legacyFolder, R);
    await writeFile(join(profile, 'Local State'), JSON.stringify({crescent: {account_replica: R, ...(owner ? {account_replica_owner: owner} : {}), ...(joined ? {account_replica_joined: R} : {})}}));
    return profile;
  };
  // Pairings already in slot form, one per account: [{account, relationship, folder?, joined?}].
  const seedSlots = async (name, pairings) => {
    const profile = join(dir, name, 'profile');
    const slots = {};
    for (const {account, relationship, folder = legacyFolder + ' ' + slotKey(account.id), joined} of pairings) {
      await seedFolder(profile, folder, relationship);
      slots[slotKey(account.id)] = {relationship, folder, ...(joined ? {joined: relationship} : {})};
    }
    await writeFile(join(profile, 'Local State'), JSON.stringify({crescent: {account_replicas: slots}}));
    return profile;
  };
  const savedAccount = (profile, folder = legacyFolder) => exists(join(profile, folder, 'account')).then(found => found && readFile(join(profile, folder, 'account'), 'utf8'));
  const slotOf = async (profile, account) => (await localState(profile)).account_replicas?.[slotKey(account.id)];
  const legacyOf = async profile => {
    const local = await localState(profile);
    return {relationship: local.account_replica ?? '', owner: local.account_replica_owner ?? '', joined: local.account_replica_joined ?? ''};
  };
  const noLegacy = async (profile, why) => assert.deepEqual(await legacyOf(profile), {relationship: '', owner: '', joined: ''}, why);
  // The legacy pairing is untouched (nobody's answer moved or judged it).
  const legacyKept = async (profile, owner, why = '') => {
    assert.equal(await savedAccount(profile), R, 'The saved pairing was changed ' + why);
    assert.deepEqual(await legacyOf(profile), {relationship: R, owner, joined: (await legacyOf(profile)).joined}, 'Wrong legacy record ' + why);
  };
  // The legacy pairing now sits in its owner's slot: same folder, same Hub, same joined mark; the three older prefs are gone.
  const movedInto = async (profile, account, joined) => {
    const slot = await slotOf(profile, account);
    assert.ok(slot, 'The pairing did not move into the account’s slot');
    assert.equal(slot.relationship, R);
    assert.equal(slot.folder, legacyFolder, 'Moving the pairing’s record moved or renamed its folder');
    assert.equal(slot.joined, joined ? R : undefined);
    assert.equal(await savedAccount(profile), R, 'The pairing’s own folder was changed');
    await noLegacy(profile, 'The older prefs stayed after the pairing moved into a slot');
  };
  // E1. Another account signs in (no Hub registered for it): its answer never judges the first account's pairing. A Mac is a Hub or a joining Mac, so it cannot host while that pairing
  // is here: told why, with no "Check again" (waiting cannot change it) but a real way out, and its own pairing would be a different one.
  const switched = await seed('switched', accounts.a.id);
  reset('b');
  await launch(switched);
  await signIn(accounts.b);
  await until(async () => (await step()) === 9, 'the Hub choices for the second account');
  await claimReady();
  await pause(1500);
  await claimFree();
  // An account with no Hub that this Mac cannot host for is answered on page 2: the words, Sign out, and Just this Mac; no Check again (waiting cannot change it) and no several devices.
  await until(async () => (await step()) === 9 && await page(`document.getElementById('hub-status').textContent === ${JSON.stringify(CONFLICT_WORDS.otherAccount)}`), 'the words for another account’s pairing');
  assert.equal(await page(`['hub-retry', 'hub-signout', 'use-local', 'use-devices'].map(id => !!document.getElementById(id).getClientRects().length).join()`), 'false,true,true,false',
    'The refusal must offer Sign out and Just this Mac, and no Check again or several devices');
  assert.equal(await page("!!document.getElementById('setup-continue')"), false, 'The old way round the account is back');
  assert.ok(!actionsOf.b.includes('claim'), 'A claim was sent for an account that cannot host here: ' + JSON.stringify(actionsOf.b));
  await shot('account-switch-pairing-kept');
  await quit();
  await legacyKept(switched, accounts.a.id);
  assert.equal(await slotOf(switched, accounts.b), undefined, 'A slot was made for an account that holds no pairing');
  // E1b. The same with the other account's pairing in its own slot (the new layout): B cannot host beside it either, and nothing of A's changes.
  const aSlotOnly = await seedSlots('slot-of-a-only', [{account: accounts.a, relationship: R}]);
  reset('b');
  await launch(aSlotOnly);
  await signIn(accounts.b);
  await until(async () => (await step()) === 9, 'the Hub choices for B beside A’s slot pairing');
  await claimFree();
  await until(async () => (await step()) === 9 && await page(`document.getElementById('hub-status').textContent === ${JSON.stringify(CONFLICT_WORDS.otherAccount)}`), 'the refusal to host beside A’s slot pairing');
  await quit();
  assert.equal(await savedAccount(aSlotOnly, legacyFolder + ' ' + slotKey(accounts.a.id)), R, 'A’s slot pairing was touched by B');
  assert.equal((await slotOf(aSlotOnly, accounts.a)).relationship, R);
  assert.equal(await slotOf(aSlotOnly, accounts.b), undefined);
  // E2. The first account signs in again, and its Hub is the one it was paired with: it resumes without pairing again (nothing is deleted, no claim, no new link needed first), and its
  // pairing moves into its own slot (its folder stays).
  const back = await seed('back', accounts.a.id);
  reset('a');
  Object.assign(hub, {role: 'client', initialized: false, ready: true, relationship: R});
  actions = [];
  await launch(back);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'the first account to resume its connection');
  assert.ok(!actions.includes('claim'));
  await shot('account-switch-first-account-resumes');
  await quit();
  await movedInto(back, accounts.a, false);
  // E3. The first account signs in and its Hub is gone: ITS answer removes ITS pairing (the folder, and its slot), so it can host again.
  const gone = await seed('gone', accounts.a.id);
  reset('a');
  await launch(gone);
  await signIn(accounts.a);
  await until(async () => (await step()) === 9, 'the Hub choices after the first account’s Hub is gone');
  await claimReady();
  await quit();
  assert.equal(await savedAccount(gone), false, 'The owner’s answer did not remove the dead pairing');
  assert.equal(await exists(join(gone, legacyFolder)), false, 'The dead pairing’s folder is still there');
  await noLegacy(gone, 'The dead pairing’s record stayed');
  assert.equal(await slotOf(gone, accounts.a), undefined);
  // E4. A pairing saved before owners were recorded: another account's answer leaves it alone, and it makes no slot for that account ...
  const legacyOther = await seed('legacy-other', '');
  reset('b');
  await launch(legacyOther);
  await signIn(accounts.b);
  await until(async () => (await step()) === 9, 'the Hub choices for a pairing nobody can be shown to own');
  await pause(2000);
  await quit();
  await legacyKept(legacyOther, '', 'by another account’s answer');
  assert.equal(await slotOf(legacyOther, accounts.b), undefined);
  // E5. ... and the account whose Hub it is adopts it, once its answer shows that: its record moves into its slot.
  const legacyMine = await seed('legacy-mine', '');
  reset('a');
  Object.assign(hub, {role: 'client', initialized: false, ready: true, relationship: R});
  await launch(legacyMine);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'the first account to resume its older pairing');
  await pause(1500);
  await quit();
  await movedInto(legacyMine, accounts.a, false);
  // E6 (F3). The native fact `joined` (this Mac finished its first full pull from the Hub) is kept per pairing in Local State: a pairing that has not finished its first pull
  // says false, one that has says true (and lets Welcome go on while the Hub does not answer), and a dead pairing's mark goes with it.
  const unjoined = await seed('unjoined', accounts.a.id);
  reset('a');
  Object.assign(hub, {role: 'client', initialized: false, ready: true, relationship: R});
  await launch(unjoined);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'a paired Mac that has not finished its first pull');
  assert.equal((await rawSetup()).joined, false, 'A pairing without a finished first pull said it had joined');
  assert.equal(await page("!document.getElementById('client-continue').getClientRects().length"), true, 'A Mac that never finished its first pull was offered to continue');
  await shot('f3-never-pulled-real-browser');
  await quit();
  assert.equal((await slotOf(unjoined, accounts.a)).joined, undefined, 'A joined mark appeared without a first pull');
  const joinedPairing = await seed('joined-pairing', accounts.a.id, true);
  await launch(joinedPairing);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'a joined Mac to resume its connection');
  const answer = await rawSetup();
  assert.equal(answer.role, 'client');
  assert.equal(answer.joined, true, 'A joined mark kept in Local State was not read back');
  await until(() => page("!document.getElementById('client-continue').hidden && !!document.getElementById('client-continue').getClientRects().length"), 'a joined Mac to be offered to continue while the Hub is not answering');
  assert.notEqual(await page("document.getElementById('title-11').textContent"), 'Waiting for your Hub.');
  assert.equal(await page("!document.getElementById('client-signout').getClientRects().length"), true, 'A joined Mac was offered Sign out of this account to get past a Hub that is not answering');
  await shot('f3-joined-real-browser');
  await quit();
  await movedInto(joinedPairing, accounts.a, true);  // the joined mark moved with the pairing and survived the restart
  // A mark for another relationship is not this pairing's: it never says this Mac has joined.
  const foreign = await seed('foreign-mark', accounts.a.id);
  await writeFile(join(foreign, 'Local State'), JSON.stringify({crescent: {account_replica: R, account_replica_owner: accounts.a.id, account_replica_joined: randomUUID()}}));
  await launch(foreign);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'a Mac with another relationship’s mark');
  assert.equal((await rawSetup()).joined, false, 'Another relationship’s joined mark counted');
  await quit();
  // The account's own answer says its Hub is gone: the dead pairing goes, and its joined mark with it.
  const deadJoined = await seed('dead-joined', accounts.a.id, true);
  reset('a');
  await launch(deadJoined);
  await signIn(accounts.a);
  await until(async () => (await step()) === 9, 'the Hub choices after a joined pairing’s Hub is gone');
  await claimReady();
  await quit();
  assert.equal(await slotOf(deadJoined, accounts.a), undefined, 'A dead pairing kept its slot (and its joined mark)');
  await noLegacy(deadJoined, 'A dead pairing kept its joined mark');

  // ---- E7. Two accounts, each with its own pairing on one Mac: switching and switching back (one run, through Sign out) ----
  // A's pairing is in a slot of the new layout; B's is the legacy pairing that B owns. Only the signed-in account's pairing is open (its folder gets its replica store); the other's
  // stays closed on disk, untouched; switching back resumes the first without pairing again (no new pairing, no deletion, no claim).
  const RA = randomUUID(), RB = randomUUID();
  const two = await seedSlots('two-pairings', [{account: accounts.a, relationship: RA}, {account: accounts.b, relationship: RB, folder: legacyFolder}]);
  const folderA = legacyFolder + ' ' + slotKey(accounts.a.id);
  reset('a'); reset('b');
  Object.assign(hubs.a, {role: 'client', initialized: false, ready: true, relationship: RA});
  Object.assign(hubs.b, {role: 'client', initialized: false, ready: true, relationship: RB});
  // The page's own sign-out request, through the real native side: the refusals' "Sign out of this account" sends exactly this. It answers busy while a lookup is under way: ask again.
  const signOut = async () => {
    for (let attempt = 0; attempt < 100; attempt++) {
      const answer = await rawSetup('signOut');
      if (answer.state === 'loading') return;
      assert.equal(answer.state, 'busy', 'Sign out was refused: ' + JSON.stringify(answer));
      await pause(100);
    }
    throw Error('Sign out never started');
  };
  // Signs the Profile out the way the browser's own sign-out leaves the disk (the saved session is gone), for a run that must start signed out.
  const dropSession = async profile => {
    for (const name of await readdir(profile)) await rm(join(profile, name, 'Crescent Cloud', 'session'), {force: true}).catch(() => {});  // some entries are files, not Profiles
  };
  const store = (profile, folder) => exists(join(profile, folder, 'replica.sqlite'));
  const wasOpen = async (profile, folder) => (await stat(join(profile, folder, 'replica.sqlite'))).mtimeMs;
  actions = [];
  Object.assign(linkPosts, {a: 0, b: 0});
  await launch(two);
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'account A to resume its own pairing');
  await until(() => store(two, folderA), 'account A’s replica store to be opened');
  await until(() => linkPosts.a > 0, 'account A’s pairing to ask the service for a link');
  assert.equal(linkPosts.b, 0, 'Account B’s pairing was used while A is signed in');
  assert.equal(await store(two, legacyFolder), false, 'Account B’s closed pairing was opened for A');
  assert.equal(await savedAccount(two, legacyFolder), RB, 'Account B’s pairing was touched');
  assert.ok(!actions.includes('claim'));
  await shot('e7-account-a-own-pairing');
  // Switch to B in the same run: A is signed out (the refusal screens' own way out, here sent straight), then B signs in.
  await signOut();
  await signIn(accounts.b);
  await until(async () => (await step()) === 11, 'account B to resume its own pairing');
  await until(() => store(two, legacyFolder), 'account B’s replica store to be opened');
  await until(() => linkPosts.b > 0, 'account B’s pairing to ask the service for a link');
  // A's pairing is closed now: it asks the service for nothing (its polls come every few seconds while it is open), and its files do not change.
  const aClosedAt = await wasOpen(two, folderA), aPosts = linkPosts.a;
  await pause(8000);
  assert.equal(await wasOpen(two, folderA), aClosedAt, 'Account A’s pairing kept running after A signed out');
  assert.equal(await savedAccount(two, folderA), RA, 'Account A’s pairing was touched by the switch');
  assert.equal(linkPosts.a, aPosts, 'Account A’s pairing kept asking the service for a link while A was signed out');
  assert.ok(linkPosts.b > 0);
  await shot('e7-account-b-own-pairing');
  // And back to A: its pairing opens again, nothing was paired anew, nothing was deleted.
  await signOut();
  await signIn(accounts.a);
  await until(async () => (await step()) === 11, 'account A to resume after the switch back');
  await until(() => linkPosts.a > aPosts, 'account A’s pairing to open again');
  assert.ok(!actions.includes('claim') && !actions.includes('release'), 'Switching accounts claimed or released a Hub: ' + JSON.stringify(actions));
  await shot('e7-switched-back-to-a');
  await quit();
  const afterTwo = await localState(two);
  assert.equal(afterTwo.account_replicas[slotKey(accounts.a.id)].relationship, RA);
  assert.equal(afterTwo.account_replicas[slotKey(accounts.b.id)].relationship, RB);
  assert.equal(afterTwo.account_replicas[slotKey(accounts.a.id)].folder, folderA);
  assert.equal(afterTwo.account_replicas[slotKey(accounts.b.id)].folder, legacyFolder);
  assert.equal(await savedAccount(two, folderA), RA);
  assert.equal(await savedAccount(two, legacyFolder), RB);

  // ---- E8. A Mac is a Hub or a joining Mac, never both: another account's Hub on this Mac blocks joining (and is never offered to be retired) ----
  const hostA = join(dir, 'hub-of-a', 'profile');
  reset('a'); reset('b');
  await launch(hostA);
  await finishHub();
  await quit();
  assert.equal((await localState(hostA)).hub_owner, accounts.a.id, 'The Hub’s owner was not recorded');
  const hubFileA = await stat(join(sync(hostA), 'hub.sqlite'));
  hub.initialized = hub.ready = true;
  // Account B signs in on this Mac (its own Hub is on another Mac): it cannot join beside A's Hub and cannot retire it.
  await dropSession(hostA);
  Object.assign(hubs.b, {role: 'client', initialized: false, ready: true, relationship: randomUUID()});
  actionsOf.b = [];
  await launch(hostA);
  await signIn(accounts.b);
  await until(async () => (await step()) === 1 && await page(`document.getElementById('setup-message').textContent === ${JSON.stringify(CONFLICT_WORDS.otherHub)}`), 'the words for another account’s Hub on this Mac');
  assert.equal(await page(`['setup-retry', 'setup-signout'].map(id => !document.getElementById(id).hidden).join()`), 'false,true');
  assert.equal(await page("!!document.getElementById('setup-continue')"), false, 'The old way round the account is back');
  assert.equal(await page("!!document.getElementById('old-hub') && !document.getElementById('old-hub').hidden"), false, 'The retire choice was offered for another account’s Hub');
  assert.ok(!actionsOf.b.some(action => !['lookup'].includes(action)), 'Something other than lookups was sent for B: ' + JSON.stringify(actionsOf.b));
  assert.equal(await exists(join(hostA, 'Crescent Sync Client')), false, 'B started a pairing beside A’s Hub');
  assert.equal((await retired(hostA)).length, 0, 'A’s Hub was retired by B');
  await shot('e8-account-b-refused-hub-of-a');
  // B has no Hub at all: the Hub choices do not talk about "your earlier Hub", and claiming is refused for the same reason.
  await click('setup-signout');  // the refusal's own button
  reset('b');
  await signIn(accounts.b);
  await until(async () => (await step()) === 9, 'the Hub choices for B beside A’s Hub');
  await claimReady();
  await page("document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  assert.ok(!/earlier Hub/.test(await page("document.querySelector('[data-plan-card=\"free\"] .plan-card-note').textContent")), 'B was told A’s Hub is B’s earlier Hub');
  await claimFree();
  await until(async () => (await step()) === 1 && await page(`document.getElementById('setup-message').textContent === ${JSON.stringify(CONFLICT_WORDS.otherHub)}`), 'the refusal to host on A’s Hub');
  assert.ok(!actionsOf.b.includes('claim'), 'B claimed a Hub on A’s Mac');
  // Sign out and sign in as A: its own Hub is still here, untouched, and A is the Hub Mac again.
  await click('setup-signout');  // the refusal's own button
  await signIn(accounts.a);
  await until(async () => [2, 11].includes(await step()), 'account A to find its Hub on this Mac');
  assert.equal((await rawSetup()).role, 'host');
  await quit();
  assert.equal((await stat(join(sync(hostA), 'hub.sqlite'))).ino, hubFileA.ino, 'A’s Hub was replaced');
  assert.equal((await localState(hostA)).hub_owner, accounts.a.id);
  assert.equal(await exists(join(hostA, 'Crescent Sync Client')), false);

  // ---- F. The Hub Mac opens Welcome again with its finished Hub (F8) ----
  const hostAgain = join(dir, 'host-again', 'profile');
  reset('a');
  await launch(hostAgain);
  await finishHub();
  await quit();
  hub.initialized = hub.ready = true;  // the account service has heard the onboarding end on this Mac
  await launch(hostAgain);
  await until(async () => (await step()) === 11, 'the finished Hub Mac to show its Hub');
  assert.equal(await page("document.getElementById('eyebrow-11').textContent"), 'Sync · this Mac', 'The Hub Mac was shown the joining Mac’s eyebrow');
  assert.equal(await page("document.getElementById('title-11').textContent"), 'Your Hub is on this Mac.');
  assert.match(await page("document.getElementById('client-message').textContent"), /^This Mac hosts your Personal Hub\. /);
  assert.equal(await hubPicture(), 'true|true|This Mac hosts your Hub|This Mac · Hub|Laptop', 'The Hub Mac was shown the other Mac’s picture');
  assert.equal(await page(`['client-retry', 'client-signout', 'client-network', 'client-per-mac-note'].map(id => !!document.getElementById(id).getClientRects().length).join()`), 'false,false,false,false',
    'The Hub Mac was offered the joining Mac’s buttons or notes');
  assert.equal(await page("!!document.getElementById('client-continue').getClientRects().length"), true);
  assert.equal((await rawSetup()).role, 'host');
  await shot('f8-host-reopens-welcome');
  await click('client-continue');
  await until(async () => (await step()) === 5, 'Appearance');
  assert.equal(await page('crescentWelcome.syncRoute'), 'host', 'The Hub Mac went on as a joining Mac');
  await quit();
  console.log('HOST_RELAUNCH_PASS finished Hub resumes at Import without a click and writes hub.mac; unfinished Hub waits for Start and “I changed my mind”; the VPN route is checked against the real Hub; a removed reservation is noticed on Import, the earlier Hub is used again or retired (never deleted) to connect; each account has its own pairing (switching and switching back resumes without pairing again, nothing is deleted), a Mac is a Hub or a joining Mac never both');
} finally {
  await quit().catch(() => {});
  server.closeAllConnections();
  server.close();
  await rm(dir, {recursive: true, force: true, maxRetries: 5});
}
