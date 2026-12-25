#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of the blocking pack in a test copy of the browser (docs/plans/blocking-pack.md): it is fetched, checked and installed as a hidden built-in part, it and the
// blocker in the app never both leave ads alone, and everything that is not a good pack is refused.
//
//   node tools/chromium-blocking-pack-smoke.mjs [<browser executable>] [<result.json>]
//
// The pack here is a stand-in written for this test (a few rules and a worker that follows docs/plans/blocking-pack.md, "What the browser and the pack say to each other"),
// signed with keys made for the run. CRESCENT_BLOCKING_PACK=<folder> tests the real one, unpacked: it is copied, given versions, and signed with the same throwaway key.
// Synthetic Profiles, a loopback server, and no host outside it.
import assert from 'node:assert/strict';
import {createHash, generateKeyPairSync, sign} from 'node:crypto';
import {cp, mkdir, mkdtemp, readdir, readFile, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {findTestBrowser} from './chromium-test-process.mjs';

const root = resolve(fileURLToPath(import.meta.url), '../..');
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] ?? join(root, 'build/blocking-pack-result.json');
const work = await mkdtemp(join(tmpdir(), 'crescent-pack-'));
process.env.CRESCENT_DNR_APP = app;
process.env.CRESCENT_DNR_WORK = work;
const H = await import('../research/content-blocking/dnr-measurement/harness.mjs');
const {sleep, waitFor} = H;
const REAL = process.env.CRESCENT_BLOCKING_PACK;
const START_MS = 120000;                                  // kPackStartSeconds: how long a pack that has not answered in this run is waited for
const FLOOR = 'hfipjdgedlmlcedooenenamigjaejjog';         // the blocker in the app
const DATA = join(root, 'chromium/crescent/content_blocking/extension');
const lists = JSON.parse(await readFile(join(DATA, 'lists-manifest.json'), 'utf8')).lists.filter(l => l.file.startsWith('rules-'));
const COOKIE_RULES = lists.find(l => l.name === 'cookie-banners').ruleCount;
const ALL_RULES = lists.reduce((sum, l) => sum + l.ruleCount, 0);
const checks = [], scenarios = {};
const ok = (name, detail) => { checks.push(name); if (detail !== undefined) scenarios[name] = detail; console.log('ok', name); };

// Hosts the app's own lists block by name, so that whichever blocker is at work stops them.
const AD_HOSTS = [];
for (const r of JSON.parse(await readFile(join(DATA, 'rules-ads.json'), 'utf8'))) {
  const c = r.condition;
  if (r.action.type === 'block' && r.priority === 1 && Object.keys(c).length === 1 && c.requestDomains)
    for (const h of c.requestDomains) if (/^[a-z0-9-]+\.(com|net|io)$/.test(h) && AD_HOSTS.length < 12) AD_HOSTS.push(h);
}

// --------------------------------------------------------------------------------------------------------------------------------- the packs

const WORKER = `
const KEY = 'crescentBlocking', ACK = 'crescentBlockingAck';
let last = Promise.resolve();
function follow() { last = last.then(async () => {
  const state = (await chrome.storage.local.get(KEY))[KEY];
  if (!state) return;
  const allow = (id, condition) => ({id, priority: 100, action: {type: 'allowAllRequests'}, condition: {resourceTypes: ['main_frame'], ...condition}});
  const site = host => '^https?://(www\\\\.)?' + host.replaceAll('.', '\\\\.') + '(:[0-9]+)?([/?#]|$)';
  const add = !state.adsAndTrackers ? [allow(1, {})] : state.sitesOff.map((host, i) => allow(i + 1, {regexFilter: site(host)}));
  const had = await chrome.declarativeNetRequest.getDynamicRules();
  await chrome.declarativeNetRequest.updateDynamicRules({removeRuleIds: had.map(r => r.id), addRules: add});
  await chrome.storage.local.set({[ACK]: {session: state.session, seq: state.seq}});
}).catch(e => console.warn(e)); }
chrome.storage.onChanged.addListener((c, area) => { if (area === 'local' && c[KEY]) follow(); });
follow();`;

async function packFolder(version, {mute = false} = {}) {
  const folder = join(work, `pack-${version}${mute ? '-mute' : ''}`);
  if (REAL) {
    await cp(REAL, folder, {recursive: true});
    const path = join(folder, 'manifest.json');
    await writeFile(path, JSON.stringify({...JSON.parse(await readFile(path, 'utf8')), version}));
    if (mute) await writeFile(join(folder, 'js/crescent-bridge.js'), '');
    return folder;
  }
  await mkdir(folder, {recursive: true});
  await writeFile(join(folder, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Stand-in Pack', version, incognito: 'spanning',
    permissions: ['declarativeNetRequest', 'storage'], host_permissions: ['<all_urls>'], action: {}, background: {service_worker: 'worker.js'},
    declarative_net_request: {rule_resources: [{id: 'ads', enabled: true, path: 'ads.json'}]}}));
  await writeFile(join(folder, 'ads.json'), JSON.stringify([{id: 1, priority: 1, action: {type: 'block'}, condition: {requestDomains: AD_HOSTS}}]));
  await writeFile(join(folder, 'worker.js'), mute ? '' : WORKER);
  await writeFile(join(folder, 'probe.html'), '<!doctype html><title>probe</title>');
  return folder;
}
const PROBE = REAL ? 'popup.html' : 'probe.html';

const {privateKey, publicKey} = generateKeyPairSync('ed25519');
const other = generateKeyPairSync('ed25519').privateKey;
const KEY = `test-only-pack:${publicKey.export({type: 'spki', format: 'der'}).subarray(-32).toString('base64')}`;
let pem = null, PACK_ID = null;
const files = new Map();                                  // what the server has, by path
async function pack(version, options) {                    // `inside`: the version its own manifest has, when that is another one
  const made = await H.packCrx(await packFolder(options?.inside ?? version, options), options?.newKey ? null : pem);
  if (!pem) { pem = made.pem; PACK_ID = await H.crxId(made.crx); }
  return {version, body: await readFile(made.crx), name: `pack-${version}.crx`};
}
// What the server answers from now on. `p`: a pack, or null for "use no pack".
function serve(p, sequence, {key = privateKey, change = {}, body = p?.body} = {}) {
  if (p) files.set('/' + p.name, body);
  const payload = Buffer.from(JSON.stringify({type: 'crescent-blocking-pack', schemaVersion: 1, sequence, packId: PACK_ID, minAppVersion: '0.0.1',
    pack: p && {version: p.version, url: `https://pack.invalid.example/${p.name}`, size: p.body.length, sha256: createHash('sha256').update(p.body).digest('hex')}, ...change}));
  files.set('/pack-manifest.json', JSON.stringify({payload: payload.toString('base64'), signatures: [{keyId: 'test-only-pack', signature: sign(null, payload, key).toString('base64')}]}));
  return Date.now();
}
const asked = (since, path) => waitFor(() => hits.some(h => h.at >= since && h.path === path), {timeout: 30000, step: 200, what: `a request for ${path}`});

// ------------------------------------------------------------------------------------------------------------------------------- the browser

const {port: PORT, hits, close} = await H.startServer((host, url) => {
  if (files.has(url.pathname)) return {type: 'application/octet-stream', body: files.get(url.pathname)};
  if (url.pathname === '/pack-manifest.json') return {status: 503};
  if (url.pathname === '/page.html') return {type: 'text/html', body: `<!doctype html><title>page</title><p>page</p>${AD_HOSTS.map(h => `<img src="http://${h}:${PORT}/a.gif">`).join('')}<img src="http://control.test:${PORT}/a.gif">`};
  return null;
});
const resolver = H.resolverRules({port: PORT, testHosts: [...AD_HOSTS, 'control.test', 'fixture.test', 'sub.fixture.test', 'www.fixture.test', 'other.test']});
const F9 = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};      // the command that turns blocking off and on for a site, on a chord of the test Profile

async function newProfile(name, {ads = true, prefs = {}} = {}) {
  const profile = await H.createProfile(name, {prefs});
  await writeFile(join(profile.udd, 'Local State'), JSON.stringify({dns_over_https: {mode: 'off'},
    crescent: {content_blocking: {ads_and_trackers: ads, cookie_banners: true}, shortcut_overrides: {version: 2, bindings: F9}}}));
  return profile;
}
const REAL_MANIFEST = 'https://github.com/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json', REAL_ID = 'kgoodemfahkljoiegjggjhkhkckffipa';
let latest = null;                                       // for the message of a failed run
const start = async (profile, {switches = true, extraArgs = []} = {}) => latest = await H.launch(profile, {resolver, background: false, externalProviders: true,
  extraArgs: ['--enable-logging=stderr', '--vmodule=blocking_pack*=1', ...(switches ? [`--crescent-blocking-pack-id=${PACK_ID}`,
    `--crescent-blocking-pack-url=http://127.0.0.1:${PORT}/pack-manifest.json`, `--crescent-blocking-pack-key=${KEY}`] : []), ...extraArgs]});

const targets = async browser => (await browser.cdp.send('Target.getTargets')).targetInfos;
async function floorRules(browser) {
  const find = async () => (await targets(browser)).find(t => t.type === 'service_worker' && t.url.includes(FLOOR));
  let target = await waitFor(find, {timeout: 3000, what: 'its worker'}).catch(() => null);
  if (!target) {                                           // asleep, with nothing to do: only a page's session can start it
    const wake = await H.openTab(browser);
    await wake.navigate(`http://fixture.test:${PORT}/ok.html`);
    await wake.send('ServiceWorker.enable').catch(() => {});
    await wake.send('ServiceWorker.startWorker', {scopeURL: `chrome-extension://${FLOOR}/`}).catch(() => {});
    target = await waitFor(find, {timeout: 10000, what: 'the worker of the blocker in the app'}).catch(() => null);
    await wake.close();
  }
  if (!target) return null;
  const {sessionId} = await browser.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
  const r = await browser.cdp.send('Runtime.evaluate', {expression: 'chrome.declarativeNetRequest.getDynamicRules().then(r => r.filter(x => x.id < 900001).length)', awaitPromise: true, returnByValue: true}, sessionId);
  return r.result.value;                                  // the session is kept: an attached worker does not go to sleep
}
const inPack = async (browser, expression) => {
  const tab = await H.openTab(browser, `chrome-extension://${PACK_ID}/${PROBE}`);
  try { return await tab.eval(expression); } finally { await tab.close(); }
};
const packVersion = browser => inPack(browser, 'chrome.runtime.getManifest().version').catch(() => null);
const profilePref = async (profile, path) => path.reduce((v, k) => v?.[k], JSON.parse(await readFile(join(profile.udd, 'Default', 'Preferences'), 'utf8')));

// One page load: how many of the ad hosts were reached (0 while a blocker is at work).
async function adsReached(browser, host = 'fixture.test') {
  const since = Date.now();
  const tab = await H.openTab(browser);
  await tab.navigate(`http://${host}:${PORT}/page.html`);
  await sleep(1200);
  await tab.close();
  const mine = hits.filter(h => h.at >= since);
  assert.ok(mine.some(h => h.host === 'control.test'), 'the page asked for its other image');
  return mine.filter(h => AD_HOSTS.includes(h.host)).length;
}
const handedOver = browser => waitFor(async () => (await floorRules(browser)) === COOKIE_RULES, {timeout: 90000, step: 300, what: 'the pack to take over'});
const floorBack = browser => waitFor(async () => (await floorRules(browser)) === ALL_RULES, {timeout: START_MS + 90000, step: 300, what: 'the blocker in the app to take over'});

const netlogs = [];
async function stop(browser) { await browser.stop(); netlogs.push(browser.netlog); }

try {
  const v1 = await pack('1.0.0'), v2 = await pack('1.0.1'), mute = await pack('1.0.2', {mute: true}), v4 = await pack('1.0.3'), foreign = await pack('1.0.4', {newKey: true}), mislabelled = await pack('1.0.5', {inside: '1.0.0'});
  const record = async profile => JSON.parse(await readFile(join(profile.udd, 'Crescent Blocking Pack', 'pack.json'), 'utf8'));

  // --- 1. Without the test's switches: the pinned address is asked for, which this copy cannot reach. Until a pack comes, the blocker in the app does the work.
  {
    serve(v1, 1);
    const profile = await newProfile('pinned');
    const browser = await start(profile, {switches: false});
    await floorBack(browser);
    assert.equal(await adsReached(browser), 0, 'the blocker in the app does the work');
    await sleep(75000);                                    // the first check comes after a minute
    assert.equal(hits.filter(h => h.path.startsWith('/pack')).length, 0);
    await assert.rejects(stat(join(profile.udd, 'Crescent Blocking Pack', 'pack.json')));
    assert.equal(await adsReached(browser), 0, 'and still does');
    await stop(browser);                                   // the log is whole only then
    assert.ok((await readFile(browser.netlog, 'utf8')).includes(REAL_MANIFEST), 'the real address');
    ok('THE_PINNED_ADDRESS_IS_ASKED_FOR_AND_THE_BLOCKER_IN_THE_APP_WORKS_UNTIL_A_PACK_COMES');
    const quiet = await start(profile, {switches: false, extraArgs: ['--disable-background-networking']});
    await sleep(75000);
    assert.equal(await adsReached(quiet), 0, 'it is still there, and blocks');
    await stop(quiet);
    assert.ok(!(await readFile(quiet.netlog, 'utf8')).includes(REAL_MANIFEST), 'not in an automated test');
    ok('AUTOMATED_TESTS_DO_NOT_ASK_FOR_THE_REAL_PACK');
  }
  // --- 2. With ad blocking off nothing is fetched either.
  {
    const profile = await newProfile('off', {ads: false});
    const browser = await start(profile);
    await sleep(8000);
    assert.equal(hits.filter(h => h.path.startsWith('/pack')).length, 0);
    ok('WITH_AD_BLOCKING_OFF_NOTHING_IS_FETCHED');
    await stop(browser);
  }

  // --- 3a. No network at the start: again soon, three times, and then in the ordinary time (2 and 5 seconds in a test copy; minutes and hours in a release).
  {
    files.delete('/pack-manifest.json');
    const profile = await newProfile('unreached'), since = Date.now();
    const browser = await start(profile);
    const asks = () => hits.filter(h => h.at >= since && h.path === '/pack-manifest.json').map(h => h.at);
    await waitFor(() => asks().length >= 5, {timeout: 40000, step: 200, what: 'five checks'});
    const gaps = asks().slice(0, 5).map((at, i, all) => i && at - all[i - 1]).slice(1);
    assert.ok(gaps.slice(0, 3).every(g => g < 4500) && gaps[3] >= 4500, `the time between checks: ${gaps}`);
    serve(v1, 1);
    await handedOver(browser);
    // after a good check the next failure is a first one again
    files.delete('/pack-manifest.json');
    const again = Date.now(), later = () => asks().filter(at => at > again);
    await waitFor(() => later().length >= 4, {timeout: 40000, step: 200, what: 'four more checks'});
    assert.ok(later().slice(1, 4).every((at, i) => at - later()[i] < 4500), 'soon again after a good check');
    ok('A_CHECK_WITHOUT_A_NETWORK_IS_MADE_AGAIN_SOON', {gaps});
    await stop(browser);
    serve(v1, 1);
  }

  const profile = await newProfile('main');
  let browser = await start(profile);
  // --- 3. Fetched, installed, and in charge; hidden.
  {
    await handedOver(browser);
    assert.equal(await packVersion(browser), v1.version);
    assert.equal(await adsReached(browser), 0, 'the pack blocks');
    const page = await H.extensionsPage(browser);
    const shown = await page.eval('chrome.developerPrivate.getExtensionsInfo({includeDisabled: true, includeTerminated: true}).then(l => l.map(i => i.id))');
    assert.ok(!shown.includes(PACK_ID), 'the pack is not on the extensions page');
    await page.eval('chrome.developerPrivate.autoUpdate().catch(() => {})');
    ok('THE_PACK_IS_FETCHED_INSTALLED_AND_TAKES_OVER_ADS_WHILE_THE_APP_KEEPS_COOKIE_BANNERS', {floorRules: await floorRules(browser)});
    // private windows
    const {browserContextId} = await browser.cdp.send('Target.createBrowserContext');
    const since = Date.now();
    const {targetId} = await browser.cdp.send('Target.createTarget', {url: `http://other.test:${PORT}/page.html`, browserContextId});
    await sleep(3000);
    const mine = hits.filter(h => h.at >= since);
    assert.ok(mine.some(h => h.host === 'control.test') && !mine.some(h => AD_HOSTS.includes(h.host)), 'a private window is blocked too');
    await browser.cdp.send('Target.closeTarget', {targetId});
    ok('A_PRIVATE_WINDOW_IS_BLOCKED_TOO');
  }
  // --- 4. The switch for one site: off and on again, with the reload after both have answered; hosts under the site are other sites.
  {
    const tab = await H.openTab(browser);
    await tab.navigate(`http://fixture.test:${PORT}/page.html`);
    const press = async () => { for (const type of ['rawKeyDown', 'keyUp']) await tab.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}); };
    const took = [];                                         // milliseconds from the switch to the reload: a person waits for this
    const reload = async since => { await waitFor(() => hits.some(h => h.at >= since && h.path === '/page.html'), {timeout: 20000, what: 'the reload'}); took.push(hits.find(h => h.at >= since && h.path === '/page.html').at - since); await sleep(1500); };
    let since = Date.now();
    await press();
    await reload(since);
    assert.ok(hits.some(h => h.at >= since && AD_HOSTS.includes(h.host)), 'the reloaded page is let through');
    assert.equal(await adsReached(browser, 'sub.fixture.test'), 0, 'a host under it is another site');
    assert.ok(await adsReached(browser, 'www.fixture.test') > 0, 'its www. form is not');
    assert.equal(await adsReached(browser, 'other.test'), 0, 'another site is not');
    since = Date.now();
    await press();
    await reload(since);
    assert.ok(!hits.some(h => h.at >= since && AD_HOSTS.includes(h.host)), 'the reload after turning it on meets the rules');
    await tab.close();
    ok('THE_SITE_SWITCH_GOES_THROUGH_THE_PACK_AND_THE_PAGE_RELOADS_AFTER_IT', {took});
    console.log('from the switch to the reload, ms:', took);
  }
  // --- 5. An ordinary restart: the app's own ad rules never come back, not for a moment.
  {
    await stop(browser);
    assert.equal(await profilePref(profile, ['crescent', 'content_blocking', 'pack_blocks']), true);
    browser = await start(profile);
    const seen = new Set();
    for (const end = Date.now() + 25000; Date.now() < end; await sleep(250)) seen.add(await floorRules(browser));
    seen.delete(null);
    assert.deepEqual([...seen], [COOKIE_RULES], 'the rules of the blocker in the app during a start');
    assert.equal(await adsReached(browser), 0);
    ok('A_RESTART_DOES_NOT_SWITCH_BLOCKERS', {secondsWatched: 25});
  }
  // --- 5a. A Crescent without the pack in between (an older one, for example) takes it away; on the way back the saved "the pack blocks" is not believed, so nobody is missing.
  {
    await stop(browser);
    browser = await start(profile, {switches: false});
    await floorBack(browser);
    assert.equal(await packVersion(browser), null, 'the pack is gone');
    assert.equal(await adsReached(browser), 0);
    await stop(browser);
    browser = await start(profile);
    for (let i = 0; i < 8; i++) assert.equal(await adsReached(browser), 0, 'on the way back');
    await handedOver(browser);
    assert.equal(await packVersion(browser), v1.version);
    ok('A_CRESCENT_WITHOUT_THE_PACK_IN_BETWEEN_LEAVES_NO_GAP');
  }
  // --- 6. What is not a good pack changes nothing.
  {
    const kept = async (what, since, path) => {
      await asked(since, path);
      await sleep(6000);
      assert.equal(await packVersion(browser), v1.version, what);
      assert.equal(await floorRules(browser), COOKIE_RULES, what);
      assert.deepEqual(await record(profile), before, `${what}: the record`);
    };
    const before = await record(profile);
    await kept('a description signed by somebody else', serve(v2, 2, {key: other}), '/pack-manifest.json');
    await kept('a pack for a newer browser', serve(v2, 2, {change: {minAppVersion: '9999.0.0'}}), '/pack-manifest.json');
    await kept('a file that is not the one described', serve(v2, 2, {body: Buffer.concat([v2.body.subarray(0, -1), Buffer.from([v2.body.at(-1) ^ 1])])}), '/' + v2.name);
    await kept('a pack signed with another key, honestly described', serve(foreign, 2), '/' + foreign.name);
    await kept('other contents under the version that is here', serve({...v2, version: v1.version}, 2), '/pack-manifest.json');
    await kept('a pack that is another version than it is said to be', serve(mislabelled, 2), '/' + mislabelled.name);
    ok('A_WRONG_SIGNATURE_A_CHANGED_FILE_A_PACK_FOR_A_NEWER_APP_A_FOREIGN_AND_A_MISLABELLED_PACK_CHANGE_NOTHING');
    await stop(browser);
  }
  // --- 7. A newer pack while the browser runs; then an old description is refused.
  {
    // a page that is open all the while and asks for something of an ad host ten times a second
    browser = await start(profile, {extraArgs: ['--disable-background-timer-throttling', '--disable-renderer-backgrounding']});  // it is behind other tabs
    await handedOver(browser);
    const open = await H.openTab(browser);
    await open.navigate(`http://fixture.test:${PORT}/page.html`);
    // a number in the name: a small .gif with a random number behind it is a tracking pixel to the real lists, wherever it comes from
    await open.eval(`window.n = 0; window.asking = setInterval(() => { for (const host of ['${AD_HOSTS[0]}', 'control.test']) new Image().src = 'http://' + host + ':${PORT}/photo-' + ++n + '.gif'; }, 100), 1`);
    await sleep(3000);
    const steady = hits.filter(h => h.at > Date.now() - 2000 && h.host === 'control.test').length;
    const updateFrom = serve(v2, 5);
    await waitFor(async () => (await packVersion(browser)) === v2.version, {timeout: 60000, step: 500, what: 'the newer pack'});
    await sleep(3000);
    assert.equal(await floorRules(browser), COOKIE_RULES);
    assert.equal(await adsReached(browser), 0);
    const through = hits.filter(h => h.at >= updateFrom && h.host === AD_HOSTS[0]).map(h => h.at), asks = hits.filter(h => h.at >= updateFrom && h.host === 'control.test').length;
    await open.close();
    assert.ok(asks > 30, `the open page went on asking: ${asks}, in the two seconds before ${steady}`);
    const gapMs = through.length ? through.at(-1) - through[0] : 0;
    assert.ok(gapMs < 3000, `ads came through for ${gapMs} ms during the update`);
    scenarios.updateUnderAnOpenPage = {adRequestsThrough: through.length, gapMs, asks};
    console.log('during the update:', scenarios.updateUnderAnOpenPage);
    await asked(serve(v4, 4), '/pack-manifest.json');
    await sleep(6000);
    assert.equal(await packVersion(browser), v2.version, 'a lower sequence is refused');
    assert.equal((await record(profile)).sequence, 5);
    ok('A_NEWER_PACK_REPLACES_IT_WHILE_THE_BROWSER_RUNS_AND_AN_OLD_DESCRIPTION_IS_REFUSED');
  }
  // --- 8. A pack that never answers is switched off and the blocker in the app takes over; a good one takes over again.
  {
    serve(mute, 6);
    await floorBack(browser);
    assert.equal(await packVersion(browser), null, 'the silent pack is off');
    assert.equal(await adsReached(browser), 0);
    ok('A_SILENT_PACK_IS_SWITCHED_OFF_AND_THE_BLOCKER_IN_THE_APP_TAKES_OVER');
    await stop(browser);
    browser = await start(profile);
    await waitFor(() => packVersion(browser), {timeout: 15000, what: 'the silent pack to be tried again'});
    await waitFor(async () => !(await packVersion(browser)), {timeout: START_MS + 60000, step: 1000, what: 'it to be switched off again'});
    await floorBack(browser);                              // its worker may only just be starting, and has no answer yet
    assert.equal(await adsReached(browser), 0);
    ok('THE_NEXT_START_TRIES_A_SILENT_PACK_AGAIN');
    serve(v4, 7);
    await handedOver(browser);
    assert.equal(await packVersion(browser), v4.version);
    ok('A_GOOD_PACK_AFTER_A_SILENT_ONE_TAKES_OVER_AGAIN');
  }
  // --- 9. Taken back: an older pack, also in a Profile that was closed meanwhile; then none.
  {
    await stop(browser);
    const second = {extraArgs: ['--profile-directory=Profile 2']};
    browser = await start(profile, second);
    await handedOver(browser);
    assert.equal(await packVersion(browser), v4.version, 'the second Profile has the pack that is about to be taken back');
    await stop(browser);
    browser = await start(profile);
    serve(v1, 8);
    await waitFor(async () => (await packVersion(browser)) === v1.version, {timeout: 60000, step: 500, what: 'the older pack'});
    await handedOver(browser);
    assert.equal(await adsReached(browser), 0);
    assert.equal((await record(profile)).sequence, 8);
    await stop(browser);
    ok('A_PACK_IS_TAKEN_BACK_FOR_AN_OLDER_ONE');
    browser = await start(profile, second);
    await waitFor(async () => (await packVersion(browser)) === v1.version, {timeout: 60000, step: 500, what: 'the older pack in the Profile that was closed'});
    await handedOver(browser);
    assert.equal(await adsReached(browser), 0);
    ok('A_PROFILE_THAT_WAS_CLOSED_MEANWHILE_IS_PUT_RIGHT_WHEN_IT_OPENS');
    // The state file is damaged while the Profile runs: the older descriptions stay refused, and a stop still reaches the Profile.
    await writeFile(join(profile.udd, 'Crescent Blocking Pack', 'pack.json'), '{"sequence": 8, "vers');
    await asked(serve(v2, 7), '/pack-manifest.json');
    await sleep(6000);
    assert.equal(await packVersion(browser), v1.version, 'an older description after the damage');
    for (const name of await readdir(join(profile.udd, 'Crescent Blocking Pack'))) if (name.endsWith('.crx')) await rm(join(profile.udd, 'Crescent Blocking Pack', name));
    serve(null, 9, {change: {minAppVersion: '9999.0.0'}});  // and with the pack's file gone too; "no pack" is for a browser of any age
    await floorBack(browser);
    assert.equal(await packVersion(browser), null);
    assert.equal(await adsReached(browser), 0);
    await stop(browser);
    assert.deepEqual(await record(profile), {sequence: 9});
    browser = await start(profile);
    await floorBack(browser);
    assert.equal(await packVersion(browser), null);
    await stop(browser);
    ok('WITH_NO_PACK_TO_USE_IT_IS_REMOVED_AND_THE_BLOCKER_IN_THE_APP_TAKES_OVER');
  }
  // --- 10. Nothing outside the loopback server, and nothing that names the pack.
  {
    const outside = new Set();
    for (const path of netlogs) {
      const text = await readFile(path, 'utf8');
      for (const [url] of text.matchAll(/https?:\/\/[^"\\ ]+/g)) if (url.includes(PACK_ID) || url.includes(REAL_ID)) outside.add(url);
    }
    assert.deepEqual([...outside], [], 'an address that names the pack');
    ok('NO_REQUEST_NAMES_THE_PACK');
  }
  await mkdir(join(reportPath, '..'), {recursive: true});
  await writeFile(reportPath, JSON.stringify({pass: true, date: new Date().toISOString(), pack: REAL ? 'real' : 'stand-in', checks, scenarios}, null, 2) + '\n');
  console.log(`BLOCKING_PACK_SMOKE_PASS ${checks.length}`);
} catch (error) {
  console.error((latest?.output() ?? '').split('\n').filter(line => /Crescent|blocking_pack|extension/i.test(line)).slice(-20).join('\n'));
  console.error('asked for:', hits.filter(h => h.path.startsWith('/pack')).map(h => h.path).slice(-6));
  await mkdir(join(reportPath, '..'), {recursive: true});
  await writeFile(reportPath, JSON.stringify({pass: false, checks, error: String(error.stack || error), scenarios}, null, 2) + '\n').catch(() => {});
  throw error;
} finally {
  await close();
  await rm(work, {recursive: true, force: true, maxRetries: 3}).catch(() => {});
}
